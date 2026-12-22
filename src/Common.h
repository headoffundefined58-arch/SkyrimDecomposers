#pragma once

// ---------------------------------------------------------------------------
// CarrionFeast - shared vocabulary (v0.2: eat the REAL gore objects)
//
// v0.1 assumed the gore mods only had effects and generated our own remains.
// That was wrong: MaximumCarnage.bsa ships 186 HAZD records whose MODL points
// to real 3D gore models (GutsBigF.nif, goredHum.nif, biBits*.nif...). Those
// Hazards are live TESObjectREFRs in the world. This plugin now SCANS for them
// and lets beasts nibble them down to nothing, piece by piece.
// ---------------------------------------------------------------------------

namespace CF
{
	enum class Diet : std::uint8_t
	{
		kNone = 0,
		kCarnivore,
		kScavenger,
		kOmnivore,
		kHerbivore
	};

	/// What kind of real-world gore object we found.
	enum class GoreKind : std::uint8_t
	{
		kNone = 0,
		kGuts,        // MC_Guts*Debris   - organs / entrails
		kGoredBody,   // MC_Debris*       - gored carcass / body part
		kBiBits,      // MC_BiBits*       - bisection chunks
		kHead,        // severed head (MC/NGD)
		kLimb,        // severed limb (MC/VioLens)
		kFeces,       // digestion end product created by this plugin
		kTotal
	};

	enum class FeedState : std::uint8_t
	{
		kFresh = 0,
		kApproaching,
		kEating,
		kConsumed
	};

	[[nodiscard]] constexpr bool IsGore(GoreKind a_kind) noexcept
	{
		return a_kind >= GoreKind::kGuts && a_kind <= GoreKind::kLimb;
	}

	[[nodiscard]] const char* DietName(Diet a_diet) noexcept;
	[[nodiscard]] const char* GoreKindName(GoreKind a_kind) noexcept;

	/// Monotonic seconds; steady_clock ignores game timescale changes.
	[[nodiscard]] inline double NowSeconds() noexcept
	{
		using clock = std::chrono::steady_clock;
		return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
	}

	/// A live gore reference discovered in the world (NOT spawned by us).
	struct GoreTarget
	{
		RE::ObjectRefHandle ref{};
		RE::FormID          baseForm{ 0 };
		GoreKind            kind{ GoreKind::kNone };
		FeedState           state{ FeedState::kFresh };
		RE::ActorHandle     eater{};
		float               initialScale{ 1.0f };
		float               scale{ 1.0f };       // shrinks as the beast nibbles
		float               posX{ 0.0f };
		float               posY{ 0.0f };
		float               posZ{ 0.0f };
		double              discoveredAt{ 0.0 };
		double              eatStartedAt{ 0.0 };
	};

	/// Used to describe a corpse/prey death for optional plant/corpse behaviour.
	struct KillInfo
	{
		RE::ActorHandle victim{};
		RE::ActorHandle killer{};
		RE::ActorHandle player{};
		float           posX{ 0.0f };
		float           posY{ 0.0f };
		float           posZ{ 0.0f };
		bool            victimHumanoid{ false };
		bool            victimIsPrey{ false };
		double          at{ 0.0 };
	};
}
