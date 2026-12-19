// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashSubsystem.h"
#include "Framedash.h"
#include "FramedashSettings.h"
#include "FramedashEventBuffer.h"
#include "FramedashTransport.h"
#include "FramedashSessionManager.h"
#include "FramedashPerformanceCollector.h"
#include "FramedashSamplingPolicy.h"
#include "FramedashPersistenceProvider.h"
#include "FramedashFlushPolicy.h"
#include "FramedashFieldClamps.h"
#include "FramedashStringUtil.h"
#include "FramedashEngineCompat.h"
#include "FramedashIoStats.h"
#include "FramedashIoTrackingPlatformFile.h"
#include "FramedashMapLoadTimer.h"
#include "FramedashInFlightClaims.h"
#include "FramedashSerialOpQueue.h"

#include "Async/Async.h"
#include "Misc/EngineVersion.h"
#include "HAL/PlatformTime.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Char.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "FramedashCameraMath.h"


void UFramedashSubsystem::Flush()
{
	if (bIsFlushing) return;
	if (!bInitialized || EventBuffer->IsEmpty()) return;

	bIsFlushing = true;
	EstimatedPayloadBytes = 0;
	TimeSinceLastFlush = 0.0f;

	TArray<FFramedashEvent> Events = EventBuffer->DequeueAll();

	// Durable-prefix ordering: never send fresh events ahead of an unacknowledged restored
	// prefix. A blocking wave stays at one normal batch, while the transport further halves an
	// attribute-heavy wave until each inline serialize/gzip estimate is at most 1 MiB and
	// checks the shared deadline between children. Deferred events stay buffered for the
	// next wave.
	const int32 SendCount = Framedash::PlanFlushWave(Events.Num(), PendingPersistedEventsToAck,
		bObserveFlushDelivery, FramedashConstants::MaxBatchSize, FramedashConstants::MaxPersistedEvents);

	if (SendCount < Events.Num())
	{
		TArray<FFramedashEvent> DeferredEvents;
		DeferredEvents.Reserve(Events.Num() - SendCount);
		for (int32 Index = SendCount; Index < Events.Num(); ++Index)
		{
			DeferredEvents.Add(MoveTemp(Events[Index]));
		}
		Events.SetNum(SendCount);
		for (auto&& DeferredEvent : DeferredEvents)
		{
			EventBuffer->Enqueue(MoveTemp(DeferredEvent));
		}
		EstimatedPayloadBytes = FlushPolicy->EstimatePayloadBytes(DeferredEvents.Num());
	}

	const uint64 BatchId = TrackInFlightBatch(Events);

#if UE_BUILD_DEBUG || UE_BUILD_DEVELOPMENT
	UE_LOG(LogFramedash, Log, TEXT("Flushing %d events."), Events.Num());
#else
	UE_LOG(LogFramedash, Verbose, TEXT("Flushing %d events."), Events.Num());
#endif
	Transport->SendBatch(
		MoveTemp(Events),
		[this, BatchId](TArray<FFramedashEvent>&& FailedEvents, int32 FailedEventOffset)
		{
			// A synchronous FlushBlocking is waiting on this wave: record that a batch
			// failed and was queued for retry so it returns false (delivery unconfirmed)
			// even though DequeueAll already emptied the in-memory buffer. Read at
			// callback time on the game thread, so it also catches a pre-existing async
			// wave whose callback fires during the pump.
			if (bObserveFlushDelivery)
			{
				bBlockingFlushSawFailure = true;
			}
			// The endpoint is not taking events, so a reactivation flush would only start another
			// retry cycle; the regular triggers send the rest.
			bReactivationFlushPending = false;
			InterruptPerformanceRun();
			PersistFailedEvents(MoveTemp(FailedEvents), BatchId, FailedEventOffset);
		},
		[this, BatchId](int32 DeliveredLeadingEventCount)
		{
			CloseInFlightBatch(BatchId, DeliveredLeadingEventCount);
			bIsFlushing = false;
			if (bReactivationFlushPending)
			{
				bReactivationFlushPending = false;
				Flush();
			}
		},
		[this](int32  )
		{
			bReactivationFlushPending = false;
			InterruptPerformanceRun();
			// The batch was permanently dropped WITHOUT delivery (endpoint insecure,
			// serialize failure, cross-origin redirect, or a poison/non-retryable HTTP
			// status such as a 401 invalid key). Both success and a poison-drop close with
			// the full count, so this distinct signal is the only way a synchronous
			// FlushBlocking can tell them apart: treat it as non-delivery so the call
			// returns false instead of falsely reporting success once the buffer drains.
			if (bObserveFlushDelivery)
			{
				bBlockingFlushSawFailure = true;
			}
		},
		// Serialize + dispatch synchronously while a blocking flush is observing, so its
		// outbound request does not depend on the game-thread task graph. Completion
		// isolation is uniform and does not branch on this dispatch choice.
		  bObserveFlushDelivery,
		BlockingDeadlineSeconds);
}

