// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace Framedash
{
	enum class ETempRead : uint8_t
	{
		Parsed,
		Unparseable,
		Missing,
		ReadFailed,
	};

	enum class ETempAction : uint8_t
	{
		Keep,
		Delete,
		Adopt,
	};

	// Temp names end in ".<pid>-<sequence>.tmp"; -1 when the name carries no sequence.
	inline int64_t TempSequence(const std::string& FileName)
	{
		const std::string Suffix = ".tmp";
		if (FileName.size() <= Suffix.size() || FileName.compare(FileName.size() - Suffix.size(), Suffix.size(), Suffix) != 0)
		{
			return -1;
		}
		const size_t End = FileName.size() - Suffix.size();
		const size_t Dash = FileName.rfind('-', End);
		const size_t Dot = FileName.rfind('.', End - 1);
		if (Dash == std::string::npos || Dash + 1 >= End || (Dot != std::string::npos && Dot > Dash))
		{
			return -1;
		}
		int64_t Value = 0;
		for (size_t Index = Dash + 1; Index < End; ++Index)
		{
			const char Digit = FileName[Index];
			if (Digit < '0' || Digit > '9' || Value > (INT64_MAX - 9) / 10)
			{
				return -1;
			}
			Value = Value * 10 + (Digit - '0');
		}
		return Value;
	}

	// File times can tie within one process's quick successive writes; the sequence breaks the tie.
	inline bool IsNewerTemp(int64_t StampA, int64_t SequenceA, int64_t StampB, int64_t SequenceB)
	{
		return StampA != StampB ? StampA > StampB : SequenceA > SequenceB;
	}

	// Candidates come newest first. A temp file that could not be read may be the newest state, so
	// none is adopted or deleted past it and the caller treats the queue as unreadable.
	template <typename TReadAt>
	bool PlanTempRecovery(int32_t Count, TReadAt&& ReadAt, std::vector<ETempAction>& OutActions)
	{
		OutActions.assign(static_cast<size_t>(Count > 0 ? Count : 0), ETempAction::Delete);
		for (int32_t Index = 0; Index < Count; ++Index)
		{
			switch (ReadAt(Index))
			{
			case ETempRead::Parsed:
				OutActions[static_cast<size_t>(Index)] = ETempAction::Adopt;
				return true;
			case ETempRead::ReadFailed:
				OutActions.assign(OutActions.size(), ETempAction::Keep);
				return false;
			case ETempRead::Missing:
				OutActions[static_cast<size_t>(Index)] = ETempAction::Keep;
				break;
			case ETempRead::Unparseable:
				break;
			}
		}
		return true;
	}
}
