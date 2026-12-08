// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "FramedashTypes.h"
#include "FramedashOfflineQueueState.h"
#include "Templates/UniquePtr.h"

#include <atomic>
#include <string>

class IFileHandle;

struct FFramedashAppendOutcome
{
	int32 Accepted = 0;
	// The queue length before the append, or -1 once acknowledgements have stopped and the
	// file head may no longer match the in-memory durable prefix.
	int32 PriorSize = -1;
};

/**
 * Stores unsent telemetry so shutdowns and transient network failures do not
 * lose the whole in-memory queue. Implementations must stay fail-safe.
 */
class IPersistenceProvider
{
public:
	virtual ~IPersistenceProvider() = default;

	TArray<FFramedashEvent> Load()
	{
		TArray<FFramedashEvent> Events;
		TryLoad(Events);
		return Events;
	}

	virtual bool TryLoad(TArray<FFramedashEvent>& OutEvents) = 0;
	virtual bool Save(const TArray<FFramedashEvent>& Events) = 0;
	virtual bool Append(const TArray<FFramedashEvent>& Events, bool bWholeOnly, FFramedashAppendOutcome& OutOutcome) = 0;
	virtual bool DropOldest(int32 Count) = 0;
	virtual void StopAcknowledging() = 0;
	virtual bool RewriteIfDiverged() = 0;
	virtual bool Clear() = 0;
	virtual bool HoldsWriterClaim() const { return false; }
	virtual bool Purge() { return false; }
};

class FNullPersistence final : public IPersistenceProvider
{
public:
	virtual bool TryLoad(TArray<FFramedashEvent>& OutEvents) override;
	virtual bool Save(const TArray<FFramedashEvent>& Events) override;
	virtual bool Append(const TArray<FFramedashEvent>& Events, bool bWholeOnly, FFramedashAppendOutcome& OutOutcome) override;
	virtual bool DropOldest(int32 Count) override;
	virtual void StopAcknowledging() override {}
	virtual bool RewriteIfDiverged() override { return true; }
	virtual bool Clear() override;
};

class FFilePersistence final : public IPersistenceProvider
{
public:
	explicit FFilePersistence(FString InQueueFilePath);
	virtual ~FFilePersistence() override;

	virtual bool TryLoad(TArray<FFramedashEvent>& OutEvents) override;
	virtual bool Save(const TArray<FFramedashEvent>& Events) override;
	virtual bool Append(const TArray<FFramedashEvent>& Events, bool bWholeOnly, FFramedashAppendOutcome& OutOutcome) override;
	virtual bool DropOldest(int32 Count) override;
	virtual void StopAcknowledging() override;
	virtual bool RewriteIfDiverged() override;
	virtual bool Clear() override;
	virtual bool HoldsWriterClaim() const override { return !WriterLockKey.empty(); }
	// Needs the held claim; every write after it is refused so nothing recreates the deleted queue.
	virtual bool Purge() override;

	bool AcquireWriterLock();
	bool AdoptLegacyQueue(const FString& LegacyQueueFilePath);

	static FString QueueFilePathFor(const FString& EndpointUrl, const FString& ApiKey);
	static FString LegacyQueueFilePath();

private:
	enum class EReadResult : uint8
	{
		Missing,
		Loaded,
		ReadFailed,
		Unparseable,
	};

	EReadResult ReadFromDisk(TArray<FFramedashEvent>& OutEvents) const;
	static EReadResult ReadQueueFile(const FString& Path, TArray<FFramedashEvent>& OutEvents);
	bool RecoverInterruptedReplace() const;
	TArray<FString> FindTempFiles() const;
	bool FindStoredFiles(TArray<FString>& OutPaths) const;
	void DeleteTempFiles() const;
	bool ReplaceQueueFile(const FString& From) const;
	bool SaveToDisk(const TArray<FFramedashEvent>& Events) const;
	bool ClearFromDisk() const;
	void EnsureLoaded();
	bool WriteMirror(TArray<FFramedashEvent>&& Next);

	FString QueueFilePath;
	// The last content successfully written, so a replace that deleted the file before failing
	// to rename the new one can be rewritten instead of losing the queue.
	TArray<FFramedashEvent> Mirror;
	Framedash::FOfflineQueueState State;
	bool bLoaded = false;
	bool bClosed = false;
	mutable bool bTempRetained = false;
	TUniquePtr<IFileHandle> WriterLockHandle;
	std::string WriterLockKey;
};

struct FFramedashReturnedEvents
{
	FCriticalSection CriticalSection;
	TArray<FFramedashEvent> Events;
	std::atomic<int32> PendingAppends{0};
};