bool UFramedashSubsystem::FlushBlocking(int32 TimeoutMs)
{
	// GAME THREAD ONLY: the pump applies transport completions to game-thread-only state.
	// Off-thread, warn and refuse rather than risk a fatal assert (the never-crash rule;
	// mirrors SetPlayerId).
	if (!IsInGameThread())
	{
		UE_LOG(LogFramedash, Warning, TEXT("FlushBlocking must be called on the game thread. Ignoring."));
		return false;
	}
	if (!bInitialized || !Transport.IsValid() || !EventBuffer.IsValid())
	{
		return false;
	}
	// Endpoint-security fail-closed: sending is disabled, so a batch would be dropped
	// synchronously. Report failure now instead of pumping for a delivery that can
	// never happen (and instead of falsely returning true after the drop).
	if (!Transport->IsEndpointSecure())
	{
		return false;
	}
	// A non-positive budget cannot make progress; treat as an immediate timeout.
	if (TimeoutMs <= 0)
	{
		return false;
	}

	const int32 BudgetMs = FMath::Min(TimeoutMs, FramedashConstants::MaxFlushBlockingMs);
	const double Deadline = FPlatformTime::Seconds() + static_cast<double>(BudgetMs) / 1000.0;

	// Nothing buffered and no flush in flight: the documented contract returns true
	// ("or there was nothing to send") without entering the timed wait. Applying the
	// strict-budget verdict to an idle SDK could otherwise report false under a tiny
	// positive budget or a deschedule right after the deadline is computed. Events handed back
	// by a failed queue write, or an append still running, are not delivered yet.
	if (!bIsFlushing && EventBuffer->IsEmpty())
	{
		return !HasUnsettledPersistence();
	}

	// Observe delivery for the duration of the wait so the shared flush callbacks
	// (which run on this thread during the pump) can distinguish delivery from a
	// retry-queued failure. Cleared on every exit so a later async cadence failure
	// cannot perturb a subsequent call.
	bBlockingFlushSawFailure = false;
	BlockingDeadlineSeconds = Deadline;
	bObserveFlushDelivery = true;

	// Drain any flush already in flight at call time. Background serialization and HTTP
	// completion both publish through transport-owned queues, so work that has not reached
	// ProcessRequest yet is observable without touching the game-thread task graph or the
	// process-global HTTP manager. Exit as soon as a failure is recorded: a split child
	// can fail while a sibling waits on a ticker retry that cannot run on this blocked
	// thread; waiting on it would burn the whole budget for an already-decided false
	// verdict. The outstanding request stays tracked and settles via the Tick drains.
	while (bIsFlushing && !bBlockingFlushSawFailure && FPlatformTime::Seconds() < Deadline)
	{
		PumpTelemetryDelivery();
	}

	// Then flush the buffer to empty, one bounded wave per iteration. The subsystem limits a
	// wave to MaxBatchSize, and the transport size-splits attribute-heavy batches so the
	// shared deadline is checked before and after each <=1 MiB estimated serialize/gzip
	// unit. A single event is the only accepted indivisible residual. On failure the normal
	// retention callbacks set bBlockingFlushSawFailure, and later waves are not dispatched.
	while (!EventBuffer->IsEmpty() && !bBlockingFlushSawFailure &&
		FPlatformTime::Seconds() < Deadline)
	{
		Flush();
		// Same early exit as the pre-existing-flush drain above: once this wave has
		// recorded a failure, its ticker-scheduled retry cannot run on this blocked
		// thread, so waiting further only burns the remaining budget.
		while (bIsFlushing && !bBlockingFlushSawFailure && FPlatformTime::Seconds() < Deadline)
		{
			PumpTelemetryDelivery();
		}
	}

	bObserveFlushDelivery = false;
	BlockingDeadlineSeconds = TNumericLimits<double>::Max();

	// The loops above test the deadline only BEFORE an iteration, so a completion applied
	// during an iteration that crossed the deadline would otherwise still read as success.
	// Sample the clock once here, right after the drain that cleared bIsFlushing: the
	// late-confirmed batch stays acknowledged (never resent); the false return only
	// reports that confirmation landed past the caller's budget. Mirrors the Unity/Godot
	// strict-budget contract.
	const bool bWithinBudget = FPlatformTime::Seconds() < Deadline;
	const bool bDelivered = bWithinBudget && !bIsFlushing && EventBuffer->IsEmpty() &&
		!bBlockingFlushSawFailure && !HasUnsettledPersistence();

	// Keep an unresolved BatchId tracked after timeout. Its actual result now owns the only
	// decision: success closes exactly once, transient exhaustion re-enqueues once when the
	// queue is off, and a permanent rejection closes without creating a retry copy. If the
	// subsystem shuts down first, TakeUnpersistedEvents runs before transport destruction
	// and applies the configured persistence policy.
	return bDelivered;
}

