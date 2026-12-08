// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashPartitionClaims.h"

#include <gtest/gtest.h>

using Framedash::FPartitionClaims;

TEST(PartitionClaims, SecondClaimOfTheSamePartitionIsRefused)
{
	FPartitionClaims Claims;
	EXPECT_TRUE(Claims.TryClaim("queue-a"));
	EXPECT_FALSE(Claims.TryClaim("queue-a"));
	EXPECT_TRUE(Claims.TryClaim("queue-b"));
}

TEST(PartitionClaims, ReleasedPartitionCanBeClaimedAgain)
{
	FPartitionClaims Claims;
	ASSERT_TRUE(Claims.TryClaim("queue-a"));
	Claims.Release("queue-a");
	EXPECT_TRUE(Claims.TryClaim("queue-a"));
}

TEST(PartitionClaims, ReleasingAnUnclaimedPartitionIsHarmless)
{
	FPartitionClaims Claims;
	Claims.Release("queue-a");
	EXPECT_TRUE(Claims.TryClaim("queue-a"));
}
