// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

#include <algorithm>
#include <cstdint>

namespace Framedash
{
	// Acknowledgements drop the oldest N events, which is only correct while the file head is
	// exactly the in-memory restored prefix. So only acknowledgements move the head (the cap
	// drops the newest incoming events instead), and after any anomaly acknowledgements stop
	// for the session: a duplicate next launch is acceptable, deleting an unsent event is not.
	class FOfflineQueueState
	{
	public:
		void OnLoaded(int32_t Count, bool bReadSucceeded)
		{
			Size = bReadSucceeded ? std::max(Count, 0) : 0;
			bWritesBlocked = !bReadSucceeded;
			bAcknowledgementsLatched = !bReadSucceeded;
			bDiverged = false;
		}

		// A possibly delivered envelope is kept whole: a split part gets a new dedup token on resend.
		int32_t PlanAppend(int32_t IncomingCount, int32_t Cap, bool bWholeOnly = false) const
		{
			if (bWritesBlocked)
			{
				return 0;
			}
			const int32_t Incoming = std::max(IncomingCount, 0);
			const int32_t Accepted = std::min(Incoming, std::max(Cap - Size, 0));
			return bWholeOnly && Accepted < Incoming ? 0 : Accepted;
		}

		int32_t PlanDrop(int32_t Count) const
		{
			if (bWritesBlocked || bAcknowledgementsLatched)
			{
				return 0;
			}
			return std::min(std::max(Count, 0), Size);
		}

		void CommitWrite(int32_t NewSize)
		{
			Size = NewSize;
			bDiverged = false;
		}

		void OnWriteFailed()
		{
			bAcknowledgementsLatched = true;
			bDiverged = true;
		}

		void Latch()
		{
			bAcknowledgementsLatched = true;
		}

		bool CanWrite() const { return !bWritesBlocked; }
		bool IsLatched() const { return bAcknowledgementsLatched; }
		bool NeedsRewrite() const { return bDiverged && !bWritesBlocked; }
		int32_t GetSize() const { return Size; }

	private:
		int32_t Size = 0;
		bool bWritesBlocked = false;
		bool bAcknowledgementsLatched = false;
		bool bDiverged = false;
	};
}
