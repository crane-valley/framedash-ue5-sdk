// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

#include <mutex>
#include <set>
#include <string>

namespace Framedash
{
	// GameInstances in one process (PIE clients) cannot see each other's OS file locks on
	// every platform, so the single-writer rule is also enforced in process.
	class FPartitionClaims
	{
	public:
		bool TryClaim(const std::string& Key)
		{
			std::lock_guard<std::mutex> Lock(Mutex);
			return Claimed.insert(Key).second;
		}

		void Release(const std::string& Key)
		{
			std::lock_guard<std::mutex> Lock(Mutex);
			Claimed.erase(Key);
		}

	private:
		std::mutex Mutex;
		std::set<std::string> Claimed;
	};
}
