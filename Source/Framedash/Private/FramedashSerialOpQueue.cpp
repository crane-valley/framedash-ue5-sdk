// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashSerialOpQueue.h"

#include <utility>

namespace Framedash
{
	FSerialOpQueue::FSerialOpQueue(FScheduler InScheduler)
		: Scheduler(std::move(InScheduler))
	{
	}

	void FSerialOpQueue::Submit(FOp Op)
	{
		bool bSchedule = false;
		{
			std::lock_guard<std::mutex> Lock(Mutex);
			Ops.push_back(std::move(Op));
			if (Scheduler && !bWorkerScheduled)
			{
				bWorkerScheduled = true;
				bSchedule = true;
			}
		}
		if (bSchedule)
		{
			std::shared_ptr<FSerialOpQueue> Self = shared_from_this();
			Scheduler([Self]() { Self->DrainOnWorker(); });
		}
	}

	void FSerialOpQueue::WaitUntilIdle()
	{
		std::unique_lock<std::mutex> Lock(Mutex);
		while (true)
		{
			if (bRunning)
			{
				OpFinished.wait(Lock);
				continue;
			}
			if (Ops.empty())
			{
				return;
			}
			RunFront(Lock);
		}
	}

	// The discarding shutdown deletes what the dropped ops would write. An op already running on a
	// worker is waited for, never run on the caller, where its log would land inside that shutdown.
	void FSerialOpQueue::CancelPendingAndWait()
	{
		std::deque<FOp> Cancelled;
		{
			std::lock_guard<std::mutex> Lock(Mutex);
			Cancelled.swap(Ops);
		}
		// Destroyed unlocked, like the captures of an op that ran: they can hold the provider's claim.
		Cancelled.clear();
		std::unique_lock<std::mutex> Lock(Mutex);
		OpFinished.wait(Lock, [this]() { return !bRunning; });
	}

	bool FSerialOpQueue::IsIdle()
	{
		std::lock_guard<std::mutex> Lock(Mutex);
		return Ops.empty() && !bRunning;
	}

	void FSerialOpQueue::RunFront(std::unique_lock<std::mutex>& Lock)
	{
		FOp Op = std::move(Ops.front());
		Ops.pop_front();
		bRunning = true;
		Lock.unlock();
		if (Op)
		{
			Op();
		}
		// Captured state (the provider and its writer lock) must be gone before the queue reads
		// as idle, or a re-initialization could find the partition still claimed.
		Op = nullptr;
		Lock.lock();
		bRunning = false;
		OpFinished.notify_all();
	}

	void FSerialOpQueue::DrainOnWorker()
	{
		std::unique_lock<std::mutex> Lock(Mutex);
		while (true)
		{
			OpFinished.wait(Lock, [this]() { return !bRunning; });
			if (Ops.empty())
			{
				bWorkerScheduled = false;
				return;
			}
			RunFront(Lock);
		}
	}
}
