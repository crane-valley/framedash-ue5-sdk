// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

#include <cmath>
#include <cstdint>

namespace FramedashEditor
{
	constexpr int32_t MaxHeatmapCells = 10000;
	// Match the position limit applied during ingest.
	constexpr double MaxHeatmapWorldCoordinate = 1e9;

	inline bool IsHeatmapWorldCoordinate(double Value)
	{
		return std::isfinite(Value) && std::fabs(Value) <= MaxHeatmapWorldCoordinate;
	}

	inline bool IsRenderableHeatmapCell(double X, double Y, const double* Z, double Weight)
	{
		return IsHeatmapWorldCoordinate(X)
			&& IsHeatmapWorldCoordinate(Y)
			&& (Z == nullptr || IsHeatmapWorldCoordinate(*Z))
			&& std::isfinite(Weight);
	}

	inline bool IsRenderableHeatmapBox(double MinX, double MinY, double MaxX, double MaxY, double CenterZ)
	{
		return IsHeatmapWorldCoordinate(MinX)
			&& IsHeatmapWorldCoordinate(MinY)
			&& IsHeatmapWorldCoordinate(MaxX)
			&& IsHeatmapWorldCoordinate(MaxY)
			&& IsHeatmapWorldCoordinate(CenterZ)
			&& MinX <= MaxX && MinY <= MaxY;
	}
}