void UFramedashSubsystem::PumpTelemetryDelivery()
{
	// Background serialization and request completion each publish into a transport-owned
	// queue. Dispatch drains first so its request can register and even complete before this
	// iteration applies snapshots. Both queues exclude unrelated game work.
	// The old global FHttpManager tick could synchronously complete arbitrary game-owned
	// requests here, re-enter gameplay delegates, and run unrelated work past TimeoutMs.
	//
	// Scheduled ticker retries and reactive 413 redispatch are still not driven here; they
	// retain their existing deadline/no-loss behavior. Direct-socket fallback results use
	// the same isolated drain instead of relying on the game-thread task graph.
	if (Transport.IsValid())
	{
		Transport->DrainPendingDispatches();
		Transport->DrainCompletedRequests();
	}

	// Yield the core so the socket / OS makes progress instead of busy-spinning -- but
	// only while the awaited wave is still open. Sleeping after the terminal drain could
	// push the clock past the deadline and make the strict-budget verdict (sampled right
	// after the wait loops exit) misreport an on-time confirmation as an overrun.
	if (bIsFlushing)
	{
		FPlatformProcess::Sleep(FramedashConstants::BlockingPumpStepSeconds);
	}
}

uint64 UFramedashSubsystem::TrackInFlightBatch(const TArray<FFramedashEvent>& Events)
{
	// Track batches even when the offline queue is disabled so their actual outcome remains
	// authoritative after a FlushBlocking timeout: transient failure can re-enqueue once,
	// while success or permanent rejection removes the only retained copy. Shutdown also
	// clears this map before destroying the transport. With the queue off there is no
	// restored prefix, so the positional acknowledgement path remains inert.

	FScopeLock Lock(&InFlightCriticalSection);
	const uint64 BatchId = NextBatchId++;
	const int32 PersistedEventCount = FMath::Min(PendingPersistedEventsToAck, Events.Num());
	PendingPersistedEventsToAck -= PersistedEventCount;

	FInFlightBatch InFlightBatch;
	InFlightBatch.PersistedEventCount = PersistedEventCount;
	InFlightBatch.Events.Reserve(Events.Num() - PersistedEventCount);
	for (int32 Index = PersistedEventCount; Index < Events.Num(); ++Index)
	{
		InFlightBatch.Events.Add(Events[Index]);
	}
	InFlightBatch.Claimed.Init(false, InFlightBatch.Events.Num());
	InFlightBatches.Add(BatchId, MoveTemp(InFlightBatch));
	return BatchId;
}

