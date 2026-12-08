// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashHeartbeatSampler.h"

#include <gtest/gtest.h>

using Framedash::AdvanceHeartbeatSampler;

namespace
{
constexpr float kInterval = 10.0f;

struct FSampler
{
	float Accumulated = 0.0f;
	bool bArmed = false;

	bool Frame(float Delta)
	{
		return AdvanceHeartbeatSampler(Accumulated, bArmed, Delta, kInterval);
	}
};
}

TEST(HeartbeatSampler, CrossingFrameArmsAndNextFrameIsSampled)
{
	FSampler Sampler;
	EXPECT_FALSE(Sampler.Frame(9.9f));
	EXPECT_FALSE(Sampler.Frame(0.5f));
	EXPECT_TRUE(Sampler.bArmed);
	EXPECT_FLOAT_EQ(Sampler.Accumulated, 0.0f);
	EXPECT_TRUE(Sampler.Frame(0.016f));
	EXPECT_FALSE(Sampler.bArmed);
	EXPECT_FALSE(Sampler.Frame(0.016f));
}

TEST(HeartbeatSampler, SampledFrameCountsTowardNextInterval)
{
	FSampler Sampler;
	Sampler.Frame(10.0f);
	ASSERT_TRUE(Sampler.Frame(0.25f));
	EXPECT_FLOAT_EQ(Sampler.Accumulated, 0.25f);
}

TEST(HeartbeatSampler, AccumulatorResetsAtCrossingWithoutCarryOver)
{
	FSampler Sampler;
	Sampler.Frame(9.0f);
	Sampler.Frame(4.0f);
	EXPECT_FLOAT_EQ(Sampler.Accumulated, 0.0f);
}

TEST(HeartbeatSampler, LongGapFrameIsNeverSampled)
{
	FSampler Sampler;
	EXPECT_FALSE(Sampler.Frame(60.0f));
	EXPECT_TRUE(Sampler.bArmed);
	EXPECT_TRUE(Sampler.Frame(0.016f));
}

TEST(HeartbeatSampler, LongGapWhileArmedStaysArmedForNextFrame)
{
	FSampler Sampler;
	Sampler.Frame(10.0f);
	ASSERT_TRUE(Sampler.bArmed);
	EXPECT_FALSE(Sampler.Frame(30.0f));
	EXPECT_TRUE(Sampler.bArmed);
	EXPECT_TRUE(Sampler.Frame(0.02f));
}

TEST(HeartbeatSampler, SelectionDoesNotDependOnCrossingFrameLength)
{
	FSampler ShortCrossing;
	ShortCrossing.Frame(9.99f);
	ShortCrossing.Frame(0.01f);
	FSampler LongCrossing;
	LongCrossing.Frame(9.0f);
	LongCrossing.Frame(0.9f);
	LongCrossing.Frame(0.5f);

	EXPECT_TRUE(ShortCrossing.Frame(0.033f));
	EXPECT_TRUE(LongCrossing.Frame(0.033f));
}

TEST(HeartbeatSampler, SteadyFramesSampleOncePerInterval)
{
	FSampler Sampler;
	int Samples = 0;
	for (int Frame = 0; Frame < 2900; ++Frame)
	{
		if (Sampler.Frame(0.02f))
		{
			++Samples;
		}
	}
	EXPECT_EQ(Samples, 5);
}
