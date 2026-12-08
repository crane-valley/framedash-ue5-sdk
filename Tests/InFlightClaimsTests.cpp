// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashInFlightClaims.h"
#include "FramedashOfflineQueueState.h"

#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

namespace
{
struct FBatch
{
	int32_t PersistedCount = 0;
	std::vector<bool> Claimed;

	FBatch(int32_t InPersistedCount, int32_t FreshCount)
		: PersistedCount(InPersistedCount)
		, Claimed(static_cast<size_t>(FreshCount), false)
	{
	}

	int32_t FreshCount() const
	{
		return static_cast<int32_t>(Claimed.size());
	}

	std::vector<int32_t> FailSlice(int32_t Offset, int32_t Count)
	{
		std::vector<int32_t> SliceIndices;
		Framedash::ClaimFailedSlice(Claimed, FreshCount(), PersistedCount, Offset, Count,
			[&SliceIndices](int32_t SliceIndex) { SliceIndices.push_back(SliceIndex); });
		return SliceIndices;
	}

	std::vector<int32_t> TakeRemaining()
	{
		std::vector<int32_t> FreshIndices;
		Framedash::ClaimRemaining(Claimed, FreshCount(),
			[&FreshIndices](int32_t FreshIndex) { FreshIndices.push_back(FreshIndex); });
		return FreshIndices;
	}
};
}

TEST(InFlightClaims, FailedChildIsNotPersistedAgainAtShutdown)
{
	FBatch Batch(0, 10);
	EXPECT_EQ(Batch.FailSlice(5, 5), (std::vector<int32_t>{0, 1, 2, 3, 4}));
	EXPECT_EQ(Batch.TakeRemaining(), (std::vector<int32_t>{0, 1, 2, 3, 4}));
}

TEST(InFlightClaims, DurablePrefixIsNeverClaimed)
{
	FBatch Batch(3, 7);
	EXPECT_EQ(Batch.FailSlice(0, 5), (std::vector<int32_t>{3, 4}));
	EXPECT_EQ(Batch.TakeRemaining(), (std::vector<int32_t>{2, 3, 4, 5, 6}));
}

TEST(InFlightClaims, BothChildrenFailingLeavesNothingForShutdown)
{
	FBatch Batch(2, 8);
	EXPECT_EQ(Batch.FailSlice(0, 5).size(), 3u);
	EXPECT_EQ(Batch.FailSlice(5, 5).size(), 5u);
	EXPECT_TRUE(Batch.TakeRemaining().empty());
}

TEST(InFlightClaims, RepeatedFailureOfTheSameSliceClaimsOnce)
{
	FBatch Batch(0, 4);
	EXPECT_EQ(Batch.FailSlice(0, 4).size(), 4u);
	EXPECT_TRUE(Batch.FailSlice(0, 4).empty());
	EXPECT_TRUE(Batch.FailSlice(2, 2).empty());
}

TEST(InFlightClaims, FailureAfterBackgroundPersistClaimsNothing)
{
	FBatch Batch(1, 5);
	EXPECT_EQ(Batch.TakeRemaining().size(), 5u);
	EXPECT_TRUE(Batch.FailSlice(0, 6).empty());
}

TEST(InFlightClaims, OutOfRangeSliceIsIgnored)
{
	FBatch Batch(0, 3);
	EXPECT_EQ(Batch.FailSlice(2, 4), (std::vector<int32_t>{0}));
	EXPECT_TRUE(Batch.FailSlice(-4, 2).empty());
}

TEST(InFlightClaims, AppendExtendsTheDurablePrefixOnlyWhenTheFileHeldExactlyIt)
{
	EXPECT_TRUE(Framedash::ExtendsDurablePrefix(true, 3, 3));
	EXPECT_TRUE(Framedash::ExtendsDurablePrefix(true, 0, 0));
	EXPECT_FALSE(Framedash::ExtendsDurablePrefix(true, 4, 3));
	EXPECT_FALSE(Framedash::ExtendsDurablePrefix(true, -1, 0));
	EXPECT_FALSE(Framedash::ExtendsDurablePrefix(false, 0, 0));
}

TEST(InFlightClaims, AsyncWaveOfAFullBufferFitsAnEmptyQueueWhole)
{
	constexpr int32_t kBatch = 100;
	constexpr int32_t kCap = 1000;
	const int32_t Wave = Framedash::PlanFlushWave(kCap + kBatch, 0, false, kBatch, kCap);
	Framedash::FOfflineQueueState State;
	State.OnLoaded(0, true);
	EXPECT_GT(Wave, 0);
	EXPECT_EQ(State.PlanAppend(Wave, kCap, true), Wave);
}