void UFramedashSubsystem::CloseInFlightBatch(uint64 BatchId, int32 DeliveredLeadingEventCount)
{
	if (BatchId == 0)
	{
		return;
	}

	int32 PersistedEventCount = 0;
	{
		FScopeLock Lock(&InFlightCriticalSection);
		if (FInFlightBatch* Batch = InFlightBatches.Find(BatchId))
		{
			PersistedEventCount = Batch->PersistedEventCount;
			InFlightBatches.Remove(BatchId);
		}
	}

	const int32 DeliveredPersistedEventCount = FMath::Min(PersistedEventCount, DeliveredLeadingEventCount);
	if (PersistedEventCount > 0 && PersistenceProvider.IsValid() && PersistenceQueue)
	{
		TSharedPtr<IPersistenceProvider, ESPMode::ThreadSafe> Provider = PersistenceProvider;
		// Prefix waves run one at a time, so this acknowledgement is positionally next. A wave
		// that did not deliver its whole prefix leaves events at the file head that later
		// acknowledgements would otherwise delete.
		const bool bPrefixIncomplete = DeliveredPersistedEventCount < PersistedEventCount;
		PersistenceQueue->Submit([Provider, DeliveredPersistedEventCount, bPrefixIncomplete]()
		{
			if (DeliveredPersistedEventCount > 0 && !Provider->DropOldest(DeliveredPersistedEventCount))
			{
				UE_LOG(LogFramedash, Warning, TEXT("Failed to acknowledge %d persisted event(s)."), DeliveredPersistedEventCount);
			}
			if (bPrefixIncomplete)
			{
				Provider->StopAcknowledging();
			}
		});
	}
}

TArray<FFramedashEvent> UFramedashSubsystem::TakeUnpersistedEvents()
{
	TArray<FFramedashEvent> Events;
	{
		FScopeLock Lock(&InFlightCriticalSection);
		InFlightBatches.KeySort(TLess<uint64>());
		for (auto&& Pair : InFlightBatches)
		{
			FInFlightBatch& Batch = Pair.Value;
			Framedash::ClaimRemaining(Batch.Claimed, Batch.Events.Num(), [&Events, &Batch](int32 FreshIndex)
			{
				Events.Add(MoveTemp(Batch.Events[FreshIndex]));
			});
		}
		InFlightBatches.Empty();
	}

	if (EventBuffer.IsValid())
	{
		TArray<FFramedashEvent> Buffered = EventBuffer->DequeueAll();
		// The restored prefix is still in the durable queue; re-appending it would duplicate it
		// on the next launch.
		const int32 DurableCount = FMath::Min(PendingPersistedEventsToAck, Buffered.Num());
		for (int32 Index = DurableCount; Index < Buffered.Num(); ++Index)
		{
			Events.Add(MoveTemp(Buffered[Index]));
		}
	}
	return Events;
}

bool UFramedashSubsystem::AppendAndWait(const TArray<FFramedashEvent>& Events, bool bWholeOnly, FFramedashAppendOutcome& OutOutcome)
{
	OutOutcome = FFramedashAppendOutcome();
	if (!PersistenceProvider.IsValid() || !PersistenceQueue)
	{
		return false;
	}
	struct FResult
	{
		bool bSaved = false;
		FFramedashAppendOutcome Outcome;
	};
	TSharedPtr<IPersistenceProvider, ESPMode::ThreadSafe> Provider = PersistenceProvider;
	TSharedRef<FResult, ESPMode::ThreadSafe> Result = MakeShared<FResult, ESPMode::ThreadSafe>();
	PersistenceQueue->Submit([Provider, Events, bWholeOnly, Result]()
	{
		Result->bSaved = Provider->Append(Events, bWholeOnly, Result->Outcome);
	});
	WaitForPersistence();
	OutOutcome = Result->Outcome;
	return Result->bSaved;
}

