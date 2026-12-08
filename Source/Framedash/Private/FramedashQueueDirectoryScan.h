// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace Framedash
{
	struct FQueueDirectoryScan
	{
		bool bSawWriterClaim = false;
		std::vector<std::string> Stored;
	};

	// Case is ignored because the queue is opened by a path that a case-insensitive file system
	// resolves to a file of any case, and the engine's wildcard search ignores case.
	inline bool MatchesAt(const std::string& Name, std::size_t Offset, const std::string& Part)
	{
		if (Offset > Name.size() || Name.size() - Offset < Part.size())
		{
			return false;
		}
		for (std::size_t Index = 0; Index < Part.size(); ++Index)
		{
			char A = Name[Offset + Index];
			char B = Part[Index];
			A = (A >= 'A' && A <= 'Z') ? static_cast<char>(A - 'A' + 'a') : A;
			B = (B >= 'A' && B <= 'Z') ? static_cast<char>(B - 'A' + 'a') : B;
			if (A != B)
			{
				return false;
			}
		}
		return true;
	}

	inline bool IsDigitRun(const std::string& Name, std::size_t Begin, std::size_t End)
	{
		if (Begin >= End)
		{
			return false;
		}
		for (std::size_t Index = Begin; Index < End; ++Index)
		{
			if (Name[Index] < '0' || Name[Index] > '9')
			{
				return false;
			}
		}
		return true;
	}

	inline bool TempMiddle(const std::string& Name, const std::string& QueueName, std::size_t& OutBegin, std::size_t& OutEnd)
	{
		const std::string Suffix = ".tmp";
		OutBegin = QueueName.size() + 1;
		if (Name.size() < OutBegin + Suffix.size()
			|| !MatchesAt(Name, 0, QueueName)
			|| Name[QueueName.size()] != '.'
			|| !MatchesAt(Name, Name.size() - Suffix.size(), Suffix))
		{
			return false;
		}
		OutEnd = Name.size() - Suffix.size();
		return true;
	}

	inline bool IsQueueFile(const std::string& Name, const std::string& QueueName)
	{
		return Name.size() == QueueName.size() && MatchesAt(Name, 0, QueueName);
	}

	// Every "<queue>.*.tmp": the initialization adopts any of them as an interrupted write.
	inline bool IsPartitionTemp(const std::string& Name, const std::string& QueueName)
	{
		std::size_t Begin = 0;
		std::size_t End = 0;
		return TempMiddle(Name, QueueName, Begin, End);
	}

	// Nothing adopts a legacy temp, so only the names its writers produced: "<queue>.<pid>.tmp"
	// and "<queue>.<pid>-<sequence>.tmp".
	inline bool IsLegacyTemp(const std::string& Name, const std::string& QueueName)
	{
		std::size_t Begin = 0;
		std::size_t End = 0;
		if (!TempMiddle(Name, QueueName, Begin, End))
		{
			return false;
		}
		const std::size_t Dash = Name.find('-', Begin);
		if (Dash == std::string::npos || Dash >= End)
		{
			return IsDigitRun(Name, Begin, End);
		}
		return IsDigitRun(Name, Begin, Dash) && IsDigitRun(Name, Dash + 1, End);
	}

	inline FQueueDirectoryScan ScanQueueDirectory(const std::vector<std::string>& Names,
		const std::string& QueueName, const std::string& LegacyName)
	{
		FQueueDirectoryScan Scan;
		const std::string ClaimName = QueueName + ".lock";
		for (const auto& Name : Names)
		{
			if (IsQueueFile(Name, ClaimName))
			{
				Scan.bSawWriterClaim = true;
			}
			else if (IsQueueFile(Name, QueueName) || IsPartitionTemp(Name, QueueName)
				|| IsQueueFile(Name, LegacyName) || IsLegacyTemp(Name, LegacyName))
			{
				Scan.Stored.push_back(Name);
			}
		}
		return Scan;
	}
}
