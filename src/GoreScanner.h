#pragma once

#include "Common.h"

namespace CF
{
	/// Discovers the REAL gore references placed by MaximumCarnage (and any
	/// additional user-configured gore base forms), tracks them, and finishes
	/// the digestion chain: when a beast has nibbled a GoreTarget down to ~0,
	/// disable the Hazard REFR and spawn a feces object in its place.
	class GoreScanner
	{
	public:
		static GoreScanner& Get();

		/// Resolve MC gore FormIDs by plugin name (load-order independent) and
		/// build the runtime FormID lookup set. Called on kDataLoaded.
		void Install();

		/// Scan nearby cells for live gore REFRs, then finalize consumed ones.
		void Tick(double a_now);

		/// Clear all state on load/revert.
		void Reset();

		[[nodiscard]] std::size_t KnownFormCount() const noexcept;
		[[nodiscard]] std::size_t ActiveCount() const noexcept;

	private:
		GoreScanner() = default;
	};
}
