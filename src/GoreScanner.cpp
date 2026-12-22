#include "PCH.h"

#include "GoreScanner.h"

#include "MCGoreForms.h"
#include "RemainsStore.h"
#include "Settings.h"

#include <functional>

// ---------------------------------------------------------------------------
// CarrionFeast - 通用真实碎肉扫描 / 粪便收尾
//
// 【为什么改成通用识别】
// 硬编码 MaximumCarnage 的 186 个 FormID 只是快速通道，覆盖不了社区里其它
// 暴力血腥模组（DF、各种 gore patch……）。用户要的是：任何在世界里真实存在、
// 带血腥 EDID 或血腥 3D 节点名的碎肉 REFR 都能被野兽啃干净。所以扫描时对每个
// 附近 REFR 跑一个便宜的三级分类器：FormID 命中 -> EDID 关键词 -> 3D 节点名。
//
// GoreScanner.h 是冻结契约（禁止修改），所有运行态都放在本文件的匿名命名空间
// 里；static 初始化只造 POD，绝不碰引擎（DataLoaded 之前引擎还没起来）。
// 缩小/进食状态机由 FeedingAnimator 负责，RemainsStore 是两者唯一的数据桥。
// ---------------------------------------------------------------------------

namespace
{
	// 186 个 MC HAZD 本地 FormID 经 LookupForm 换算后的运行时 FormID。
	// 用 unordered_set 做 O(1) 命中判定；kind 单独存 map，只用于分类兜底。
	std::unordered_set<RE::FormID>               g_goreForms;
	std::unordered_map<RE::FormID, CF::GoreKind> g_goreKinds;

	// 用户配置的粪便基础物件（MSTT/STAT）。nullptr 表示未配置，此时只移除碎肉。
	RE::TESBoundObject* g_fecesBase{ nullptr };

	struct FecesRef
	{
		RE::ObjectRefHandle handle{};
		double              spawnedAt{ 0.0 };
	};

	// ObjectRefHandle 没有 std::hash，不能做 unordered_set 键，直接用 vector。
	std::vector<FecesRef> g_fecesRefs;

	double        g_lastScan{ 0.0 };
	std::uint32_t g_rngState{ 0 };

	// 血腥信号词：英文为主，大小写不敏感；末尾是 UTF-8 的 血/肉/头/肢。
	// 注意 "gutsbig"/"biBits" 已被 "guts"/"bibit" 覆盖，不重复列。
	constexpr std::string_view kGoreKeywords[] = {
		"gore"sv, "guts"sv, "gored"sv, "blood"sv, "decap"sv, "head"sv,
		"limb"sv, "dismem"sv, "corpse"sv, "meat"sv, "flesh"sv, "chunk"sv,
		"entrail"sv, "bisect"sv, "debris"sv, "remain"sv, "organ"sv, "bibit"sv,
		"\xE8\xA1\x80"sv /*血*/, "\xE8\x82\x89"sv /*肉*/,
		"\xE5\xA4\xB4"sv /*头*/, "\xE8\x82\xA2"sv /*肢*/
	};

