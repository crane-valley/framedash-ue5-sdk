// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashTempRecovery.h"

#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

namespace
{
using Framedash::ETempAction;
using Framedash::ETempRead;

bool Plan(const std::vector<ETempRead>& Reads, std::vector<ETempAction>& Actions, int32_t* ReadCount = nullptr)
{
	int32_t Calls = 0;
	const bool bOk = Framedash::PlanTempRecovery(static_cast<int32_t>(Reads.size()), [&](int32_t Index)
	{
		++Calls;
		return Reads[static_cast<size_t>(Index)];
	}, Actions);
	if (ReadCount)
	{
		*ReadCount = Calls;
	}
	return bOk;
}
}

TEST(TempRecovery, AdoptsTheNewestParsedTempAndDeletesTheOlderOnesUnread)
{
	std::vector<ETempAction> Actions;
	int32_t Reads = 0;
	EXPECT_TRUE(Plan({ETempRead::Parsed, ETempRead::ReadFailed, ETempRead::Parsed}, Actions, &Reads));
	EXPECT_EQ(1, Reads);
	EXPECT_EQ((std::vector<ETempAction>{ETempAction::Adopt, ETempAction::Delete, ETempAction::Delete}), Actions);
}

TEST(TempRecovery, DeletesUnparseableTempsNewerThanTheAdoptedOne)
{
	std::vector<ETempAction> Actions;
	EXPECT_TRUE(Plan({ETempRead::Unparseable, ETempRead::Missing, ETempRead::Parsed}, Actions));
	EXPECT_EQ((std::vector<ETempAction>{ETempAction::Delete, ETempAction::Keep, ETempAction::Adopt}), Actions);
}

TEST(TempRecovery, AReadFailureKeepsEveryTempAndReportsFailure)
{
	std::vector<ETempAction> Actions;
	EXPECT_FALSE(Plan({ETempRead::Unparseable, ETempRead::ReadFailed, ETempRead::Parsed}, Actions));
	EXPECT_EQ((std::vector<ETempAction>{ETempAction::Keep, ETempAction::Keep, ETempAction::Keep}), Actions);
}

TEST(TempRecovery, OnlyUnparseableTempsAreAllDeleted)
{
	std::vector<ETempAction> Actions;
	EXPECT_TRUE(Plan({ETempRead::Unparseable, ETempRead::Unparseable}, Actions));
	EXPECT_EQ((std::vector<ETempAction>{ETempAction::Delete, ETempAction::Delete}), Actions);
}

TEST(TempRecovery, ReadsTheSequenceFromAPerSaveTempName)
{
	EXPECT_EQ(7, Framedash::TempSequence("offline-queue-1a2b3c4d.json.4242-7.tmp"));
	EXPECT_EQ(12345678901LL, Framedash::TempSequence("offline-queue-1a2b3c4d.json.1-12345678901.tmp"));
	EXPECT_EQ(-1, Framedash::TempSequence("offline-queue-1a2b3c4d.json.4242.tmp"));
	EXPECT_EQ(-1, Framedash::TempSequence("offline-queue-1a2b3c4d.json.4242-.tmp"));
	EXPECT_EQ(-1, Framedash::TempSequence("offline-queue-1a2b3c4d.json.4242-7x.tmp"));
	EXPECT_EQ(-1, Framedash::TempSequence("offline-queue-1a2b3c4d.json"));
	EXPECT_EQ(-1, Framedash::TempSequence(".tmp"));
}

TEST(TempRecovery, TheSequenceBreaksATimestampTie)
{
	EXPECT_TRUE(Framedash::IsNewerTemp(200, 1, 100, 9));
	EXPECT_FALSE(Framedash::IsNewerTemp(100, 9, 200, 1));
	EXPECT_TRUE(Framedash::IsNewerTemp(100, 9, 100, 8));
	EXPECT_FALSE(Framedash::IsNewerTemp(100, 8, 100, 9));
	EXPECT_FALSE(Framedash::IsNewerTemp(100, 5, 100, 5));
}
