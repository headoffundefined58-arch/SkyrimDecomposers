#pragma once

#include "Common.h"

// ---------------------------------------------------------------------------
// Shared store of live gore references discovered in the world.
// The ONLY bridge between GoreScanner (discover / despawn / feces) and
// FeedingAnimator (nibble / shrink). Never hold a vector reference across a
// tick boundary - always re-lock; the vector may reallocate.
// ---------------------------------------------------------------------------

namespace CF
{
	class RemainsStore
	{
	public:
		static RemainsStore& Get();

		void WithLock(std::function<void(std::vector<GoreTarget>&)> a_fn);
		[[nodiscard]] std::vector<GoreTarget> Snapshot() const;
		void Erase(std::size_t a_index);
		void Push(GoreTarget a_target);
		[[nodiscard]] std::size_t Size() const;

	private:
		RemainsStore() = default;

		mutable std::mutex      m_lock;
		std::vector<GoreTarget> m_items;
	};
}