	[[nodiscard]] std::uint32_t NextRand() noexcept
	{
		std::uint32_t s = g_rngState;
		if (s == 0) {
			s = static_cast<std::uint32_t>(
				    std::chrono::steady_clock::now().time_since_epoch().count()) ^
			    static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&g_rngState));
			if (s == 0) {
				s = 0x9E3779B9u;
			}
		}
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		g_rngState = s;
		return s;
	}

	/// a_percent 语义与 ini 一致：0~100。
	[[nodiscard]] bool RollPercent(float a_percent) noexcept
	{
		if (a_percent <= 0.0f) {
			return false;
		}
		if (a_percent >= 100.0f) {
			return true;
		}
		return static_cast<float>(NextRand() & 0xFFFFu) / 65535.0f < a_percent / 100.0f;
	}

	/// GetFormEditorID() 在 NG v3.6.0 返回 const char*，可能为 nullptr。
	[[nodiscard]] std::string_view SafeID(const char* a_id) noexcept
	{
		return a_id ? std::string_view{ a_id } : std::string_view{};
	}

	[[nodiscard]] bool ContainsCI(std::string_view a_hay, std::string_view a_needle) noexcept
	{
		if (a_needle.empty() || a_needle.size() > a_hay.size()) {
			return false;
		}
		for (std::size_t i = 0; i + a_needle.size() <= a_hay.size(); ++i) {
			bool match = true;
			for (std::size_t j = 0; j < a_needle.size(); ++j) {
				const char h = a_hay[i + j];
				const char n = a_needle[j];
				const char hl = (h >= 'A' && h <= 'Z') ? static_cast<char>(h + 32) : h;
				const char nl = (n >= 'A' && n <= 'Z') ? static_cast<char>(n + 32) : n;
				if (hl != nl) {
					match = false;
					break;
				}
			}
			if (match) {
				return true;
			}
		}
		return false;
	}

	[[nodiscard]] bool HasGoreKeyword(std::string_view a_text) noexcept
	{
		for (const auto kw : kGoreKeywords) {
			if (ContainsCI(a_text, kw)) {
				return true;
			}
		}
		return false;
	}

	/// 关键词 -> GoreKind。顺序按需求：内脏 -> 头 -> 肢 -> 二分块 -> 残躯。
	[[nodiscard]] CF::GoreKind KindFromText(std::string_view a_text) noexcept
	{
		if (ContainsCI(a_text, "guts"sv) || ContainsCI(a_text, "organ"sv) ||
		    ContainsCI(a_text, "entrail"sv)) {
			return CF::GoreKind::kGuts;
		}
		if (ContainsCI(a_text, "head"sv) || ContainsCI(a_text, "decap"sv)) {
			return CF::GoreKind::kHead;
		}
		if (ContainsCI(a_text, "limb"sv) || ContainsCI(a_text, "leg"sv) ||
		    (ContainsCI(a_text, "arm"sv) && !ContainsCI(a_text, "armor"sv))) {
			return CF::GoreKind::kLimb;
		}
		if (ContainsCI(a_text, "bibit"sv) || ContainsCI(a_text, "bisect"sv)) {
			return CF::GoreKind::kBiBits;
		}
		return CF::GoreKind::kGoredBody;
	}

	/// Install 期给内置 MC FormID 分类：EDID 优先，拿不到就按提取顺序兜底。
	[[nodiscard]] CF::GoreKind ClassifyMCGore(const RE::TESForm* a_form, RE::FormID a_local) noexcept
	{
		try {
			if (a_form) {
				const auto kind = KindFromText(SafeID(a_form->GetFormEditorID()));
				if (kind != CF::GoreKind::kGoredBody) {
					return kind;
				}
			}
		} catch (...) {
			// 取 EDID 失败不致命，走下面的兜底。
		}
		// MCGoreForms.h 按 EDID 顺序提取：Guts -> BiBits -> Debris(GoredBody)。
		if (a_local >= 0x04890096u) {
			return CF::GoreKind::kGoredBody;
		}
		if (a_local >= 0x046D2698u) {
			return CF::GoreKind::kBiBits;
		}
		return CF::GoreKind::kGuts;
	}

	/// 只让"地上的物件"进入分类器；Actor/门/树/植物等直接排除，避免误吃。
	[[nodiscard]] bool IsAllowedBaseType(RE::FormType a_type) noexcept
	{
		switch (a_type) {
		case RE::FormType::Hazard:     // BGSHazard -> PlacedHazard REFR（MC 走这里）
		case RE::FormType::Static:     // STAT
		case RE::FormType::MovableStatic:       // MSTT
		case RE::FormType::Activator:  // ACTI
		case RE::FormType::Armor:      // ARMO（少数模组把碎肉做成护甲模型）
		case RE::FormType::Container:  // CONT（同上，仅当 EDID/节点名命中才收）
			return true;
		default:
			return false;
		}
	}

	/// 检查 3D 根节点 + 有限深度子节点（深度<=2，总节点<=16）的名字。
	/// NiAVObject::name 是 BSFixedString，data() 指向 interned 的 C 字符串，
	/// 这里只把它转成临时 string_view 做比较，不保存，生命周期安全。
	[[nodiscard]] bool HasGoreNodeName(RE::NiAVObject* a_root, std::string_view* a_outText = nullptr)
	{
		if (!a_root) {
			return false;
		}
		std::size_t budget = 16;

		std::function<bool(RE::NiAVObject*, int)> visit =
			[&](RE::NiAVObject* a_node, int a_depth) -> bool {
				if (!a_node || budget == 0) {
					return false;
				}
				--budget;
				const char* name = a_node->name.data();
				if (name && HasGoreKeyword(std::string_view{ name })) {
					if (a_outText) {
						*a_outText = std::string_view{ name };
					}
					return true;
				}
				if (a_depth >= 2) {
					return false;
				}
				auto* asNode = a_node->AsNode();
				if (!asNode) {
					return false;
				}
				const auto count = std::min<std::size_t>(asNode->children.size(), budget);
				for (std::size_t i = 0; i < count; ++i) {
					auto&& elem = asNode->children[i];
					RE::NiAVObject* child = nullptr;
					if constexpr (requires { elem.get(); }) {
						child = elem.get();  // NiTArray<NiPointer<NiAVObject>>
					} else {
						child = elem;        // NiTArray<NiAVObject*>
					}
					if (visit(child, a_depth + 1)) {
						return true;
					}
				}
				return false;
			};

		return visit(a_root, 0);
	}

	struct GoreClassification
	{
		bool        isGore{ false };
		CF::GoreKind kind{ CF::GoreKind::kNone };
	};

	/// 通用分类器：FormID 快速通道 / EDID 关键词 / 3D 节点名，任一命中即为可食碎肉。
	[[nodiscard]] GoreClassification ClassifyGore(const RE::TESObjectREFR& a_ref)
	{
		GoreClassification result;
		if (a_ref.IsDisabled() || a_ref.GetFormType() == RE::FormType::ActorCharacter) {
			return result;
		}
		auto* base = a_ref.GetBaseObject();
		if (!base || !IsAllowedBaseType(base->GetFormType())) {
			return result;
		}
		// 没加载 3D 的引用不做判定：既省开销，也避开纯逻辑 hazard 的误判。
		auto* root3D = a_ref.Get3D();
		if (!root3D) {
			return result;
		}

		const RE::FormID formID = base->GetFormID();
		const bool knownForm = g_goreForms.find(formID) != g_goreForms.end();
		const std::string_view edid = SafeID(base->GetFormEditorID());
		const bool edidHit = HasGoreKeyword(edid);

		std::string_view nodeText;
		if (!knownForm && !edidHit && !HasGoreNodeName(root3D, &nodeText)) {
			return result;
		}

		result.isGore = true;
		// EDID 最有辨识度；只有 EDID 没词时才退回节点名；都拿不到就用内置 map。
		if (edidHit) {
			result.kind = KindFromText(edid);
		} else if (!nodeText.empty()) {
			result.kind = KindFromText(nodeText);
		} else {
			const auto it = g_goreKinds.find(formID);
			result.kind = (it != g_goreKinds.end()) ? it->second : CF::GoreKind::kGoredBody;
		}
		return result;
	}

	[[nodiscard]] RE::TESObjectREFR* Resolve(const RE::ObjectRefHandle& a_handle) noexcept
	{
		if (!a_handle) {
			return nullptr;
		}
		try {
			auto ptr = a_handle.get();
			return ptr.get();
		} catch (...) {
			return nullptr;
		}
	}

	/// 解析 "0xLOCALID~Mod.esp" 条目；逗号分隔，空白忽略。
	void AddExtraGoreForms(std::string_view a_spec)
	{
		if (a_spec.empty()) {
			return;
		}
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return;
		}

		const auto TrimView = [](std::string_view a_s) noexcept {
			const auto b = a_s.find_first_not_of(" \t\r\n"sv);
			if (b == std::string_view::npos) {
				return std::string_view{};
			}
			const auto e = a_s.find_last_not_of(" \t\r\n"sv);
			return a_s.substr(b, e - b + 1);
		};

		std::size_t start = 0;
		while (start < a_spec.size()) {
			const auto comma = a_spec.find(',', start);
			const auto end = (comma == std::string_view::npos) ? a_spec.size() : comma;
			const auto entry = a_spec.substr(start, end - start);
			start = (comma == std::string_view::npos) ? a_spec.size() : comma + 1;

			const auto tilde = entry.find('~');
			if (tilde == std::string_view::npos) {
				continue;
			}
			const auto idText = TrimView(entry.substr(0, tilde));
			const auto modText = TrimView(entry.substr(tilde + 1));
			if (idText.empty() || modText.empty()) {
				continue;
			}

			try {
				const unsigned long parsed = std::stoul(std::string{ idText }, nullptr, 0);
				const RE::FormID local = static_cast<RE::FormID>(parsed & 0x00FFFFFFu);
				auto* form = dh->LookupForm(local, modText);
				if (form) {
					g_goreForms.insert(form->GetFormID());
					g_goreKinds.emplace(form->GetFormID(), CF::GoreKind::kGuts);
				} else if (CF::Settings::Get().verbose > 0) {
					spdlog::warn("[CF] extraGoreForms: '{}' 无法解析本地 0x{:06X}",
						std::string{ modText }, local);
				}
			} catch (...) {
				spdlog::warn("[CF] extraGoreForms 条目解析失败：'{}'", std::string{ entry });
			}
		}
	}

	/// 把吃完的碎肉原地变成粪便，并关闭原 Hazard REFR。
	/// 注意：WithLock 里只收集索引，绝不调用 Erase（会自锁）；出锁后再倒序删除。
	void ProcessConsumed(double a_now, const CF::Settings& a_cfg)
	{
		struct Done
		{
			std::size_t         index{ 0 };
			RE::ObjectRefHandle handle{};
			float               x{ 0.0f };
			float               y{ 0.0f };
			float               z{ 0.0f };
		};

		std::vector<Done> batch;
		auto& store = CF::RemainsStore::Get();
		store.WithLock([&](std::vector<CF::GoreTarget>& a_items) {
			for (std::size_t i = 0; i < a_items.size(); ++i) {
				if (a_items[i].state == CF::FeedState::kConsumed) {
					batch.push_back(Done{ i, a_items[i].ref,
					                      a_items[i].posX, a_items[i].posY, a_items[i].posZ });
				}
			}
		});
		if (batch.empty()) {
			return;
		}

		for (auto it = batch.rbegin(); it != batch.rend(); ++it) {
			auto* goreRef = Resolve(it->handle);

			// 没配粪便 base 时也要照常移除碎肉，不能让吃完的堆卡在场景里。
			if (goreRef && g_fecesBase && a_cfg.spawnFeces && RollPercent(a_cfg.fecesChance)) {
				try {
					auto placed = goreRef->PlaceObjectAtMe(g_fecesBase, false);
					auto* fecesRef = placed.get();
					if (fecesRef) {
						fecesRef->SetPosition(it->x, it->y, it->z);
						g_fecesRefs.push_back(FecesRef{ fecesRef->GetHandle(), a_now });
					}
				} catch (...) {
					spdlog::warn("[CF] 生成粪便引用异常，已忽略");
				}
			}
			if (goreRef) {
				try {
					goreRef->Disable();
				} catch (...) {
					// Disable 内部访问 3D 失败不该打断收尾。
				}
			}
			store.Erase(it->index);
		}
	}

	/// 粪便到点后 Disable(); 不 SetDelete，避免把删除标志写进存档。
	void ExpireFeces(double a_now, const CF::Settings& a_cfg)
	{
		if (g_fecesRefs.empty()) {
			return;
		}
		const double life = static_cast<double>(a_cfg.fecesLifetime);
		for (std::size_t i = g_fecesRefs.size(); i-- > 0;) {
			if (a_now - g_fecesRefs[i].spawnedAt < life) {
				continue;
			}
			if (auto* ref = Resolve(g_fecesRefs[i].handle)) {
				try {
					ref->Disable();
				} catch (...) {
				}
			}
			g_fecesRefs.erase(g_fecesRefs.begin() + static_cast<std::ptrdiff_t>(i));
		}
	}

	/// 引用失效（卸载/被别的模组删掉）或被外部 Disable 的条目直接清掉。
	void PruneDeadTargets()
	{
		std::vector<std::size_t> dead;
		auto& store = CF::RemainsStore::Get();
		store.WithLock([&](std::vector<CF::GoreTarget>& a_items) {
			for (std::size_t i = 0; i < a_items.size(); ++i) {
				auto* ref = Resolve(a_items[i].ref);
				if (!ref || ref->IsDisabled()) {
					dead.push_back(i);
				}
			}
		});
		for (auto it = dead.rbegin(); it != dead.rend(); ++it) {
			store.Erase(*it);
		}
	}
}

