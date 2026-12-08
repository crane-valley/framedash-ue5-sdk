// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashQueuePartition.h"

#include <cstring>

#include <gtest/gtest.h>

namespace
{
uint32_t HashOf(const char* Utf8)
{
	return Framedash::QueuePartitionHash(reinterpret_cast<const uint8_t*>(Utf8), std::strlen(Utf8));
}
}

TEST(QueuePartition, MatchesCanonicalFnv1aVectors)
{
	EXPECT_EQ(HashOf(""), 0x811c9dc5u);
	EXPECT_EQ(HashOf("a"), 0xe40c292cu);
	EXPECT_EQ(HashOf("foobar"), 0xbf9cf968u);
}

// Expected values were produced by running Unity's FilePersistence.StableHashHex verbatim.
TEST(QueuePartition, MatchesUnityForEndpointAndKey)
{
	EXPECT_EQ(HashOf("https://ingest.framedash.dev/v1/events\ntest-api-key"), 0x83af7ea1u);
	EXPECT_EQ(HashOf("http://localhost:8787/v1/events\nkey-\xE6\x97\xA5\xE6\x9C\xAC"), 0xb986ea6eu);
}

TEST(QueuePartition, DiffersByEndpointAndKey)
{
	const uint32_t Base = HashOf("https://ingest.framedash.dev/v1/events\nkey-a");
	EXPECT_NE(Base, HashOf("https://ingest.framedash.dev/v1/events\nkey-b"));
	EXPECT_NE(Base, HashOf("https://staging.framedash.dev/v1/events\nkey-a"));
}
