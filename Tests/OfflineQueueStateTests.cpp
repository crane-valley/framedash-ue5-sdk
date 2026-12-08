// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashOfflineQueueState.h"

#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

using Framedash::FOfflineQueueState;

namespace
{
constexpr int32_t kCap = 1000;

struct FQueueModel
{
	FOfflineQueueState State;
	std::vector<int> Mirror;
	std::vector<int> Disk;
	bool bWriteFails = false;

	void Load(const std::vector<int>& File)
	{
		Mirror = File;
		Disk = File;
		State.OnLoaded(static_cast<int32_t>(File.size()), true);
	}

	bool Write(const std::vector<int>& Next)
	{
		if (bWriteFails)
		{
			Disk.clear();
			State.OnWriteFailed();
			return false;
		}
		Disk = Next;
		Mirror = Next;
		State.CommitWrite(static_cast<int32_t>(Next.size()));
		return true;
	}

	bool Append(const std::vector<int>& Events)
	{
		const int32_t Accepted = State.PlanAppend(static_cast<int32_t>(Events.size()), kCap);
		std::vector<int> Next = Mirror;
		Next.insert(Next.end(), Events.begin(), Events.begin() + Accepted);
		return Write(Next);
	}

	bool DropOldest(int32_t Count)
	{
		const int32_t Drop = State.PlanDrop(Count);
		if (Drop == 0)
		{
			return true;
		}
		std::vector<int> Next(Mirror.begin() + Drop, Mirror.end());
		return Write(Next);
	}
};

std::vector<int> Range(int Begin, int End)
{
	std::vector<int> Values;
	for (int Value = Begin; Value < End; ++Value)
	{
		Values.push_back(Value);
	}
	return Values;
}
}

TEST(OfflineQueueState, AppendOverTheCapKeepsTheHeadAndDropsNewestIncoming)
{
	FQueueModel Model;
	Model.Load(Range(0, 998));
	ASSERT_TRUE(Model.Append({5000, 5001, 5002}));

	ASSERT_EQ(Model.Disk.size(), 1000u);
	EXPECT_EQ(Model.Disk.front(), 0);
	EXPECT_EQ(Model.Disk[998], 5000);
	EXPECT_EQ(Model.Disk[999], 5001);
}

TEST(OfflineQueueState, AcknowledgementAfterACappedAppendRemovesOnlyTheRestoredPrefix)
{
	FQueueModel Model;
	Model.Load(Range(0, 1000));
	ASSERT_TRUE(Model.Append({5000}));
	ASSERT_TRUE(Model.DropOldest(1000));
	EXPECT_TRUE(Model.Disk.empty());

	ASSERT_TRUE(Model.Append({6000}));
	EXPECT_EQ(Model.Disk, (std::vector<int>{6000}));
}

TEST(OfflineQueueState, FailedWriteLatchesAcknowledgementsForTheSession)
{
	FQueueModel Model;
	Model.Load(Range(0, 4));
	Model.bWriteFails = true;
	EXPECT_FALSE(Model.Append({10}));
	EXPECT_TRUE(Model.State.IsLatched());

	Model.bWriteFails = false;
	ASSERT_TRUE(Model.DropOldest(2));
	EXPECT_EQ(Model.Mirror, (std::vector<int>{0, 1, 2, 3}));
}

TEST(OfflineQueueState, ReplaceThatLostTheFileIsHealedFromTheMirror)
{
	FQueueModel Model;
	Model.Load(Range(0, 3));
	Model.bWriteFails = true;
	EXPECT_FALSE(Model.DropOldest(1));
	EXPECT_TRUE(Model.Disk.empty());
	EXPECT_TRUE(Model.State.NeedsRewrite());

	Model.bWriteFails = false;
	ASSERT_TRUE(Model.Write(Model.Mirror));
	EXPECT_EQ(Model.Disk, (std::vector<int>{0, 1, 2}));
	EXPECT_FALSE(Model.State.NeedsRewrite());
}

TEST(OfflineQueueState, ExplicitLatchStopsLaterAcknowledgements)
{
	FQueueModel Model;
	Model.Load(Range(0, 6));
	ASSERT_TRUE(Model.DropOldest(2));
	Model.State.Latch();
	ASSERT_TRUE(Model.DropOldest(2));
	EXPECT_EQ(Model.Disk, (std::vector<int>{2, 3, 4, 5}));
}

TEST(OfflineQueueState, ReadFailureBlocksWritesAndAcknowledgements)
{
	FOfflineQueueState State;
	State.OnLoaded(0, false);
	EXPECT_FALSE(State.CanWrite());
	EXPECT_TRUE(State.IsLatched());
	EXPECT_EQ(State.PlanAppend(5, kCap), 0);
	EXPECT_EQ(State.PlanDrop(5), 0);
	EXPECT_FALSE(State.NeedsRewrite());
}

TEST(OfflineQueueState, DropIsClampedToTheQueueSize)
{
	FOfflineQueueState State;
	State.OnLoaded(3, true);
	EXPECT_EQ(State.PlanDrop(10), 3);
	EXPECT_EQ(State.PlanDrop(-1), 0);
	EXPECT_EQ(State.PlanAppend(-4, kCap), 0);
}

TEST(OfflineQueueState, AWholeOnlyAppendThatDoesNotFitIsRefusedEntirely)
{
	FOfflineQueueState State;
	State.OnLoaded(kCap - 1, true);
	EXPECT_EQ(State.PlanAppend(2, kCap, true), 0);
	EXPECT_EQ(State.PlanAppend(1, kCap, true), 1);
	EXPECT_EQ(State.PlanAppend(2, kCap), 1);
}
