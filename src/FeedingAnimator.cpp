#include "PCH.h"

#include "FeedingAnimator.h"

#include "DietTable.h"
#include "RemainsStore.h"
#include "Settings.h"

// ---------------------------------------------------------------------------
// CarrionFeast v0.2 - "nibble the REAL gore away, one bite at a time".
//
// MaximumCarnage's gore is a live 3D REFR (HAZD hazard), discovered by
// GoreScanner and published into RemainsStore as a GoreTarget. We never spawn
// or Erase/Disable those refs: we drive a lightweight state machine
//   kFresh -> kApproaching -> kEating -> kConsumed
// and shrink the 3D model's local.scale at every frame of kEating, stepwise by
// nibbleBites over nibbleSeconds. GoreScanner owns the final feces conversion
// and cleanup once we set kConsumed.
// ---------------------------------------------------------------------------

namespace
{
	// Why file-scope state instead of class members:
	// FeedingAnimator.h is a frozen parallel-development contract (no .h edits).
	// The eater map and cadence clocks are implementation details and belong in
	// an anonymous namespace so the singleton keeps exactly one copy.
	//
	// Target identity: Snapshot() is a copy, and ObjectRefHandle slots may be
	// recycled across frames, so we key on (baseForm + discoveredAt + position)
	// instead of the handle alone. discoveredAt is a steady_clock timestamp
	// assigned once when GoreScanner first sees the REFR.
	struct TargetKey
	{
		RE::FormID baseForm{ 0 };
		double     discoveredAt{ 0.0 };
		float      posX{ 0.0f };
		float      posY{ 0.0f };
		float      posZ{ 0.0f };
	};

	[[nodiscard]] TargetKey MakeKey(const CF::GoreTarget& a_target) noexcept
	{
		return TargetKey{ a_target.baseForm, a_target.discoveredAt,
		                  a_target.posX, a_target.posY, a_target.posZ };
	}

	[[nodiscard]] bool SameKey(const TargetKey& a_lhs, const TargetKey& a_rhs) noexcept
	{
		return a_lhs.baseForm == a_rhs.baseForm &&
		       a_lhs.discoveredAt == a_rhs.discoveredAt &&
		       a_lhs.posX == a_rhs.posX &&
		       a_lhs.posY == a_rhs.posY &&
		       a_lhs.posZ == a_rhs.posZ;
	}

	struct EaterRecord
	{
		RE::ActorHandle handle{};                        // actor kept as handle, always null-checked
		RE::FormID      formID{ 0 };                     // FormID is the map key (ActorHandle has no std::hash)
		CF::Diet        diet{ CF::Diet::kNone };
		CF::FeedState   state{ CF::FeedState::kApproaching };
		TargetKey       target{};
		float           initialScale{ 1.0f };            // persistent scale of the REFR at discovery
		float           startScale{ 1.0f };              // scale when THIS eater started (supports leftovers)
		double          claimedAt{ 0.0 };
		double          eatStartedAt{ 0.0 };
		std::int32_t    lastBite{ -1 };
	};

	std::unordered_map<RE::FormID, EaterRecord> g_eaters;
	double g_lastTick{ 0.0 };
	double g_lastScan{ 0.0 };

	constexpr float kMoveSpeed = 200.0f;      // cm/s, lightweight move-to without AI packages
	constexpr float kMaxStepSeconds = 0.1f;   // clamp dt so a stall never teleports an actor
	constexpr float kMinVisibleScale = 0.01f; // < 0.02 threshold that GoreScanner treats as eaten

	[[nodiscard]] RE::Actor* Resolve(const RE::ActorHandle& a_handle) noexcept
	{
		// NG v3.6.0: get() returns a smart pointer; .get() yields the raw pointer.
		const auto ptr = a_handle.get();
		return ptr.get();
	}

	[[nodiscard]] RE::TESObjectREFR* Resolve(const RE::ObjectRefHandle& a_handle) noexcept
	{
		const auto ptr = a_handle.get();
		return ptr.get();
	}