void UFramedashSubsystem::SubmitAppend(TArray<FFramedashEvent>&& Events, bool bWholeOnly, const TCHAR* Context)
{
	const int32 EventCount = Events.Num();
	if (EventCount == 0)
	{
		return;
	}
	if (!PersistenceProvider.IsValid() || !PersistenceQueue)
	{
		UE_LOG(LogFramedash, Warning, TEXT("Failed to persist %d event(s) %s."), EventCount, Context);
		return;
	}

	TSharedPtr<IPersistenceProvider, ESPMode::ThreadSafe> Provider = PersistenceProvider;
	TSharedPtr<FFramedashReturnedEvents, ESPMode::ThreadSafe> Returned = ReturnedEvents;
	if (Returned.IsValid())
	{
		++Returned->PendingAppends;
	}
	PersistenceQueue->Submit([Provider, Returned, Events = MoveTemp(Events), EventCount, bWholeOnly, Context]()
	{
		FFramedashAppendOutcome Outcome;
		const bool bSaved = Provider->Append(Events, bWholeOnly, Outcome);
		const int32 Kept = bSaved ? FMath::Clamp(Outcome.Accepted, 0, EventCount) : 0;
		if (!bSaved)
		{
			UE_LOG(LogFramedash, Warning, TEXT("Failed to persist %d event(s) %s; returning them to the buffer."), EventCount, Context);
		}
		else if (Kept < EventCount)
		{
			UE_LOG(LogFramedash, Warning, TEXT("Offline queue full: persisted %d of %d event(s) %s; returning the rest to the buffer."),
				Kept, EventCount, Context);
		}
		else
		{
			UE_LOG(LogFramedash, Log, TEXT("Persisted %d event(s) %s."), EventCount, Context);
		}
		if (Returned.IsValid())
		{
			FScopeLock Lock(&Returned->CriticalSection);
			for (int32 Index = Kept; Index < EventCount; ++Index)
			{
				Returned->Events.Add(Events[Index]);
			}
			--Returned->PendingAppends;
		}
	});
}

void UFramedashSubsystem::PersistFailedEvents(TArray<FFramedashEvent>&& FailedEvents, uint64 BatchId, int32 FailedEventOffset)
{
	TArray<FFramedashEvent> Events;
	{
		FScopeLock Lock(&InFlightCriticalSection);
		FInFlightBatch* Batch = InFlightBatches.Find(BatchId);
		if (Batch == nullptr)
		{
			return;
		}
		Framedash::ClaimFailedSlice(Batch->Claimed, Batch->Events.Num(), Batch->PersistedEventCount,
			FailedEventOffset, FailedEvents.Num(), [&Events, &FailedEvents](int32 SliceIndex)
			{
				Events.Add(MoveTemp(FailedEvents[SliceIndex]));
			});
	}
	if (Events.Num() == 0)
	{
		return;
	}

	if (!bOfflineQueueEnabled)
	{
		// No disk queue: re-enqueue in the bounded ring so a transient failure (including a
		// FlushBlocking timeout) is retried by a later flush instead of lost.
		if (EventBuffer.IsValid())
		{
			for (auto&& Event : Events)
			{
				EventBuffer->Enqueue(MoveTemp(Event));
			}
		}
		return;
	}

	SubmitAppend(MoveTemp(Events), true, TEXT("after transient send failure"));
}

void UFramedashSubsystem::WaitForPersistence()
{
	if (PersistenceQueue)
	{
		PersistenceQueue->WaitUntilIdle();
	}
}

