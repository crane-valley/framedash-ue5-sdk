// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashEditorHeatmapLimits.h"

#include <limits>

#include <gtest/gtest.h>

using FramedashEditor::IsHeatmapWorldCoordinate;
using FramedashEditor::IsRenderableHeatmapBox;
using FramedashEditor::IsRenderableHeatmapCell;
using FramedashEditor::MaxHeatmapCells;
using FramedashEditor::MaxHeatmapWorldCoordinate;

namespace
{
const double kNaN = std::numeric_limits<double>::quiet_NaN();
const double kInf = std::numeric_limits<double>::infinity();
}

TEST(EditorHeatmapLimits, CellCapMatchesTheOtherEditors)
{
	EXPECT_EQ(MaxHeatmapCells, 10000);
}

TEST(EditorHeatmapLimits, WorldCoordinate_AcceptsTheBoundAndRejectsBeyondIt)
{
	EXPECT_TRUE(IsHeatmapWorldCoordinate(0.0));
	EXPECT_TRUE(IsHeatmapWorldCoordinate(MaxHeatmapWorldCoordinate));
	EXPECT_TRUE(IsHeatmapWorldCoordinate(-MaxHeatmapWorldCoordinate));
	EXPECT_FALSE(IsHeatmapWorldCoordinate(1000000001.0));
	EXPECT_FALSE(IsHeatmapWorldCoordinate(-1e300));
	EXPECT_FALSE(IsHeatmapWorldCoordinate(kNaN));
	EXPECT_FALSE(IsHeatmapWorldCoordinate(kInf));
	EXPECT_FALSE(IsHeatmapWorldCoordinate(-kInf));
}

TEST(EditorHeatmapLimits, RenderableCell_RequiresEveryValueInBounds)
{
	const double Z = 3.0;
	const double HugeZ = 1e300;
	EXPECT_TRUE(IsRenderableHeatmapCell(1.0, 2.0, nullptr, 4.0));
	EXPECT_TRUE(IsRenderableHeatmapCell(1.0, 2.0, &Z, 0.0));
	EXPECT_FALSE(IsRenderableHeatmapCell(1e300, 2.0, nullptr, 4.0));
	EXPECT_FALSE(IsRenderableHeatmapCell(1.0, -1e300, nullptr, 4.0));
	EXPECT_FALSE(IsRenderableHeatmapCell(1.0, 2.0, &HugeZ, 4.0));
	EXPECT_FALSE(IsRenderableHeatmapCell(kNaN, 2.0, nullptr, 4.0));
	EXPECT_FALSE(IsRenderableHeatmapCell(1.0, 2.0, nullptr, kNaN));
	EXPECT_FALSE(IsRenderableHeatmapCell(1.0, 2.0, nullptr, kInf));
}

TEST(EditorHeatmapLimits, RenderableBox_RejectsABoxPushedOutOfBoundsByTheMap)
{
	EXPECT_TRUE(IsRenderableHeatmapBox(0.0, 0.0, 25.0, 25.0, 0.0));
	EXPECT_FALSE(IsRenderableHeatmapBox(0.0, 0.0, -1e300, 25.0, 0.0));
	EXPECT_FALSE(IsRenderableHeatmapBox(0.0, 0.0, 25.0, 25.0, 1e300));
	EXPECT_FALSE(IsRenderableHeatmapBox(kNaN, 0.0, 25.0, 25.0, 0.0));
}

TEST(EditorHeatmapLimits, RenderableBox_RejectsInvertedMapBounds)
{
	EXPECT_FALSE(IsRenderableHeatmapBox(50.0, 0.0, 25.0, 25.0, 0.0));
	EXPECT_FALSE(IsRenderableHeatmapBox(0.0, 50.0, 25.0, 25.0, 0.0));
}
