// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

#include <algorithm>
#include <cstdint>

namespace Framedash
{
	// Fresh events reach the offline queue piecemeal (a failed split child, backgrounding,
	// shutdown); claiming each first persists it at most once. Claimed is indexed by fresh position.
	template <typename TClaimed, typename TOnClaim>
	void ClaimFailedSlice(TClaimed& Claimed, int32_t FreshCount, int32_t PersistedCount,
		int32_t SliceOffset, int32_t SliceCount, TOnClaim&& OnClaim)
	{
		for (int32_t SliceIndex = 0; SliceIndex < SliceCount; ++SliceIndex)
		{
			const int32_t FreshIndex = SliceOffset + SliceIndex - PersistedCount;
			if (FreshIndex < 0 || FreshIndex >= FreshCount || Claimed[FreshIndex])
			{
				continue;
			}
			Claimed[FreshIndex] = true;
			OnClaim(SliceIndex);
		}
	}

	// Anything else already on disk would sit between the prefix and the append and misalign acks.
	inline bool ExtendsDurablePrefix(bool bSaved, int32_t PriorSize, int32_t DurablePrefix)
	{
		return bSaved && PriorSize >= 0 && PriorSize == DurablePrefix;
	}

	inline int32_t PlanFlushWave(int32_t BufferedCount, int32_t DurablePrefixCount, bool bBlocking,
		int32_t MaxBatchSize, int32_t MaxPersistedEvents)
	{
		int32_t Count = std::max(BufferedCount, 0);
		const int32_t Prefix = std::min(std::max(DurablePrefixCount, 0), Count);
		if (Prefix > 0)
		{
			Count = Prefix;
		}
		const int32_t Cap = bBlocking ? MaxBatchSize : MaxPersistedEvents;
		return std::min(Count, std::max(Cap, 0));
	}

	template <typename TClaimed, typename TOnClaim>
	void ClaimRemaining(TClaimed& Claimed, int32_t FreshCount, TOnClaim&& OnClaim)
	{
		for (int32_t FreshIndex = 0; FreshIndex < FreshCount; ++FreshIndex)
		{
			if (Claimed[FreshIndex])
			{
				continue;
			}
			Claimed[FreshIndex] = true;
			OnClaim(FreshIndex);
		}
	}

	template <typename TClaimed>
	int32_t CountUnclaimed(const TClaimed& Claimed, int32_t FreshCount)
	{
		int32_t Count = 0;
		for (int32_t FreshIndex = 0; FreshIndex < FreshCount; ++FreshIndex)
		{
			if (!Claimed[FreshIndex])
			{
				++Count;
			}
		}
		return Count;
	}

	// Stopping the transport abandons every wave it is sending, so it is allowed only when no wave
	// still has an unclaimed fresh event (the send is its only owner), and is worth doing only when a
	// wave moved to the queue: a prefix-only wave is already on disk and is acknowledged on delivery.
	class FInFlightStopPlan
	{
	public:
		template <typename TClaimed>
		void AddWave(const TClaimed& Claimed, int32_t FreshCount)
		{
			if (FreshCount <= 0)
			{
				return;
			}
			if (CountUnclaimed(Claimed, FreshCount) > 0)
			{
				bSendOwnsAWave = true;
			}
			else
			{
				bQueueOwnsAWave = true;
			}
		}

		bool ShouldStop() const
		{
			return bQueueOwnsAWave && !bSendOwnsAWave;
		}

	private:
		bool bQueueOwnsAWave = false;
		bool bSendOwnsAWave = false;
	};

	// With the queue off, or for a batch the queue refused, a request still under way is the only
	// delivery those events get.
	inline bool ShutdownQueueOwnsInFlight(bool bQueueEnabled, int32_t RefusedInFlightCount)
	{
		return bQueueEnabled && RefusedInFlightCount == 0;
	}
}