void UFramedashSubsystem::HandleApplicationWillEnterBackground()
{
	// iOS and Android broadcast these on the game thread; anything else would race the
	// game-thread-only buffer and transport state.
	if (!bInitialized || !IsInGameThread() || !EventBuffer.IsValid())
	{
		return;
	}
	InterruptPerformanceRun();
	bBackgroundedSinceReactivation = true;
	bReactivationFlushPending = false;
	if (!bOfflineQueueEnabled)
	{
		Flush();
		return;
	}
	WaitForPersistence();
	ReclaimReturnedEvents();
	// The OS may suspend or kill the app once this returns, so a mirror rewrite must land even
	// when there is nothing new to append.
	SubmitRewriteIfDiverged();
	WaitForPersistence();

	// Buffered events go first: when the file then held exactly the durable prefix, they extend
	// it and stay in the buffer, so the first flush after resume delivers and acknowledges them.
	// Otherwise persisted events leave memory and are sent on the next launch rather than twice
	// now. An in-flight batch is persisted too, and its send is then stopped. Whatever the queue
	// does not accept stays in memory. Never-sent buffered events may be split at the cap; each
	// in-flight batch and the returned events are persisted whole.
	TArray<FFramedashEvent> Buffered = EventBuffer->DequeueAll();
	const int32 DurableCount = FMath::Min(PendingPersistedEventsToAck, Buffered.Num());
	TArray<FFramedashEvent> BufferedFresh;
	for (int32 Index = DurableCount; Index < Buffered.Num(); ++Index)
	{
		BufferedFresh.Add(Buffered[Index]);
	}
	FFramedashAppendOutcome BufferedOutcome;
	const bool bBufferedSaved = BufferedFresh.Num() > 0 && AppendAndWait(BufferedFresh, false, BufferedOutcome);
	const int32 BufferedAccepted = bBufferedSaved ? FMath::Clamp(BufferedOutcome.Accepted, 0, BufferedFresh.Num()) : 0;
	const bool bExtendsPrefix = Framedash::ExtendsDurablePrefix(bBufferedSaved, BufferedOutcome.PriorSize, DurableCount);

	const int32 KeepBufferedFrom = DurableCount + (bExtendsPrefix ? 0 : BufferedAccepted);
	for (int32 Index = 0; Index < Buffered.Num(); ++Index)
	{
		if (Index < DurableCount || Index >= KeepBufferedFrom)
		{
			EventBuffer->Enqueue(MoveTemp(Buffered[Index]));
		}
	}
	if (bExtendsPrefix)
	{
		PendingPersistedEventsToAck = DurableCount + BufferedAccepted;
	}

	struct FInFlightUnit
	{
		uint64 BatchId = 0;
		TArray<int32> FreshIndices;
		TArray<FFramedashEvent> Events;
	};
	TArray<FInFlightUnit> InFlightUnits;
	{
		FScopeLock Lock(&InFlightCriticalSection);
		InFlightBatches.KeySort(TLess<uint64>());
		for (const auto& Pair : InFlightBatches)
		{
			const FInFlightBatch& Batch = Pair.Value;
			FInFlightUnit Unit;
			Unit.BatchId = Pair.Key;
			for (int32 FreshIndex = 0; FreshIndex < Batch.Events.Num(); ++FreshIndex)
			{
				if (!Batch.Claimed[FreshIndex])
				{
					Unit.FreshIndices.Add(FreshIndex);
					Unit.Events.Add(Batch.Events[FreshIndex]);
				}
			}
			if (Unit.Events.Num() > 0)
			{
				InFlightUnits.Add(MoveTemp(Unit));
			}
		}
	}
	int32 Attempted = BufferedFresh.Num();
	int32 Persisted = BufferedAccepted;
	for (const auto& Unit : InFlightUnits)
	{
		Attempted += Unit.Events.Num();
		FFramedashAppendOutcome UnitOutcome;
		if (!AppendAndWait(Unit.Events, true, UnitOutcome) || UnitOutcome.Accepted < Unit.Events.Num())
		{
			continue;
		}
		Persisted += Unit.Events.Num();
		FScopeLock Lock(&InFlightCriticalSection);
		if (FInFlightBatch* Batch = InFlightBatches.Find(Unit.BatchId))
		{
			for (const auto FreshIndex : Unit.FreshIndices)
			{
				Batch->Claimed[FreshIndex] = true;
			}
		}
	}

	// A retry, split half or fallback resuming after the app returns would post a batch the queue
	// now holds, and the next launch would send it again in a different envelope. A request the
	// server had already accepted before this point stays the accepted ADR 0025 duplicate.
	TArray<uint64> StoppedBatchIds;
	{
		FScopeLock Lock(&InFlightCriticalSection);
		Framedash::FInFlightStopPlan StopPlan;
		for (const auto& Pair : InFlightBatches)
		{
			StopPlan.AddWave(Pair.Value.Claimed, Pair.Value.Events.Num());
		}
		if (StopPlan.ShouldStop())
		{
			InFlightBatches.GenerateKeyArray(StoppedBatchIds);
		}
	}
	if (StoppedBatchIds.Num() > 0 && Transport.IsValid())
	{
		Transport->StopSending();
		// The stopped sends never report, so their waves are settled here. A restored prefix that
		// rode along was not delivered, which stops acknowledgements for the session.
		for (const auto BatchId : StoppedBatchIds)
		{
			CloseInFlightBatch(BatchId, 0);
		}
		bIsFlushing = false;
	}

	TArray<FFramedashEvent> Returned = TakeReturnedEvents();
	if (Returned.Num() > 0)
	{
		Attempted += Returned.Num();
		FFramedashAppendOutcome ReturnedOutcome;
		if (AppendAndWait(Returned, true, ReturnedOutcome) && ReturnedOutcome.Accepted >= Returned.Num())
		{
			Persisted += Returned.Num();
		}
		else
		{
			ReturnToBuffer(MoveTemp(Returned));
		}
	}

	if (Persisted > 0)
	{
		UE_LOG(LogFramedash, Log, TEXT("Persisted %d event(s) on entering background."), Persisted);
	}
	const int32 Unsaved = Attempted - Persisted;
	if (Unsaved > 0 && Unsaved != BackgroundUnsavedReported)
	{
		UE_LOG(LogFramedash, Warning,
			TEXT("Could not persist %d event(s) on entering background; they stay in memory."), Unsaved);
	}
	BackgroundUnsavedReported = Unsaved;
	EstimatedPayloadBytes = FlushPolicy.IsValid() ? FlushPolicy->EstimatePayloadBytes(EventBuffer->Count()) : 0;
}