	/// Write the shrunk scale directly to the live 3D node. We intentionally do
	/// NOT call TESObjectREFR::SetScale(): that would mutate the persistent ref
	/// scale and break GetScale() as the source of the initial scale.
	void ApplyScale(const RE::ObjectRefHandle& a_handle, float a_scale) noexcept
	{
		auto* ref = Resolve(a_handle);
		if (!ref) {
			return;
		}
		try {
			if (auto* node = ref->Get3D()) {
				node->local.scale = a_scale;
			}
		} catch (...) {
			// 3D may be tearing down; keep the store value and retry next frame.
		}
	}

	/// Omnivores have no dedicated event; route them to the carnivore event.
	[[nodiscard]] std::string_view AnimEventFor(CF::Diet a_diet, const CF::Settings& a_cfg)
	{
		switch (a_diet) {
		case CF::Diet::kCarnivore:
		case CF::Diet::kOmnivore:
			return a_cfg.eatAnimCarnivore;
		case CF::Diet::kScavenger:
			return a_cfg.eatAnimScavenger;
		case CF::Diet::kHerbivore:
			return a_cfg.eatAnimHerbivore;
		default:
			return {};
		}
	}

	void SendAnim(RE::Actor* a_actor, std::string_view a_event) noexcept
	{
		if (!a_actor || a_event.empty()) {
			return;
		}
		try {
			// NG v3.6.0: Actor::NotifyAnimationGraph(std::string_view).
			a_actor->NotifyAnimationGraph(a_event);
		} catch (...) {
			// Animation failures must never kill the state machine.
		}
	}

	[[nodiscard]] float DistanceSq(const RE::NiPoint3& a_pos, const CF::GoreTarget& a_target) noexcept
	{
		const float dx = a_pos.x - a_target.posX;
		const float dy = a_pos.y - a_target.posY;
		const float dz = a_pos.z - a_target.posZ;
		return dx * dx + dy * dy + dz * dz;
	}

	/// Move without AI packages: step toward the gore and face it on the yaw axis.
	void StepTowards(RE::Actor* a_actor, const CF::GoreTarget& a_target, float a_dt) noexcept
	{
		if (!a_actor || a_dt <= 0.0f) {
			return;
		}

		const RE::NiPoint3 from = a_actor->GetPosition();
		const float dx = a_target.posX - from.x;
		const float dy = a_target.posY - from.y;
		const float dist = std::sqrt(dx * dx + dy * dy);
		if (dist < 1.0f) {
			return;
		}

		const float step = std::min(kMoveSpeed * a_dt, dist);
		RE::NiPoint3 to = from;
		to.x += dx / dist * step;
		to.y += dy / dist * step;
		// Leave Z to the engine's physics so SetPosition can't sink or float the actor.
		try {
			// NG v3.6.0: SetPosition takes two arguments (a_updateCharController = true).
			a_actor->SetPosition(to, true);
			// NG v3.6.0 has SetRotationZ/X(float), not SetRotation(NiPoint3).
			a_actor->SetRotationZ(std::atan2(dy, dx));
		} catch (...) {
			// Skip movement this frame; try again next tick.
		}
	}

	void FaceTarget(RE::Actor* a_actor, const CF::GoreTarget& a_target) noexcept
	{
		if (!a_actor) {
			return;
		}
		try {
			const RE::NiPoint3 from = a_actor->GetPosition();
			const float dx = a_target.posX - from.x;
			const float dy = a_target.posY - from.y;
			if (dx * dx + dy * dy > 1.0f) {
				a_actor->SetRotationZ(std::atan2(dy, dx));
			}
		} catch (...) {
		}
	}

