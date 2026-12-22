#pragma once

#include "Common.h"

namespace CF
{
	class Settings
	{
	public:
		static Settings& Get();

		void Load();
		void Reload() { Load(); }

		// --- master switches -------------------------------------------------
		bool enabled{ true };
		bool eatMCGore{ true };          // scan MaximumCarnage.esp HAZD gore
		bool spawnFeces{ true };
		bool playEatAnimation{ true };

		// --- perception / pacing ---------------------------------------------
		float noticeRadius{ 2500.0f };   // how far beasts sense gore (cm)
		float eatDistance{ 90.0f };      // close enough to nibble
		float scanIntervalSeconds{ 0.5f };
		float nibbleSeconds{ 6.0f };     // time to shrink one gore pile to nothing
		float nibbleBites{ 6.0f };       // visible bite steps (scale staircase)

		// --- feces -----------------------------------------------------------
		float fecesChance{ 100.0f };
		float fecesLifetime{ 420.0f };
		std::uint32_t fecesForm{ 0 };    // base MSTT/STAT form for feces (optional)
		std::string   fecesFormSource{ "" };

		// --- extra gore sources (NGD / VioLens / user mods) -------------------
		// Comma-separated "0xLOCALID~Mod.esp" entries resolved at load.
		std::string extraGoreForms{ "" };

		// --- animation event names -------------------------------------------
		std::string eatAnimCarnivore{ "CarrionFeastEat" };
		std::string eatAnimScavenger{ "CarrionFeastGnaw" };
		std::string eatAnimHerbivore{ "CarrionFeastGraze" };

		// --- limits ----------------------------------------------------------
		int  maxActiveGore{ 256 };
		int  maxEatersPerGore{ 1 };
		int  verbose{ 1 };

	private:
		Settings() = default;
	};
}
