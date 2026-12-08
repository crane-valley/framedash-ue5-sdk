// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashSendStop.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

using Framedash::FSendStopSource;

namespace
{
struct FDeferred
{
	std::vector<std::function<void()>> Steps;

	void RunAll()
	{
		std::vector<std::function<void()>> Ready;
		Ready.swap(Steps);
		for (auto& Step : Ready)
		{
			Step();
		}
	}
};
}

TEST(SendStop, RetryScheduledBeforeBackgroundingDoesNotPostAfterIt)
{
	FSendStopSource Stop;
	FDeferred Ticker;
	int Posts = 0;
	const FSendStopSource::FToken Token = Stop.GetToken();
	Ticker.Steps.push_back([Token, &Posts]()
	{
		if (!FSendStopSource::IsStopped(Token))
		{
			++Posts;
		}
	});

	Stop.StopAll();
	Ticker.RunAll();

	EXPECT_EQ(Posts, 0);
}

TEST(SendStop, SplitContinuationDoesNotSendItsSecondHalf)
{
	FSendStopSource Stop;
	FDeferred Dispatches;
	std::vector<int> PostedHalves;
	const FSendStopSource::FToken ParentToken = Stop.GetToken();
	for (int Half = 0; Half < 2; ++Half)
	{
		Dispatches.Steps.push_back([ParentToken, Half, &PostedHalves]()
		{
			if (!FSendStopSource::IsStopped(ParentToken))
			{
				PostedHalves.push_back(Half);
			}
		});
	}

	Dispatches.Steps.front()();
	Dispatches.Steps.erase(Dispatches.Steps.begin());
	Stop.StopAll();
	Dispatches.RunAll();

	EXPECT_EQ(PostedHalves, std::vector<int>{0});
}

TEST(SendStop, LateCompletionDoesNotReport)
{
	FSendStopSource Stop;
	FDeferred Completions;
	int Reports = 0;
	const FSendStopSource::FToken Token = Stop.GetToken();
	Completions.Steps.push_back([Token, &Reports]()
	{
		if (!FSendStopSource::IsStopped(Token))
		{
			++Reports;
		}
	});

	Stop.StopAll();
	Completions.RunAll();

	EXPECT_EQ(Reports, 0);
}

TEST(SendStop, SendStartedAfterTheStopIsLive)
{
	FSendStopSource Stop;
	const FSendStopSource::FToken Before = Stop.GetToken();
	Stop.StopAll();
	const FSendStopSource::FToken After = Stop.GetToken();

	EXPECT_TRUE(FSendStopSource::IsStopped(Before));
	EXPECT_FALSE(FSendStopSource::IsStopped(After));

	Stop.StopAll();
	EXPECT_TRUE(FSendStopSource::IsStopped(After));
	EXPECT_FALSE(FSendStopSource::IsStopped(Stop.GetToken()));
}

TEST(SendStop, TokenOutlivesTheTransportThatIssuedIt)
{
	FSendStopSource::FToken Kept;
	FSendStopSource::FToken Abandoned;
	{
		FSendStopSource Stop;
		Abandoned = Stop.GetToken();
		Stop.StopAll();
		Kept = Stop.GetToken();
	}
	EXPECT_TRUE(FSendStopSource::IsStopped(Abandoned));
	EXPECT_FALSE(FSendStopSource::IsStopped(Kept));
	EXPECT_TRUE(FSendStopSource::IsStopped(FSendStopSource::FToken()));
}

TEST(SendStop, FallbackWorkerObservesTheStopThroughItsAbortFlag)
{
	FSendStopSource Stop;
	const FSendStopSource::FToken Token = Stop.GetToken();
	std::atomic<bool> bWorkerSawStop{false};
	std::thread Worker([Token, &bWorkerSawStop]()
	{
		const std::atomic<bool>& Abort = *Token;
		const auto GiveUp = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (!Abort.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < GiveUp)
		{
			std::this_thread::yield();
		}
		bWorkerSawStop = Abort.load(std::memory_order_acquire);
	});

	Stop.StopAll();
	Worker.join();

	EXPECT_TRUE(bWorkerSawStop.load());
}