	/// Release a claim when the eater dies / despawns. We keep whatever scale
	/// was already nibbled away (partially eaten meat should not regrow) and
	/// leave kConsumed targets alone - GoreScanner owns those.
	void ReleaseClaim(CF::RemainsStore& a_store, const TargetKey& a_key, bool a_restoreFresh) noexcept
	{
		try {
			a_store.WithLock([&](std::vector<CF::GoreTarget>& a_items) {
				for (auto& g : a_items) {
					if (!SameKey(MakeKey(g), a_key)) {
						continue;
					}
					if (g.state == CF::FeedState::kConsumed) {
						break;
					}
					g.eater = RE::ActorHandle{};
					g.eatStartedAt = 0.0;
					if (a_restoreFresh) {
						g.state = CF::FeedState::kFresh;
					}
					break;
				}
			});
		} catch (...) {
		}
	}

	[[nodiscard]] std::size_t Occupancy(const TargetKey& a_key) noexcept
	{
		std::size_t n = 0;
		for (const auto& [id, rec] : g_eaters) {
			(void)id;
			if (SameKey(rec.target, a_key)) {
				++n;
			}
		}
		return n;
	}

	/// Staircase with a small intra-bite chew slope: every bite visibly drops a
	/// chunk (nibbleBites steps across nibbleSeconds) while the model still
	/// changes on each frame between bites.
	[[nodiscard]] float NibbledScale(float a_startScale, double a_progress, double a_bites) noexcept
	{
		const double scaled = a_progress * a_bites;
		const double whole = std::floor(scaled);
		const double frac = scaled - whole;
		const double eaten = std::min(1.0, (whole + frac * 0.35) / a_bites);
		const float scale = a_startScale * static_cast<float>(1.0 - eaten);
		return std::max(kMinVisibleScale, scale);
	}
}

namespace CF
{
	std::atomic<std::size_t> FeedingAnimator::g_active{ 0 };

	FeedingAnimator& FeedingAnimator::Get()
	{
		static FeedingAnimator instance;
		return instance;
	}

	void FeedingAnimator::Install()
	{
		// No event hooks: driven from main.cpp's Tick(a_now) on the main thread.
		g_eaters.clear();
		g_lastTick = NowSeconds();
		g_lastScan = 0.0;
		g_active.store(0, std::memory_order_relaxed);
		spdlog::info("[CF] 进食状态机已安装（v0.2 渐进啃食真实碎肉，逐帧缩小 3D 模型）");
	}