namespace CF
{
	GoreScanner& GoreScanner::Get()
	{
		static GoreScanner instance;
		return instance;
	}

	void GoreScanner::Install()
	{
		// DataLoaded 时可能重入（禁用/重载插件），先清旧缓存，避免旧 load order 残留。
		g_goreForms.clear();
		g_goreKinds.clear();
		g_fecesBase = nullptr;
		g_lastScan = 0.0;

		const auto& cfg = Settings::Get();
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			spdlog::warn("[CF] TESDataHandler 不可用，GoreScanner 降级为空集合");
			return;
		}

		std::size_t resolved = 0;
		if (cfg.eatMCGore) {
			for (const unsigned int raw : kMCGoreForms) {
				try {
					// 高字节 0x04 是作者机器上的 load-order 索引，不是运行时的真实
					// 索引；必须先剥掉再按插件名解析，绝不能拿裸 0x04XXXXXX 查表。
					const RE::FormID local = static_cast<RE::FormID>(raw & 0x00FFFFFFu);
					auto* form = dh->LookupForm(local, "MaximumCarnage.esp"sv);
					if (!form) {
						continue;
					}
					const RE::FormID runtime = form->GetFormID();
					g_goreForms.insert(runtime);
					g_goreKinds.emplace(runtime, ClassifyMCGore(form, local));
					++resolved;
				} catch (...) {
					spdlog::warn("[CF] 解析 MC 碎肉 FormID 0x{:08X} 异常，已跳过", raw);
				}
			}
		}

