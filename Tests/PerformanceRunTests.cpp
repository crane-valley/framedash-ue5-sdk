// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashPerformanceRun.h"

#include <gtest/gtest.h>
#include <cmath>
#include <limits>
#include <numeric>
#include <type_traits>

using Framedash::FPerformanceRunAccumulator;

static_assert(std::is_trivially_copyable_v<FPerformanceRunAccumulator>);
static_assert(sizeof(FPerformanceRunAccumulator) <= 1104);
static_assert(noexcept(FPerformanceRunAccumulator{}.Record(0.0)));

TEST(PerformanceRun, RejectsInvalidBoundsAndClearsPreviousState)
{
	FPerformanceRunAccumulator Run;
	Run.Record(32.0);
	EXPECT_EQ(Run.Stats().Samples, 0u);
	EXPECT_FALSE(Run.IsComplete());
	ASSERT_TRUE(Run.Reset(0, 1000));
	Run.Record(50.0);
	EXPECT_FALSE(Run.Reset(-1, 1000));
	EXPECT_FALSE(Run.Reset(60001, 1000));
	EXPECT_FALSE(Run.Reset(0, 999));
	EXPECT_FALSE(Run.Reset(0, 1000001));
	Run.Record(42.0);
	EXPECT_EQ(Run.Stats().Samples, 0u);
	EXPECT_FALSE(Run.IsComplete());
}

TEST(PerformanceRun, DefaultsExcludeWarmupAndFreezeAfterTarget)
{
	FPerformanceRunAccumulator Run;
	ASSERT_TRUE(Run.Reset());
	for (int I = 0; I < 120; ++I) Run.Record(std::numeric_limits<double>::quiet_NaN());
	for (int I = 0; I < 3599; ++I) Run.Record(16.5);
	EXPECT_FALSE(Run.WindowEnded());
	EXPECT_FALSE(Run.IsComplete());
	Run.Record(16.5);
	EXPECT_TRUE(Run.WindowEnded());
	EXPECT_TRUE(Run.IsComplete());
	Run.Record(1000.0);
	Run.Record(-1.0);
	const auto& Data = Run.Stats();
	EXPECT_EQ(Data.WarmupSamples, 120u);
	EXPECT_EQ(Data.Samples, 3600u);
	EXPECT_EQ(Data.DroppedSamples, 0u);
	EXPECT_DOUBLE_EQ(Data.DurationMs, 59400.0);
	EXPECT_EQ(Data.Histogram[80], 3600u);
	EXPECT_EQ(Data.Hitches[0], 0u);
}

TEST(PerformanceRun, InvalidSamplesConsumeSlotsWithoutContributing)
{
	FPerformanceRunAccumulator Run;
	ASSERT_TRUE(Run.Reset(0, 1000));
	const double Infinity = std::numeric_limits<double>::infinity();
	for (const auto& Value : {0.0, -0.0, -1.0, 32768.0, 50000.0, Infinity, -Infinity,
		std::numeric_limits<double>::quiet_NaN()})
	{
		Run.Record(Value);
	}
	for (int I = 0; I < 993; ++I) Run.Record(1.0);
	EXPECT_TRUE(Run.WindowEnded());
	EXPECT_FALSE(Run.IsComplete());
	const auto& Data = Run.Stats();
	EXPECT_EQ(Data.DroppedSamples, 8u);
	EXPECT_EQ(Data.Samples, 992u);
	EXPECT_DOUBLE_EQ(Data.DurationMs, 992.0);
	EXPECT_EQ(Data.Histogram[16], 992u);
	EXPECT_EQ(std::accumulate(Data.Histogram.begin(), Data.Histogram.end(), 0u), 992u);
	EXPECT_EQ(std::accumulate(Data.Hitches.begin(), Data.Hitches.end(), 0u), 0u);
}

TEST(PerformanceRun, EveryHistogramEdgeIsLowerInclusiveAndUpperExclusive)
{
	FPerformanceRunAccumulator Run;
	for (int Bin = 0; Bin < 256; ++Bin)
	{
		SCOPED_TRACE(Bin);
		const int Group = Bin / 16;
		const double Base = Group == 0 ? 0.0 : std::ldexp(1.0, Group - 1);
		const double Width = Group == 0 ? 1.0 / 16 : Base / 16;
		const double Lower = Base + (Bin % 16) * Width;
		const double Upper = Lower + Width;
		ASSERT_TRUE(Run.Reset(0, 1000));
		Run.Record(Lower);
		Run.Record(std::nextafter(Lower, Upper));
		Run.Record(std::nextafter(Upper, Lower));
		Run.Record(Upper);
		EXPECT_EQ(Run.Stats().Histogram[Bin], Bin == 0 ? 2u : 3u);
		if (Bin < 255) EXPECT_EQ(Run.Stats().Histogram[Bin + 1], 1u);
		EXPECT_EQ(Run.Stats().DroppedSamples, Bin == 0 || Bin == 255 ? 1u : 0u);
	}
}

