// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashEditorMapSelection.h"

#include <string>
#include <vector>

#include <gtest/gtest.h>

using FramedashEditor::FMapSelection;
using FramedashEditor::ResolveMapSelection;

namespace
{
FMapSelection Resolve(const std::vector<std::string>& MapIds, const std::string& DisplayedMapId)
{
	return ResolveMapSelection(
		static_cast<int32_t>(MapIds.size()),
		!DisplayedMapId.empty(),
		[&](int32_t Index) { return MapIds[static_cast<size_t>(Index)] == DisplayedMapId; });
}
}

TEST(EditorMapSelection, SelectsTheMapTheOverlayIsShowing)
{
	const FMapSelection Selection = Resolve({"cavern", "arena", "docks"}, "arena");

	EXPECT_EQ(Selection.Index, 1);
	EXPECT_FALSE(Selection.bClearOverlay);
}

TEST(EditorMapSelection, SelectsTheFirstMapWhenNothingIsShown)
{
	const FMapSelection Selection = Resolve({"cavern", "arena"}, "");

	EXPECT_EQ(Selection.Index, 0);
	EXPECT_FALSE(Selection.bClearOverlay);
}

TEST(EditorMapSelection, ClearsTheOverlayWhenItsMapIsNoLongerListed)
{
	const FMapSelection Selection = Resolve({"cavern", "arena"}, "deleted-map");

	EXPECT_EQ(Selection.Index, 0);
	EXPECT_TRUE(Selection.bClearOverlay);
}

TEST(EditorMapSelection, SelectsNothingFromAnEmptyList)
{
	const FMapSelection NothingShown = Resolve({}, "");
	EXPECT_EQ(NothingShown.Index, -1);
	EXPECT_FALSE(NothingShown.bClearOverlay);

	const FMapSelection MapShown = Resolve({}, "arena");
	EXPECT_EQ(MapShown.Index, -1);
	EXPECT_TRUE(MapShown.bClearOverlay);
}
