// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashSerialOpQueue.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

using Framedash::FSerialOpQueue;

namespace
{
struct FManualScheduler
{
	std::vector<std::function<void()>> Pending;

	FSerialOpQueue::FScheduler Get()
	{
		return [this](std::function<void()> Work) { Pending.push_back(std::move(Work)); };
	}

	void RunAll()
	{
		std::vector<std::function<void()>> Work;
		Work.swap(Pending);
		for (auto& Item : Work)
		{
			Item();
		}
	}
};

struct FThreadScheduler
{
	std::mutex Mutex;
	std::vector<std::thread> Threads;

	FSerialOpQueue::FScheduler Get()
	{
		return [this](std::function<void()> Work)
		{
			std::lock_guard<std::mutex> Lock(Mutex);
			Threads.emplace_back(std::move(Work));
		};
	}

	~FThreadScheduler()
	{
		std::lock_guard<std::mutex> Lock(Mutex);
		for (auto& Thread : Threads)
		{
			Thread.join();
		}
	}
};
}

TEST(SerialOpQueue, WorkerRunsOpsInSubmissionOrder)
{
	FManualScheduler Scheduler;
	auto Queue = std::make_shared<FSerialOpQueue>(Scheduler.Get());
	std::vector<int> Order;
	Queue->Submit([&Order]() { Order.push_back(1); });
	Queue->Submit([&Order]() { Order.push_back(2); });
	Queue->Submit([&Order]() { Order.push_back(3); });

	EXPECT_TRUE(Order.empty());
	ASSERT_EQ(Scheduler.Pending.size(), 1u);
	Scheduler.RunAll();
	EXPECT_EQ(Order, (std::vector<int>{1, 2, 3}));
}

TEST(SerialOpQueue, WaitUntilIdleRunsUnscheduledOpsInline)
{
	FManualScheduler Scheduler;
	auto Queue = std::make_shared<FSerialOpQueue>(Scheduler.Get());
	std::vector<int> Order;
	Queue->Submit([&Order]() { Order.push_back(1); });
	Queue->Submit([&Order]() { Order.push_back(2); });

	Queue->WaitUntilIdle();
	EXPECT_EQ(Order, (std::vector<int>{1, 2}));

	Scheduler.RunAll();
	EXPECT_EQ(Order, (std::vector<int>{1, 2}));

	Queue->Submit([&Order]() { Order.push_back(3); });
	ASSERT_EQ(Scheduler.Pending.size(), 1u);
	Scheduler.RunAll();
	EXPECT_EQ(Order, (std::vector<int>{1, 2, 3}));
}

TEST(SerialOpQueue, OpSubmittedByAnOpRunsAfterIt)
{
	FManualScheduler Scheduler;
	auto Queue = std::make_shared<FSerialOpQueue>(Scheduler.Get());
	std::vector<int> Order;
	FSerialOpQueue* RawQueue = Queue.get();
	Queue->Submit([&Order, RawQueue]()
	{
		Order.push_back(1);
		RawQueue->Submit([&Order]() { Order.push_back(3); });
		Order.push_back(2);
	});

	Scheduler.RunAll();
	EXPECT_EQ(Order, (std::vector<int>{1, 2, 3}));
}

TEST(SerialOpQueue, WithoutSchedulerOpsWaitForWaitUntilIdle)
{
	auto Queue = std::make_shared<FSerialOpQueue>(FSerialOpQueue::FScheduler());
	int Runs = 0;
	Queue->Submit([&Runs]() { ++Runs; });
	EXPECT_EQ(Runs, 0);
	Queue->WaitUntilIdle();
	EXPECT_EQ(Runs, 1);
}

