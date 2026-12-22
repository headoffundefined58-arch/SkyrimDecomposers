#include "PCH.h"

#include "Settings.h"

namespace
{
	using IniMap = std::unordered_map<std::string, std::string>;

	constexpr const char* kIniPath = "Data\\SKSE\\Plugins\\SkyrimDecomposers.ini";
	constexpr const char* kIniPathAlt = "..\\Data\\SKSE\\Plugins\\SkyrimDecomposers.ini";

	[[nodiscard]] std::string Trim(std::string a_value)
	{
		const auto first = a_value.find_first_not_of(" \t\r\n");
		if (first == std::string::npos) {
			return {};
		}
		const auto last = a_value.find_last_not_of(" \t\r\n");
		return a_value.substr(first, last - first + 1);
	}

	void ParseIni(std::istream& a_stream, IniMap& a_out)
	{
		std::string line;
		while (std::getline(a_stream, line)) {
			if (!line.empty() && line.back() == '\r') {
				line.pop_back();
			}
			const std::string trimmed = Trim(line);
			if (trimmed.empty() || trimmed[0] == ';' || trimmed[0] == '#' || trimmed[0] == '[') {
				continue;
			}
			const auto eq = trimmed.find('=');
			if (eq == std::string::npos) {
				continue;
			}
			std::string key = Trim(trimmed.substr(0, eq));
			std::string value = Trim(trimmed.substr(eq + 1));
			if (const auto semi = value.find(" ;"); semi != std::string::npos) {
				value = Trim(value.substr(0, semi));
			}
			a_out.insert_or_assign(std::move(key), std::move(value));
		}
	}

	[[nodiscard]] bool GetBool(const IniMap& m, const char* k, bool d)
	{
		const auto it = m.find(k);
		if (it == m.end()) {
			return d;
		}
		const auto& v = it->second;
		return v == "1" || v == "true" || v == "True" || v == "yes" || v == "on";
	}

	[[nodiscard]] int GetInt(const IniMap& m, const char* k, int d)
	{
		const auto it = m.find(k);
		if (it == m.end()) {
			return d;
		}
		try {
			return std::stoi(it->second);
		} catch (...) {
			return d;
		}
	}

	[[nodiscard]] float GetFloat(const IniMap& m, const char* k, float d)
	{
		const auto it = m.find(k);
		if (it == m.end()) {
			return d;
		}
		try {
			const float v = std::stof(it->second);
			return (v == v) ? v : d;
		} catch (...) {
			return d;
		}
	}

	[[nodiscard]] std::string GetStr(const IniMap& m, const char* k, const char* d)
	{
		const auto it = m.find(k);
		return it == m.end() ? std::string{ d } : it->second;
	}

	[[nodiscard]] std::uint32_t GetForm(const IniMap& m, const char* k)
	{
		const auto it = m.find(k);
		if (it == m.end()) {
			return 0;
		}
		try {
			return static_cast<std::uint32_t>(std::stoul(it->second, nullptr, 0));
		} catch (...) {
			return 0;
		}
	}

	[[nodiscard]] float Clamp(float v, float lo, float hi) noexcept
	{
		if (!(v == v)) {
			return lo;
		}
		return std::clamp(v, lo, hi);
	}

	[[nodiscard]] std::filesystem::path ResolveIniPath()
	{
		std::error_code ec;
		for (const char* candidate : { kIniPath, kIniPathAlt }) {
			if (std::filesystem::exists(candidate, ec)) {
				return std::filesystem::path{ candidate };
			}
		}
		return std::filesystem::path{ kIniPath };
	}
}

namespace CF
{
	Settings& Settings::Get()
	{
		static Settings instance;
		return instance;
	}

	void Settings::Load()
	{
		IniMap m;
		const auto path = ResolveIniPath();
		if (std::ifstream in(path); in.good()) {
			ParseIni(in, m);
		}

		enabled = GetBool(m, "bEnabled", true);
		eatMCGore = GetBool(m, "bEatMCGore", true);
		spawnFeces = GetBool(m, "bSpawnFeces", true);
		playEatAnimation = GetBool(m, "bPlayEatAnimation", true);

		noticeRadius = Clamp(GetFloat(m, "fNoticeRadius", noticeRadius), 100.0f, 20000.0f);
		eatDistance = Clamp(GetFloat(m, "fEatDistance", eatDistance), 20.0f, 1000.0f);
		scanIntervalSeconds = Clamp(GetFloat(m, "fScanIntervalSeconds", scanIntervalSeconds), 0.1f, 5.0f);
		nibbleSeconds = Clamp(GetFloat(m, "fNibbleSeconds", nibbleSeconds), 0.5f, 120.0f);
		nibbleBites = Clamp(GetFloat(m, "fNibbleBites", nibbleBites), 1.0f, 32.0f);

		fecesChance = Clamp(GetFloat(m, "fFecesChance", fecesChance), 0.0f, 100.0f);
		fecesLifetime = Clamp(GetFloat(m, "fFecesLifetime", fecesLifetime), 10.0f, 86400.0f);
		fecesForm = GetForm(m, "uFecesForm");
		fecesFormSource = GetStr(m, "sFecesFormSource", "");

		extraGoreForms = GetStr(m, "sExtraGoreForms", "");
		eatAnimCarnivore = GetStr(m, "sEatAnimCarnivore", eatAnimCarnivore.c_str());
		eatAnimScavenger = GetStr(m, "sEatAnimScavenger", eatAnimScavenger.c_str());
		eatAnimHerbivore = GetStr(m, "sEatAnimHerbivore", eatAnimHerbivore.c_str());

		maxActiveGore = Clamp(GetInt(m, "iMaxActiveGore", maxActiveGore), 8, 512);
		maxEatersPerGore = Clamp(GetInt(m, "iMaxEatersPerGore", maxEatersPerGore), 1, 8);
		verbose = Clamp(GetInt(m, "iVerbose", verbose), 0, 2);
	}
}
