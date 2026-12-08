// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashOfflineQueueLimits.h"

#include <cstdint>
#include <string>

#include <gtest/gtest.h>

using Framedash::FOfflineQueueFieldCaps;
using Framedash::IsOfflineQueueFileSizeAllowed;
using Framedash::MaxOfflineQueueEventJsonUnits;
using Framedash::MaxOfflineQueueFileBytes;
using Framedash::RestorableOfflineQueueEventCount;

namespace
{
constexpr FOfflineQueueFieldCaps kCaps{
	/* ScalarStringUnits */ 128 + 64 + 128 + 128 + 128 + 64 + 64,
	/* MaxAttributePairs */ 50,
	/* AttributeKeyUnits */ 64,
	/* AttributeValueUnits */ 512,
	/* MaxMetricPairs */ 50,
	/* MetricKeyUnits */ 64,
};

// Every character written as a six-unit \uXXXX escape: the longest JSON form of one unit.
std::string Escaped(int Units)
{
	std::string Result;
	for (int Index = 0; Index < Units; ++Index)
	{
		Result += "\u0001";
	}
	return Result;
}

// Mirrors the field names and shape EventToJsonObject writes, with every value at its widest.
std::string WidestEventJson()
{
	const std::string Number = "-1.7976931348623157e+308";
	std::string Json = "{\"eventName\":\"" + Escaped(128) + "\"";
	Json += ",\"timestampUs\":\"-9223372036854775808\"";
	Json += ",\"sessionId\":\"" + Escaped(64) + "\"";
	Json += ",\"playerId\":\"" + Escaped(128) + "\"";
	Json += ",\"position\":{\"x\":" + Number + ",\"y\":" + Number + ",\"z\":" + Number + "}";
	Json += ",\"mapId\":\"" + Escaped(128) + "\"";
	Json += ",\"fps\":" + Number + ",\"frameTimeMs\":" + Number;
	Json += ",\"memoryUsedBytes\":\"-9223372036854775808\"";
	Json += ",\"gpuTimeMs\":" + Number;
	Json += ",\"attributes\":{";
	for (int Index = 0; Index < 50; ++Index)
	{
		Json += (Index == 0 ? "\"" : ",\"") + Escaped(64) + "\":\"" + Escaped(512) + "\"";
	}
	Json += "},\"metrics\":{";
	for (int Index = 0; Index < 50; ++Index)
	{
		Json += (Index == 0 ? "\"" : ",\"") + Escaped(64) + "\":" + Number;
	}
	Json += "},\"source\":2";
	Json += ",\"buildId\":\"" + Escaped(128) + "\"";
	Json += ",\"platform\":\"" + Escaped(64) + "\"";
	Json += ",\"engineVersion\":\"" + Escaped(64) + "\"";
	Json += ",\"cameraYaw\":" + Number + ",\"cameraPitch\":" + Number;
	Json += ",\"gameThreadMs\":" + Number + ",\"renderThreadMs\":" + Number + "}";
	return Json;
}
}

TEST(OfflineQueueLimits, EventBoundCoversTheWidestEventTheQueueWrites)
{
	EXPECT_LE(static_cast<int64_t>(WidestEventJson().size()), MaxOfflineQueueEventJsonUnits(kCaps));
}

TEST(OfflineQueueLimits, FileBoundCoversAFullQueueWrittenAsUtf16)
{
	const int64_t Envelope = static_cast<int64_t>(std::string("{\"version\":1,\"events\":[]}").size());
	const int64_t EventUnits = static_cast<int64_t>(WidestEventJson().size()) + 1;
	const int64_t WidestFileBytes = 2 + 2 * (Envelope + 1000 * EventUnits);

	EXPECT_LE(WidestFileBytes, MaxOfflineQueueFileBytes(1000, kCaps));
}

TEST(OfflineQueueLimits, FileBoundScalesWithTheEventCap)
{
	EXPECT_LT(MaxOfflineQueueFileBytes(10, kCaps), MaxOfflineQueueFileBytes(1000, kCaps));
	EXPECT_LT(MaxOfflineQueueFileBytes(1000, kCaps), int64_t{1} << 30);
}

TEST(OfflineQueueLimits, FileSize_AllowedUpToTheBound)
{
	const int64_t Bound = MaxOfflineQueueFileBytes(1000, kCaps);
	EXPECT_TRUE(IsOfflineQueueFileSizeAllowed(0, Bound));
	EXPECT_TRUE(IsOfflineQueueFileSizeAllowed(Bound, Bound));
	EXPECT_FALSE(IsOfflineQueueFileSizeAllowed(Bound + 1, Bound));
}

TEST(OfflineQueueLimits, FileSize_UnknownSizeIsLeftToTheRead)
{
	EXPECT_TRUE(IsOfflineQueueFileSizeAllowed(-1, MaxOfflineQueueFileBytes(1000, kCaps)));
}

TEST(OfflineQueueLimits, RestorableEventCount_CapsAtTheQueueMaximum)
{
	EXPECT_EQ(RestorableOfflineQueueEventCount(0, 1000), 0);
	EXPECT_EQ(RestorableOfflineQueueEventCount(1000, 1000), 1000);
	EXPECT_EQ(RestorableOfflineQueueEventCount(1001, 1000), 1000);
	EXPECT_EQ(RestorableOfflineQueueEventCount(2000000, 1000), 1000);
	EXPECT_EQ(RestorableOfflineQueueEventCount(-5, 1000), 0);
}
