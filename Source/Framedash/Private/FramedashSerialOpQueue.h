// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>

namespace Framedash
{
	// Each queue-file op rewrites the file from the previous op's result, so ops run one at a time
	// in submission order; WaitUntilIdle drains inline so shutdown never waits on a pool worker.
	class FSerialOpQueue : public std::enable_shared_from_this<FSerialOpQueue>
	{
	public:
		using FOp = std::function<void()>;
		using FScheduler = std::function<void(std::function<void()>)>;

		explicit FSerialOpQueue(FScheduler InScheduler);

		void Submit(FOp Op);
		void WaitUntilIdle();
		void CancelPendingAndWait();
		bool IsIdle();

	private:
		void RunFront(std::unique_lock<std::mutex>& Lock);
		void DrainOnWorker();

		FScheduler Scheduler;
		std::mutex Mutex;
		std::condition_variable OpFinished;
		std::deque<FOp> Ops;
		bool bRunning = false;
		bool bWorkerScheduled = false;
	};
}
