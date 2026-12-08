// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

#include <cstdint>

namespace Framedash
{
	struct FOfflineQueueFieldCaps
	{
		int64_t ScalarStringUnits;
		int64_t MaxAttributePairs;
		int64_t AttributeKeyUnits;
		int64_t AttributeValueUnits;
		int64_t MaxMetricPairs;
		int64_t MetricKeyUnits;
	};

	// A \uXXXX escape is the longest JSON form of one UTF-16 unit.
	constexpr int64_t OfflineQueueJsonUnitsPerStringUnit = 6;
	constexpr int64_t OfflineQueueNumberUnits = 32;
	constexpr int64_t OfflineQueueEventOverheadUnits = 1024;
	constexpr int64_t OfflineQueueEnvelopeUnits = 64;
	// FFileHelper::SaveStringToFile writes the whole file as UTF-16 with a BOM once one character is not ANSI.
	constexpr int64_t OfflineQueueBytesPerJsonUnit = 2;
	constexpr int64_t OfflineQueueBomBytes = 2;

	constexpr int64_t MaxOfflineQueueEventJsonUnits(const FOfflineQueueFieldCaps& Caps)
	{
		return OfflineQueueEventOverheadUnits
			+ Caps.ScalarStringUnits * OfflineQueueJsonUnitsPerStringUnit
			+ Caps.MaxAttributePairs
				* ((Caps.AttributeKeyUnits + Caps.AttributeValueUnits) * OfflineQueueJsonUnitsPerStringUnit + 6)
			+ Caps.MaxMetricPairs
				* (Caps.MetricKeyUnits * OfflineQueueJsonUnitsPerStringUnit + 4 + OfflineQueueNumberUnits);
	}

	constexpr int64_t MaxOfflineQueueFileBytes(int64_t MaxEvents, const FOfflineQueueFieldCaps& Caps)
	{
		return OfflineQueueBomBytes
			+ OfflineQueueBytesPerJsonUnit
				* (OfflineQueueEnvelopeUnits + MaxEvents * (MaxOfflineQueueEventJsonUnits(Caps) + 1));
	}

	// A negative size means the size could not be read; the read that follows reports that.
	constexpr bool IsOfflineQueueFileSizeAllowed(int64_t FileBytes, int64_t MaxFileBytes)
	{
		return FileBytes <= MaxFileBytes;
	}

	constexpr int32_t RestorableOfflineQueueEventCount(int32_t FileEventCount, int32_t MaxEvents)
	{
		return FileEventCount < 0 ? 0 : (FileEventCount > MaxEvents ? MaxEvents : FileEventCount);
	}
}
