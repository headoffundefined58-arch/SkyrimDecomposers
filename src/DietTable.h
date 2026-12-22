#pragma once

#include "Common.h"

namespace CF
{
	/// Infers what a creature eats from its race/keywords.
	class DietTable
	{
	public:
		static DietTable& Get();

		[[nodiscard]] Diet Classify(const RE::Actor* a_actor) const;
		[[nodiscard]] bool CanEat(Diet a_diet, GoreKind a_kind) const noexcept;
		[[nodiscard]] bool IsPredator(const RE::Actor* a_actor) const;
		[[nodiscard]] bool IsCarrionSeeker(const RE::Actor* a_actor) const;
		[[nodiscard]] const char* RaceName(const RE::Actor* a_actor) const;

	private:
		DietTable() = default;
		[[nodiscard]] Diet ClassifyRace(const RE::TESRace* a_race) const;
	};
}