void UFramedashSubsystem::HandleApplicationHasReactivated()
{
	// Android also reactivates right after launch; a flush there would send the first events alone
	// instead of at the regular triggers.
	if (!bInitialized || !IsInGameThread() || !EventBuffer.IsValid() || !bBackgroundedSinceReactivation)
	{
		return;
	}
	bBackgroundedSinceReactivation = false;
	BackgroundUnsavedReported = 0;
	// Events kept in memory on backgrounding, persisted or refused by a full queue, would otherwise
	// wait for the interval flush.
	ReclaimReturnedEvents();
	bReactivationFlushPending = bIsFlushing;
	Flush();
}

TArray<FFramedashEvent> UFramedashSubsystem::TakeReturnedEvents()
{
	TArray<FFramedashEvent> Events;
	if (ReturnedEvents.IsValid())
	{
		FScopeLock Lock(&ReturnedEvents->CriticalSection);
		Events = MoveTemp(ReturnedEvents->Events);
		ReturnedEvents->Events.Reset();
	}
	return Events;
}

void UFramedashSubsystem::ReturnToBuffer(TArray<FFramedashEvent>&& Events)
{
	if (Events.Num() == 0 || !ReturnedEvents.IsValid())
	{
		return;
	}
	{
		FScopeLock Lock(&ReturnedEvents->CriticalSection);
		ReturnedEvents->Events.Append(MoveTemp(Events));
	}
	ReclaimReturnedEvents();
}

void UFramedashSubsystem::ReclaimReturnedEvents()
{
	if (!ReturnedEvents.IsValid() || !EventBuffer.IsValid())
	{
		return;
	}
	FScopeLock Lock(&ReturnedEvents->CriticalSection);
	TArray<FFramedashEvent>& Pending = ReturnedEvents->Events;
	if (Pending.Num() == 0)
	{
		return;
	}
	// Returned events are already owned and unsent, as is everything in the buffer, so they wait
	// here for free space rather than evict buffered events; Tick retries every frame.
	int32 Reclaimed = 0;
	for (; Reclaimed < Pending.Num(); ++Reclaimed)
	{
		if (!EventBuffer->TryEnqueuePreservingOldest(MoveTemp(Pending[Reclaimed])))
		{
			break;
		}
	}
	Pending.RemoveAt(0, Reclaimed, FRAMEDASH_ALLOW_SHRINKING_NO);
	if (FlushPolicy.IsValid())
	{
		EstimatedPayloadBytes += FlushPolicy->EstimatePayloadBytes(Reclaimed);
	}
}

bool UFramedashSubsystem::HasUnsettledPersistence()
{
	if (!ReturnedEvents.IsValid())
	{
		return false;
	}
	FScopeLock Lock(&ReturnedEvents->CriticalSection);
	return ReturnedEvents->Events.Num() > 0 || ReturnedEvents->PendingAppends.load() > 0;
}

void UFramedashSubsystem::SubmitRewriteIfDiverged()
{
	if (PersistenceProvider.IsValid() && PersistenceQueue)
	{
		TSharedPtr<IPersistenceProvider, ESPMode::ThreadSafe> Provider = PersistenceProvider;
		PersistenceQueue->Submit([Provider]()
		{
			Provider->RewriteIfDiverged();
		});
	}
}
