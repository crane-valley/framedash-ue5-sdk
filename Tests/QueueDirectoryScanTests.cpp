// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashQueueDirectoryScan.h"

#include <string>
#include <vector>

#include <gtest/gtest.h>

using Framedash::FQueueDirectoryScan;
using Framedash::ScanQueueDirectory;

namespace
{
const std::string QueueName = "offline-queue-0000abcd.json";
const std::string LegacyName = "offline-queue.json";
}

TEST(QueueDirectoryScan, FindsThePartitionAndLegacyQueuesAndTheirTemps_ButNotTheClaimOrOtherQueues)
{
	const std::vector<std::string> Names = {
		"offline-queue-0000abcd.json",
		"offline-queue-0000abcd.json.lock",
		"offline-queue-0000abcd.json.4242-7.tmp",
		"offline-queue-0000abcd.json.4242.tmp",
		"offline-queue.json",
		"offline-queue.json.4242.tmp",
		"offline-queue-ffff0000.json",
		"offline-queue-ffff0000.json.1-1.tmp",
		"offline-queue-0000abcd.json.tmp",
		"offline-queue-0000abcd.jsonx.1.tmp",
	};

	const FQueueDirectoryScan Scan = ScanQueueDirectory(Names, QueueName, LegacyName);

	EXPECT_TRUE(Scan.bSawWriterClaim);
	EXPECT_EQ(Scan.Stored, (std::vector<std::string>{
		"offline-queue-0000abcd.json",
		"offline-queue-0000abcd.json.4242-7.tmp",
		"offline-queue-0000abcd.json.4242.tmp",
		"offline-queue.json",
		"offline-queue.json.4242.tmp",
	}));
}

TEST(QueueDirectoryScan, AListingThatDoesNotSeeTheClaimProvesNothing)
{
	const FQueueDirectoryScan Scan = ScanQueueDirectory({}, QueueName, LegacyName);

	EXPECT_FALSE(Scan.bSawWriterClaim);
	EXPECT_TRUE(Scan.Stored.empty());
}

TEST(QueueDirectoryScan, AnotherPartitionsClaimIsNotThisOne)
{
	const FQueueDirectoryScan Scan = ScanQueueDirectory(
		{"offline-queue-ffff0000.json.lock", "offline-queue-0000abcd.json"}, QueueName, LegacyName);

	EXPECT_FALSE(Scan.bSawWriterClaim);
	EXPECT_EQ(Scan.Stored, (std::vector<std::string>{"offline-queue-0000abcd.json"}));
}

TEST(QueueDirectoryScan, MatchesNamesInAnyCase)
{
	const FQueueDirectoryScan Scan = ScanQueueDirectory(
		{"OFFLINE-QUEUE-0000ABCD.JSON", "Offline-Queue-0000abcd.json.LOCK",
			"offline-queue-0000abcd.json.4242-7.TMP", "OFFLINE-QUEUE.JSON", "Offline-Queue.Json.4242.Tmp"},
		QueueName, LegacyName);

	EXPECT_TRUE(Scan.bSawWriterClaim);
	EXPECT_EQ(Scan.Stored, (std::vector<std::string>{
		"OFFLINE-QUEUE-0000ABCD.JSON",
		"offline-queue-0000abcd.json.4242-7.TMP",
		"OFFLINE-QUEUE.JSON",
		"Offline-Queue.Json.4242.Tmp",
	}));
}

TEST(QueueDirectoryScan, TakesEveryPartitionTemp_ButOnlyTheLegacyWritersTempNames)
{
	const FQueueDirectoryScan Scan = ScanQueueDirectory(
		{"offline-queue-0000abcd.json.lock", "offline-queue-0000abcd.json.backup.tmp",
			"offline-queue.json.backup.tmp", "offline-queue.json.4242-7.tmp", "offline-queue.json.-7.tmp",
			"offline-queue.json.4242-.tmp", "offline-queue.json..tmp", "offline-queue.json.42a.tmp"},
		QueueName, LegacyName);

	EXPECT_EQ(Scan.Stored, (std::vector<std::string>{
		"offline-queue-0000abcd.json.backup.tmp",
		"offline-queue.json.4242-7.tmp",
	}));
}