TEST(InFlightClaims, BlockingWaveStaysAtOneBatch)
{
	EXPECT_EQ(Framedash::PlanFlushWave(1100, 0, true, 100, 1000), 100);
	EXPECT_EQ(Framedash::PlanFlushWave(40, 0, true, 100, 1000), 40);
}

TEST(InFlightClaims, RestoredPrefixLeavesAlone)
{
	EXPECT_EQ(Framedash::PlanFlushWave(1100, 300, false, 100, 1000), 300);
	EXPECT_EQ(Framedash::PlanFlushWave(1100, 300, true, 100, 1000), 100);
	EXPECT_EQ(Framedash::PlanFlushWave(0, 300, false, 100, 1000), 0);
}

TEST(InFlightClaims, BackgroundingStopsAWaveTheQueueNowHoldsWhole)
{
	FBatch Wave(0, 5);
	EXPECT_EQ(Wave.TakeRemaining().size(), 5u);
	Framedash::FInFlightStopPlan Plan;
	Plan.AddWave(Wave.Claimed, Wave.FreshCount());
	EXPECT_TRUE(Plan.ShouldStop());
}

TEST(InFlightClaims, BackgroundingKeepsSendingAWaveTheQueueRefused)
{
	FBatch Wave(0, 5);
	Framedash::FInFlightStopPlan Plan;
	Plan.AddWave(Wave.Claimed, Wave.FreshCount());
	EXPECT_FALSE(Plan.ShouldStop());
}

TEST(InFlightClaims, BackgroundingKeepsSendingAWaveWithAnUnclaimedEvent)
{
	FBatch Wave(0, 6);
	EXPECT_EQ(Wave.FailSlice(0, 5).size(), 5u);
	Framedash::FInFlightStopPlan Plan;
	Plan.AddWave(Wave.Claimed, Wave.FreshCount());
	EXPECT_FALSE(Plan.ShouldStop());
}

TEST(InFlightClaims, BackgroundingLeavesAPrefixOnlyWaveToItsAcknowledgement)
{
	FBatch PrefixWave(300, 0);
	Framedash::FInFlightStopPlan Plan;
	Plan.AddWave(PrefixWave.Claimed, PrefixWave.FreshCount());
	EXPECT_FALSE(Plan.ShouldStop());
	EXPECT_FALSE(Framedash::FInFlightStopPlan().ShouldStop());
}

TEST(InFlightClaims, OneWaveStillOwnedBySendingBlocksTheStop)
{
	FBatch Persisted(0, 4);
	Persisted.TakeRemaining();
	FBatch Refused(0, 4);
	FBatch PrefixWave(10, 0);
	Framedash::FInFlightStopPlan Plan;
	Plan.AddWave(PrefixWave.Claimed, PrefixWave.FreshCount());
	Plan.AddWave(Persisted.Claimed, Persisted.FreshCount());
	EXPECT_TRUE(Plan.ShouldStop());
	Plan.AddWave(Refused.Claimed, Refused.FreshCount());
	EXPECT_FALSE(Plan.ShouldStop());
}

TEST(InFlightClaims, ShutdownSavesASentBatchWholeOrNotAtAll)
{
	constexpr int32_t kCap = 1000;
	Framedash::FOfflineQueueState State;
	State.OnLoaded(kCap - 20, true);
	EXPECT_EQ(State.PlanAppend(40, kCap, true), 0);
	EXPECT_EQ(State.PlanAppend(20, kCap, true), 20);
	EXPECT_EQ(State.PlanAppend(40, kCap, false), 20);
}

TEST(InFlightClaims, ShutdownStopsSendingOnlyWhenTheQueueSavedEveryInFlightBatch)
{
	EXPECT_TRUE(Framedash::ShutdownQueueOwnsInFlight(true, 0));
	EXPECT_FALSE(Framedash::ShutdownQueueOwnsInFlight(true, 40));
}

TEST(InFlightClaims, ShutdownWithTheQueueOffNeverStopsARequestUnderWay)
{
	EXPECT_FALSE(Framedash::ShutdownQueueOwnsInFlight(false, 0));
	EXPECT_FALSE(Framedash::ShutdownQueueOwnsInFlight(false, 40));
}