	void FeedingAnimator::Tick(double a_now)
	{
		try {
			const auto& cfg = Settings::Get();
			if (!cfg.enabled) {
				return;
			}

			const float dt = static_cast<float>(
				std::clamp(a_now - g_lastTick, 0.0, static_cast<double>(kMaxStepSeconds)));
			g_lastTick = a_now;

			auto& store = RemainsStore::Get();
			auto snapshot = store.Snapshot();

			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player) {
				g_active.store(g_eaters.size(), std::memory_order_relaxed);
				return;
			}
			const RE::NiPoint3 playerPos = player->GetPosition();

			// ---- Phase 1: advance every active eater (every frame, not scan-gated) ----
			std::vector<RE::FormID> toErase;
			for (auto& [id, rec] : g_eaters) {
				RE::Actor* actor = Resolve(rec.handle);
				if (!actor || actor->IsDead()) {
					SendAnim(actor, "Idle"sv);
					ReleaseClaim(store, rec.target, true);
					toErase.push_back(id);
					continue;
				}

				const auto it = std::find_if(snapshot.begin(), snapshot.end(), [&](const GoreTarget& g) {
					return SameKey(MakeKey(g), rec.target);
				});
				if (it == snapshot.end() || !IsGore(it->kind) ||
				    it->state == FeedState::kConsumed || it->state != rec.state) {
					// Target was cleaned up by GoreScanner or claimed away: stop cleanly.
					SendAnim(actor, "Idle"sv);
					toErase.push_back(id);
					continue;
				}

				const GoreTarget& target = *it;
				const float distSq = DistanceSq(actor->GetPosition(), target);
				const float eatSq = cfg.eatDistance * cfg.eatDistance;

				if (rec.state == FeedState::kApproaching) {
					if (distSq <= eatSq) {
						// Arrived: begin nibbling at the current (possibly partial) scale.
						rec.state = FeedState::kEating;
						rec.eatStartedAt = a_now;
						rec.lastBite = -1;
						FaceTarget(actor, target);
						store.WithLock([&](std::vector<GoreTarget>& a_items) {
							for (auto& g : a_items) {
								if (!SameKey(MakeKey(g), rec.target)) {
									continue;
								}
								if (g.state == FeedState::kApproaching) {
									g.state = FeedState::kEating;
									g.eatStartedAt = a_now;
								}
								break;
							}
						});
						if (cfg.playEatAnimation) {
							SendAnim(actor, AnimEventFor(rec.diet, cfg));
						}
					} else {
						StepTowards(actor, target, dt);
					}
				} else if (rec.state == FeedState::kEating) {
					const double duration = std::max(0.1, static_cast<double>(cfg.nibbleSeconds));
					const double bites = std::max(1.0, static_cast<double>(cfg.nibbleBites));
					const double progress = std::clamp(
						(a_now - rec.eatStartedAt) / duration, 0.0, 1.0);

					if (progress >= 1.0) {
						// Bite done: push the live 3D below 0.02 and hand the target
						// over to GoreScanner. Never Erase() or Disable() here.
						const float finalScale = std::min(kMinVisibleScale, rec.startScale);
						ApplyScale(target.ref, finalScale);
						store.WithLock([&](std::vector<GoreTarget>& a_items) {
							for (auto& g : a_items) {
								if (!SameKey(MakeKey(g), rec.target)) {
									continue;
								}
								if (g.state == FeedState::kConsumed) {
									break;
								}
								g.scale = finalScale;
								g.state = FeedState::kConsumed;
								g.eater = RE::ActorHandle{};
								break;
							}
						});
						SendAnim(actor, "Idle"sv);
						toErase.push_back(id);
						continue;
					}

					const float newScale = NibbledScale(rec.startScale, progress, bites);
					ApplyScale(target.ref, newScale);
					store.WithLock([&](std::vector<GoreTarget>& a_items) {
						for (auto& g : a_items) {
							if (!SameKey(MakeKey(g), rec.target)) {
								continue;
							}
							g.scale = newScale;
							break;
						}
					});

					const auto bite = static_cast<std::int32_t>(std::floor(progress * bites));
					if (bite > rec.lastBite) {
						rec.lastBite = bite;
						if (cfg.verbose > 0) {
							spdlog::debug("[CF] 啃食 {}/{} scale={:.3f} base=0x{:X}",
								bite + 1, static_cast<int>(bites), newScale, target.baseForm);
						}
					}
				}
			}
			for (const auto id : toErase) {
				g_eaters.erase(id);
			}

			// ---- Phase 2: scan for new eaters at scanIntervalSeconds ----
			if (a_now - g_lastScan < static_cast<double>(cfg.scanIntervalSeconds)) {
				g_active.store(g_eaters.size(), std::memory_order_relaxed);
				return;
			}
			g_lastScan = a_now;

			// Phase 1 modified the store; re-snapshot so we never claim a gore
			// already consumed this frame.
			snapshot = store.Snapshot();

			auto* lists = RE::ProcessLists::GetSingleton();
			if (!lists) {
				g_active.store(g_eaters.size(), std::memory_order_relaxed);
				return;
			}

			// highActorHandles covers the "high frequency" actors near the player,
			// which matches noticeRadius's intent and is far cheaper than all actors.
			const float noticeSq = cfg.noticeRadius * cfg.noticeRadius;
			const auto& dietTable = DietTable::Get();
			const auto cap = static_cast<std::size_t>(std::max(1, cfg.maxEatersPerGore));

			for (auto& handle : lists->highActorHandles) {
				RE::Actor* actor = Resolve(handle);
				if (!actor || actor == player || actor->IsDead()) {
					continue;
				}
				if (g_eaters.find(actor->GetFormID()) != g_eaters.end()) {
					continue;   // already approaching or eating
				}

				const RE::NiPoint3 actorPos = actor->GetPosition();
				const float dpx = actorPos.x - playerPos.x;
				const float dpy = actorPos.y - playerPos.y;
				const float dpz = actorPos.z - playerPos.z;
				if (dpx * dpx + dpy * dpy + dpz * dpz > noticeSq) {
					continue;
				}

				const Diet diet = dietTable.Classify(actor);
				if (diet == Diet::kNone || diet == Diet::kHerbivore) {
					continue;
				}

				// Nearest edible, fresh, in-range gore with free eater slots.
				const GoreTarget* best = nullptr;
				float bestDistSq = noticeSq;
				for (const auto& g : snapshot) {
					if (g.state != FeedState::kFresh || !IsGore(g.kind) ||
					    !dietTable.CanEat(diet, g.kind)) {
						continue;
					}
					const float d2 = DistanceSq(actorPos, g);
					if (d2 > bestDistSq) {
						continue;
					}
					if (Occupancy(MakeKey(g)) >= cap) {
						continue;
					}
					bestDistSq = d2;
					best = &g;
				}
				if (!best) {
					continue;
				}

				const TargetKey key = MakeKey(*best);
				const RE::ActorHandle actorHandle = RE::ActorHandle(actor);

				// Read the persistent ref scale as the authoritative initial scale;
				// fall back to the value GoreScanner recorded.
				float initialScale = best->initialScale;
				if (auto* ref = Resolve(best->ref)) {
					try {
						const float refScale = ref->GetScale();
						if (refScale > 0.0f) {
							initialScale = refScale;
						}
					} catch (...) {
					}
				}
				const float startScale = best->scale > kMinVisibleScale
					? std::min(best->scale, initialScale)
					: initialScale;

				bool claimed = false;
				store.WithLock([&](std::vector<GoreTarget>& a_items) {
					for (auto& g : a_items) {
						if (!SameKey(MakeKey(g), key)) {
							continue;
						}
						if (g.state != FeedState::kFresh) {
							break;   // another module claimed it first
						}
						g.state = FeedState::kApproaching;
						g.eater = actorHandle;
						g.eatStartedAt = 0.0;
						g.initialScale = initialScale;
						g.scale = startScale;
						claimed = true;
						break;
					}
				});
				if (!claimed) {
					continue;
				}

				ApplyScale(best->ref, startScale);

				EaterRecord rec;
				rec.handle = actorHandle;
				rec.formID = actor->GetFormID();
				rec.diet = diet;
				rec.state = FeedState::kApproaching;
				rec.target = key;
				rec.initialScale = initialScale;
				rec.startScale = startScale;
				rec.claimedAt = a_now;
				rec.eatStartedAt = 0.0;
				rec.lastBite = -1;
				g_eaters[rec.formID] = rec;
			}

			g_active.store(g_eaters.size(), std::memory_order_relaxed);
		} catch (...) {
			// Tick runs on the main thread: no exception may escape, or the
			// whole SKSE plugin would be unloaded.
			try {
				spdlog::error("[CF] FeedingAnimator::Tick 出现异常，已吞掉以保护主线程");
			} catch (...) {
			}
		}
	}

	void FeedingAnimator::Reset()
	{
		try {
			auto& store = RemainsStore::Get();
			for (const auto& [id, rec] : g_eaters) {
				(void)id;
				SendAnim(Resolve(rec.handle), "Idle"sv);
				ReleaseClaim(store, rec.target, true);
			}
			g_eaters.clear();
			g_lastTick = NowSeconds();
			g_lastScan = 0.0;
			g_active.store(0, std::memory_order_relaxed);
		} catch (...) {
			try {
				spdlog::error("[CF] FeedingAnimator::Reset 出现异常");
			} catch (...) {
			}
		}
	}
}