TEST(PerformanceRun, ThresholdsAreStrictAndCumulative)
{
	const double Limits[] = {1000.0 / 60, 1000.0 / 30, 50.0, 100.0};
	FPerformanceRunAccumulator Run;
	for (int I = 0; I < 4; ++I)
	{
		ASSERT_TRUE(Run.Reset(0, 1000));
		Run.Record(std::nextafter(Limits[I], 0.0));
		Run.Record(Limits[I]);
		EXPECT_EQ(Run.Stats().Hitches[I], 0u);
		Run.Record(std::nextafter(Limits[I], 101.0));
		for (int J = 0; J < 4; ++J)
		{
			EXPECT_EQ(Run.Stats().Hitches[J], J < I ? 3u : J == I ? 1u : 0u);
		}
	}
}

TEST(PerformanceRun, UnityTailExampleAndReuse)
{
	FPerformanceRunAccumulator Run;
	ASSERT_TRUE(Run.Reset(2, 1000));
	Run.Record(1.0);
	Run.Record(1.0);
	for (int I = 0; I < 990; ++I) Run.Record(16.0);
	for (int I = 0; I < 10; ++I) Run.Record(100.0);
	ASSERT_TRUE(Run.IsComplete());
	EXPECT_EQ(Run.Stats().Histogram[80], 990u);
	EXPECT_EQ(Run.Stats().Histogram[121], 10u);
	EXPECT_EQ(Run.Stats().Hitches, (std::array<uint32_t, 4>{10, 10, 10, 0}));
	EXPECT_DOUBLE_EQ(Run.Stats().DurationMs, 16840.0);
	ASSERT_TRUE(Run.Reset(0, 1000));
	EXPECT_FALSE(Run.WindowEnded());
	EXPECT_FALSE(Run.IsComplete());
	EXPECT_EQ(Run.Stats().WarmupSamples, 0u);
	EXPECT_EQ(Run.Stats().Histogram[121], 0u);
	EXPECT_EQ(Run.Stats().Hitches[0], 0u);
	EXPECT_DOUBLE_EQ(Run.Stats().DurationMs, 0);
}

TEST(PerformanceRun, MaximumWindowRetainsLargeCountsAndDoublePrecision)
{
	FPerformanceRunAccumulator Run;
	ASSERT_TRUE(Run.Reset(60000, 1000000));
	for (int I = 0; I < 60000; ++I) Run.Record(100.0);
	for (int I = 0; I < 1000000; ++I) Run.Record(32767.875);
	EXPECT_TRUE(Run.IsComplete());
	EXPECT_EQ(Run.Stats().WarmupSamples, 60000u);
	EXPECT_EQ(Run.Stats().Histogram[255], 1000000u);
	EXPECT_EQ(Run.Stats().Hitches[3], 1000000u);
	EXPECT_DOUBLE_EQ(Run.Stats().DurationMs, 32767875000.0);
}

TEST(PerformanceRun, FirstTickSeedsClockAndFreezesAtTarget)
{
	Framedash::FPerformanceRunWindow Run;
	ASSERT_TRUE(Run.Start(1, 1000));
	Run.Tick(123, 3.0, true);
	EXPECT_EQ(Run.Stats().WarmupSamples, 0u);
	for (uint64_t I = 1; I <= 1001; ++I) Run.Tick(123 + I, 3.0 + I / 64.0, true);
	EXPECT_TRUE(Run.Ended());
	EXPECT_TRUE(Run.CanComplete());
	EXPECT_DOUBLE_EQ(Run.Stats().DurationMs, 15625.0);
	Run.Tick(10000, 0.0, false);
	EXPECT_TRUE(Run.CanComplete());
	Run.Interrupt();
	EXPECT_FALSE(Run.CanComplete());
}

TEST(PerformanceRun, InterruptionsNeverResumeOrBridgeMissingFrames)
{
	for (const auto& Next : {7u, 8u, 9u, 10u})
	{
		Framedash::FPerformanceRunWindow Run;
		ASSERT_TRUE(Run.Start(0, 1000));
		Run.Tick(8, 2.0, true);
		Run.Tick(Next, 2.1, Next != 9);
		EXPECT_TRUE(Run.Ended());
		for (uint64_t I = 0; I < 1001; ++I) Run.Tick(Next + I + 1, 3.0 + I / 64.0, true);
		EXPECT_FALSE(Run.CanComplete());
		EXPECT_EQ(Run.Stats().Samples, 0u);
	}
}

TEST(PerformanceRun, DroppedIntervalCannotBeReplacedByALaterFrame)
{
	Framedash::FPerformanceRunWindow Run;
	ASSERT_TRUE(Run.Start(0, 1000));
	Run.Tick(1, 100.0, true);
	for (uint64_t I = 0; I < 1001; ++I) Run.Tick(I + 2, 100.0 + I / 64.0, true);
	EXPECT_TRUE(Run.Ended());
	EXPECT_FALSE(Run.CanComplete());
	EXPECT_EQ(Run.Stats().Samples, 999u);
	EXPECT_EQ(Run.Stats().DroppedSamples, 1u);
}
