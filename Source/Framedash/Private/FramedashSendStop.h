// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

#include <atomic>
#include <memory>

namespace Framedash
{
	// A send whose batch another path took over must not resume; later sends must. The token is
	// also the direct-socket fallback's abort flag, which a worker thread reads.
	class FSendStopSource
	{
	public:
		using FToken = std::shared_ptr<const std::atomic<bool>>;

		FToken GetToken() const
		{
			return Current;
		}

		void StopAll()
		{
			Current->store(true, std::memory_order_release);
			Current = std::make_shared<std::atomic<bool>>(false);
		}

		static bool IsStopped(const FToken& Token)
		{
			return !Token || Token->load(std::memory_order_acquire);
		}

	private:
		std::shared_ptr<std::atomic<bool>> Current = std::make_shared<std::atomic<bool>>(false);
	};
}
