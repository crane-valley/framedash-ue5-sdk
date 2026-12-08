// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

namespace Framedash
{
	// Sampling the frame that crosses the interval picks frames with probability proportional
	// to their length and reports any >= interval gap as a frame. A crossing frame therefore
	// only arms the sample; the first later frame that does not itself cross is measured.
	// The Unity and Godot SDKs must apply the same rule.
	inline bool AdvanceHeartbeatSampler(float& Accumulated, bool& bArmed, float FrameDelta, float Interval)
	{
		Accumulated += FrameDelta;
		if (Accumulated >= Interval)
		{
			Accumulated = 0.0f;
			bArmed = true;
			return false;
		}
		if (bArmed)
		{
			bArmed = false;
			return true;
		}
		return false;
	}
}
