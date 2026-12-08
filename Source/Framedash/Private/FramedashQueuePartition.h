// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

#include <cstddef>
#include <cstdint>

namespace Framedash
{
	// FNV-1a 32-bit over the UTF-8 bytes of "<endpoint>\n<api key>", matching the Unity SDK's
	// FilePersistence.StableHashHex so both SDKs partition the offline queue identically.
	inline uint32_t QueuePartitionHash(const uint8_t* Utf8, size_t Length)
	{
		uint32_t Hash = 2166136261u;
		for (size_t Index = 0; Index < Length; ++Index)
		{
			Hash ^= Utf8[Index];
			Hash *= 16777619u;
		}
		return Hash;
	}
}
