// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <limits>

namespace Framedash
{
	struct FPerformanceRunStats
	{
		std::array<uint32_t, 256> Histogram{};
		std::array<uint32_t, 4> Hitches{};
		uint32_t WarmupSamples = 0;
		uint32_t Samples = 0;
		uint32_t DroppedSamples = 0;
		double DurationMs = 0;
	};

	class FPerformanceRunAccumulator
	{
	public:
		const FPerformanceRunStats& Stats() const noexcept { return Data; }

		bool Reset(int32_t WarmupFrames = 120, int32_t TargetFrames = 3600) noexcept
		{
			Data = {};
			Warmup = 0;
			Target = 0;
			if (WarmupFrames < 0 || WarmupFrames > 60000 || TargetFrames < 1000 || TargetFrames > 1000000)
			{
				return false;
			}
			Warmup = static_cast<uint32_t>(WarmupFrames);
			Target = static_cast<uint32_t>(TargetFrames);
			return true;
		}

		bool WindowEnded() const noexcept
		{
			return Target != 0 && Data.Samples + Data.DroppedSamples >= Target;
		}

		bool IsComplete() const noexcept
		{
			return Target != 0 && Data.Samples == Target && Data.DroppedSamples == 0;
		}

		void Record(double Milliseconds) noexcept
		{
			if (Data.WarmupSamples < Warmup)
			{
				++Data.WarmupSamples;
				return;
			}
			if (Data.Samples + Data.DroppedSamples >= Target) return;

			// UE Test uses fast math. Integer ordering rejects NaNs, infinities and negative
			// encodings before a float-to-index conversion, even under finite-math assumptions.
			const uint64_t Bits = Encoding(Milliseconds);
			if (Bits == 0 || Bits >= Encoding(32768.0))
			{
				++Data.DroppedSamples;
				return;
			}

			// Above 1 ms each power-of-two range has 16 equal bins, so the top four
			// fraction bits give the offset without a logarithm or a search.
			const uint32_t Bin = Bits < Encoding(1.0)
				? static_cast<uint32_t>(Milliseconds * 16.0)
				: 16u + static_cast<uint32_t>((Bits - Encoding(1.0)) >> 48);
			++Data.Histogram[Bin];
			++Data.Samples;
			Data.DurationMs += Milliseconds;
			Data.Hitches[0] += Bits > Encoding(1000.0 / 60.0);
			Data.Hitches[1] += Bits > Encoding(1000.0 / 30.0);
			Data.Hitches[2] += Bits > Encoding(50.0);
			Data.Hitches[3] += Bits > Encoding(100.0);
		}

	private:
		static uint64_t Encoding(double Value) noexcept
		{
			static_assert(sizeof(double) == sizeof(uint64_t) && std::numeric_limits<double>::is_iec559);
			uint64_t Bits;
			std::memcpy(&Bits, &Value, sizeof(Bits));
			return Bits;
		}

		FPerformanceRunStats Data;
		uint32_t Warmup = 0;
		uint32_t Target = 0;
	};

	class FPerformanceRunWindow
	{
	public:
		bool Start(int32_t Warmup, int32_t Target) noexcept
		{
			bSeeded = false;
			bInterrupted = !Accumulator.Reset(Warmup, Target);
			return !bInterrupted;
		}

		void Tick(uint64_t Frame, double Seconds, bool bStable) noexcept
		{
			if (Ended()) return;
			if (!bStable || (bSeeded && Frame != PreviousFrame + 1))
			{
				Interrupt();
				return;
			}
			if (bSeeded) Accumulator.Record((Seconds - PreviousSeconds) * 1000.0);
			bSeeded = true;
			PreviousFrame = Frame;
			PreviousSeconds = Seconds;
		}

		void Interrupt() noexcept { bInterrupted = true; }
		bool Ended() const noexcept { return bInterrupted || Accumulator.WindowEnded(); }
		bool CanComplete() const noexcept { return !bInterrupted && Accumulator.IsComplete(); }
		const FPerformanceRunStats& Stats() const noexcept { return Accumulator.Stats(); }

	private:
		FPerformanceRunAccumulator Accumulator;
		uint64_t PreviousFrame = 0;
		double PreviousSeconds = 0;
		bool bSeeded = false;
		bool bInterrupted = true;
	};
}