TEST(SerialOpQueue, ConcurrentWorkerAndWaiterNeverOverlapAndKeepOrder)
{
	FThreadScheduler Scheduler;
	auto Queue = std::make_shared<FSerialOpQueue>(Scheduler.Get());
	std::mutex OrderMutex;
	std::vector<int> Order;
	std::atomic<int> Running{0};
	std::atomic<int> MaxRunning{0};

	constexpr int OpCount = 200;
	for (int Index = 0; Index < OpCount; ++Index)
	{
		Queue->Submit([&, Index]()
		{
			const int Now = ++Running;
			int Seen = MaxRunning.load();
			while (Now > Seen && !MaxRunning.compare_exchange_weak(Seen, Now))
			{
			}
			if (Index % 16 == 0)
			{
				std::this_thread::sleep_for(std::chrono::microseconds(200));
			}
			{
				std::lock_guard<std::mutex> Lock(OrderMutex);
				Order.push_back(Index);
			}
			--Running;
		});
		if (Index % 50 == 25)
		{
			Queue->WaitUntilIdle();
		}
	}
	Queue->WaitUntilIdle();

	std::lock_guard<std::mutex> Lock(OrderMutex);
	ASSERT_EQ(static_cast<int>(Order.size()), OpCount);
	for (int Index = 0; Index < OpCount; ++Index)
	{
		EXPECT_EQ(Order[Index], Index);
	}
	EXPECT_EQ(MaxRunning.load(), 1);
}

TEST(SerialOpQueue, IsIdleOnlyWhenNothingIsQueuedOrRunning)
{
	FManualScheduler Scheduler;
	auto Queue = std::make_shared<FSerialOpQueue>(Scheduler.Get());
	EXPECT_TRUE(Queue->IsIdle());

	bool bSawBusyInsideOp = false;
	FSerialOpQueue* RawQueue = Queue.get();
	Queue->Submit([&bSawBusyInsideOp, RawQueue]() { bSawBusyInsideOp = !RawQueue->IsIdle(); });
	EXPECT_FALSE(Queue->IsIdle());

	Scheduler.RunAll();
	EXPECT_TRUE(bSawBusyInsideOp);
	EXPECT_TRUE(Queue->IsIdle());
}

TEST(SerialOpQueue, CancelPendingAndWaitDropsOpsThatHaveNotStarted)
{
	FManualScheduler Scheduler;
	auto Queue = std::make_shared<FSerialOpQueue>(Scheduler.Get());
	int Ran = 0;
	Queue->Submit([&Ran]() { ++Ran; });
	Queue->Submit([&Ran]() { ++Ran; });

	Queue->CancelPendingAndWait();
	Scheduler.RunAll();

	EXPECT_EQ(Ran, 0);
	EXPECT_TRUE(Queue->IsIdle());
}

TEST(SerialOpQueue, CancelPendingAndWaitWaitsForAWorkerOpWithoutRunningTheRest)
{
	std::mutex Mutex;
	std::condition_variable Changed;
	bool bStarted = false;
	bool bRelease = false;
	std::atomic<int> LaterRuns{0};
	std::vector<std::thread> Workers;
	auto Queue = std::make_shared<FSerialOpQueue>(
		[&Workers](std::function<void()> Work) { Workers.emplace_back(std::move(Work)); });
	Queue->Submit([&]()
	{
		std::unique_lock<std::mutex> Lock(Mutex);
		bStarted = true;
		Changed.notify_all();
		Changed.wait(Lock, [&]() { return bRelease; });
	});
	auto LaterOpState = std::make_shared<int>(0);
	const std::weak_ptr<int> LaterOpAlive = LaterOpState;
	Queue->Submit([LaterOpState, &LaterRuns]() { ++LaterRuns; });
	LaterOpState.reset();
	{
		std::unique_lock<std::mutex> Lock(Mutex);
		Changed.wait(Lock, [&]() { return bStarted; });
	}

	std::atomic<bool> bReturned{false};
	std::thread Canceller([&]()
	{
		Queue->CancelPendingAndWait();
		bReturned = true;
	});
	const auto GiveUpAt = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (!LaterOpAlive.expired() && std::chrono::steady_clock::now() < GiveUpAt)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	EXPECT_TRUE(LaterOpAlive.expired());
	EXPECT_FALSE(bReturned.load());
	{
		std::lock_guard<std::mutex> Lock(Mutex);
		bRelease = true;
	}
	Changed.notify_all();
	Canceller.join();
	for (auto&& Worker : Workers)
	{
		Worker.join();
	}

	EXPECT_TRUE(bReturned.load());
	EXPECT_EQ(LaterRuns.load(), 0);
	EXPECT_TRUE(Queue->IsIdle());
}