		try {
			AddExtraGoreForms(cfg.extraGoreForms);
		} catch (...) {
			spdlog::warn("[CF] extraGoreForms 解析异常，已忽略");
		}

		// 粪便 base：给了 source 就按本地 FormID 解析；否则当作运行时 ID 查全局表。
		if (cfg.spawnFeces && cfg.fecesForm != 0) {
			try {
				RE::TESForm* form = nullptr;
				if (!cfg.fecesFormSource.empty()) {
					form = dh->LookupForm(cfg.fecesForm & 0x00FFFFFFu, cfg.fecesFormSource);
				}
				if (!form) {
					form = RE::TESForm::LookupByID(cfg.fecesForm);
				}
				if (form && form->IsBoundObject()) {
					g_fecesBase = static_cast<RE::TESBoundObject*>(form);
				} else {
					spdlog::warn("[CF] 粪便 FormID 0x{:08X} 未解析或不是 BoundObject，将只移除碎肉",
						cfg.fecesForm);
				}
			} catch (...) {
				spdlog::warn("[CF] 粪便 FormID 解析异常，已忽略");
			}
		}

		spdlog::info("[CF] GoreScanner 安装完成：MC 快速通道 {} 个，总 FormID {} 个，粪便 base={}",
			resolved, g_goreForms.size(), g_fecesBase ? "已配置" : "未配置");
	}

	void GoreScanner::Tick(double a_now)
	{
		try {
			const auto& cfg = Settings::Get();
			if (!cfg.enabled) {
				return;
			}

			// 收尾与过期清理必须每帧推进（否则吃完的碎肉会卡在场景里），
			// 只有"扫描世界里新出现的碎肉"按 scanIntervalSeconds 节流。
			ProcessConsumed(a_now, cfg);
			ExpireFeces(a_now, cfg);
			PruneDeadTargets();

			if (a_now - g_lastScan < static_cast<double>(cfg.scanIntervalSeconds)) {
				return;
			}
			g_lastScan = a_now;

			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player) {
				return;
			}
			auto* cell = player->GetParentCell();
			if (!cell) {
				// 玩家在 worldspace 且没有活动 cell：本帧跳过。
				// 局限：只扫当前 cell，不遍历相邻 cell；玩家瞬移后要等下一次
				// 扫描间隔才发现新碎肉。MVP 阶段可接受。
				return;
			}

			const auto  pos = player->GetPosition();
			const float radius = cfg.noticeRadius;
			auto& store = RemainsStore::Get();

			// 一次快照做去重底稿，回调里只查这个 vector；ObjectRefHandle
			// 没有 std::hash，线性查找即可（上限 256 条）。
			const auto initial = store.Snapshot();
			std::vector<RE::ObjectRefHandle> seen;
			seen.reserve(initial.size() + 32);
			for (const auto& t : initial) {
				seen.push_back(t.ref);
			}

			cell->ForEachReferenceInRange(
				pos, radius,
				[&](RE::TESObjectREFR& a_ref) -> RE::BSContainer::ForEachResult {
					try {
						if (store.Size() >= static_cast<std::size_t>(cfg.maxActiveGore)) {
							return RE::BSContainer::ForEachResult::kStop;
						}
						const auto cls = ClassifyGore(a_ref);
						if (!cls.isGore) {
							return RE::BSContainer::ForEachResult::kContinue;
						}
						const auto handle = a_ref.GetHandle();
						if (std::find(seen.begin(), seen.end(), handle) != seen.end()) {
							return RE::BSContainer::ForEachResult::kContinue;
						}
						// FeedingAnimator 只改 3D 的 local.scale，持久 GetScale() 不变，
						// 所以这项只是防御其它模组用 SetScale 把碎肉缩到几乎消失。
						if (a_ref.GetScale() <= 0.02f) {
							return RE::BSContainer::ForEachResult::kContinue;
						}

						GoreTarget target;
						target.ref = handle;
						target.baseForm = a_ref.GetBaseObject()->GetFormID();
						target.kind = cls.kind;
						target.state = FeedState::kFresh;
						target.initialScale = a_ref.GetScale();
						target.scale = target.initialScale;
						const auto rp = a_ref.GetPosition();
						target.posX = rp.x;
						target.posY = rp.y;
						target.posZ = rp.z;
						target.discoveredAt = a_now;
						store.Push(std::move(target));
						seen.push_back(handle);
					} catch (...) {
						// 单个引用解析失败不能中断整次扫描。
					}
					return RE::BSContainer::ForEachResult::kContinue;
				});
		} catch (...) {
			spdlog::warn("[CF] GoreScanner::Tick 异常，已跳过本帧");
		}
	}

	void GoreScanner::Reset()
	{
		// 只清运行态：g_goreForms 是 Install 期按插件名解析的，load order 没变
		// 就不需要重建（Revert 之后引擎仍持有同一份 DataHandler）。
		g_fecesRefs.clear();
		g_lastScan = 0.0;
		g_rngState = 0;
		auto& store = RemainsStore::Get();
		while (store.Size() > 0) {
			store.Erase(0);
		}
	}

	std::size_t GoreScanner::KnownFormCount() const noexcept
	{
		return g_goreForms.size();
	}

	std::size_t GoreScanner::ActiveCount() const noexcept
	{
		return RemainsStore::Get().Size();
	}

	// ---- RemainsStore -------------------------------------------------------
	// 契约声明在 RemainsStore.h，实现集中在本文件，避免和扫描器各存一份状态。
	RemainsStore& RemainsStore::Get()
	{
		static RemainsStore instance;
		return instance;
	}

	void RemainsStore::WithLock(std::function<void(std::vector<GoreTarget>&)> a_fn)
	{
		if (!a_fn) {
			return;
		}
		std::scoped_lock lock{ m_lock };
		a_fn(m_items);
	}

	std::vector<GoreTarget> RemainsStore::Snapshot() const
	{
		std::scoped_lock lock{ m_lock };
		return m_items;
	}

	void RemainsStore::Erase(std::size_t a_index)
	{
		std::scoped_lock lock{ m_lock };
		if (a_index < m_items.size()) {
			m_items.erase(m_items.begin() + static_cast<std::ptrdiff_t>(a_index));
		}
	}

	void RemainsStore::Push(GoreTarget a_target)
	{
		std::scoped_lock lock{ m_lock };
		m_items.push_back(std::move(a_target));
	}

	std::size_t RemainsStore::Size() const
	{
		std::scoped_lock lock{ m_lock };
		return m_items.size();
	}
}
