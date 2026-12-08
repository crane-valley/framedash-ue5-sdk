// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashSubsystem.h"
#include "Framedash.h"
#include "FramedashEventBuffer.h"
#include "FramedashIoTrackingPlatformFile.h"
#include "FramedashPersistenceProvider.h"
#include "FramedashSerialOpQueue.h"
#include "FramedashTransport.h"

#include "Misc/ScopeLock.h"

namespace
{
const TCHAR* const BuiltInEndpointUrl = TEXT("https://ingest.framedash.dev/v1/events");

bool DeleteStoredQueue(const TSharedPtr<IPersistenceProvider, ESPMode::ThreadSafe>& SessionProvider,
	const FString& EndpointUrl, const FString& ApiKey)
{
	if (SessionProvider.IsValid() && SessionProvider->HoldsWriterClaim())
	{
		return SessionProvider->Purge();
	}
	FFilePersistence Queue(FFilePersistence::QueueFilePathFor(EndpointUrl, ApiKey));
	return Queue.AcquireWriterLock() && Queue.Purge();
}
}

bool UFramedashSubsystem::ShutdownAndDiscardTelemetry()
{
	if (!IsInGameThread() || !bInitialized || bDiscardInProgress)
	{
		return false;
	}

	if (Transport.IsValid())
	{
		Transport->StopSending();
	}
	const FString QueueEndpointUrl = Transport.IsValid() ? Transport->GetEndpointUrl() : CachedEndpointUrl;
	const FString QueueApiKey = Transport.IsValid() ? Transport->GetApiKey() : CachedApiKey;
	bInitialized = false;
	bDiscardInProgress = true;

	// Destroying the transport stops its retries, queued dispatches and completion handoffs, so no
	// failed batch reaches the offline queue and nothing is requeued.
	Transport.Reset();

	int32 DroppedCount = 0;
	{
		FScopeLock Lock(&InFlightCriticalSection);
		for (const auto& Pair : InFlightBatches)
		{
			DroppedCount += Pair.Value.PersistedEventCount + Pair.Value.Events.Num();
		}
		InFlightBatches.Empty();
	}
	if (EventBuffer.IsValid())
	{
		DroppedCount += EventBuffer->DequeueAll().Num();
	}

	if (PersistenceQueue)
	{
		PersistenceQueue->CancelPendingAndWait();
	}
	if (ReturnedEvents.IsValid())
	{
		FScopeLock Lock(&ReturnedEvents->CriticalSection);
		DroppedCount += ReturnedEvents->Events.Num();
		ReturnedEvents->Events.Reset();
	}
	ReturnedEvents.Reset();

	const bool bDeleted = DeleteStoredQueue(PersistenceProvider, QueueEndpointUrl, QueueApiKey);
	DestroyComponents();

	// Balanced here rather than by reusing Deinitialize, which would also unregister the background
	// delegates that a later InitializeTelemetry does not register again.
	if (bTrackDiskIoInstalled)
	{
		FFramedashIoTrackingPlatformFile::Disable();
		bTrackDiskIoInstalled = false;
	}
	// InitializeInternal tracks session_start before the first Tick samples the camera again.
	{
		FScopeLock Lock(&CameraRotationCS);
		bHasCachedCamera = false;
		CachedCameraYaw = 0.0f;
		CachedCameraPitch = 0.0f;
	}

	bDiscardInProgress = false;
	UE_LOG(LogFramedash, Log, TEXT("Framedash SDK shut down; %d unsent event(s) discarded."), DroppedCount);
	if (!bDeleted)
	{
		UE_LOG(LogFramedash, Warning,
			TEXT("The offline queue for this endpoint and API key could not be confirmed deleted; call DeleteOfflineQueue() to retry."));
	}
	return bDeleted;
}

bool UFramedashSubsystem::DeleteOfflineQueue(const FString& ApiKey, const FString& EndpointUrl)
{
	if (!IsInGameThread() || bInitialized || bDiscardInProgress || ApiKey.IsEmpty())
	{
		return false;
	}
	const bool bDeleted = DeleteStoredQueue(nullptr,
		EndpointUrl.IsEmpty() ? FString(BuiltInEndpointUrl) : EndpointUrl, ApiKey);
	if (!bDeleted)
	{
		UE_LOG(LogFramedash, Warning,
			TEXT("The offline queue for this endpoint and API key could not be confirmed deleted; it may be in use by another instance."));
	}
	return bDeleted;
}
