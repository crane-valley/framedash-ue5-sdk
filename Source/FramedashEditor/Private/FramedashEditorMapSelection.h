// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

#include <cstdint>

namespace FramedashEditor
{
	struct FMapSelection
	{
		int32_t Index = -1;
		bool bClearOverlay = false;
	};

	// The overlay outlives the panel tab, so a reopened panel must name the map whose data is still drawn.
	template <typename FIsDisplayedMap>
	FMapSelection ResolveMapSelection(
		int32_t MapCount,
		bool bOverlayHasMap,
		FIsDisplayedMap&& IsDisplayedMap)
	{
		FMapSelection Selection;
		if (bOverlayHasMap)
		{
			for (int32_t Index = 0; Index < MapCount; ++Index)
			{
				if (IsDisplayedMap(Index))
				{
					Selection.Index = Index;
					return Selection;
				}
			}
			Selection.bClearOverlay = true;
		}
		Selection.Index = MapCount > 0 ? 0 : -1;
		return Selection;
	}
}
