// Copyright 2026 Crane Valley. All Rights Reserved.

#include "CoreMinimal.h"

// Dev-only AND opt-in. WITH_DEV_AUTOMATION_TESTS alone is not enough: BuildPlugin
// produces Development/Editor DLLs with that flag set, so gating on it would ship this
// spec inside the redistributable binaries. Its destructive BeforeEach clears the
// project's Saved/Framedash offline queue, so a game running product-filter automation
// would wipe its own persisted telemetry. FRAMEDASH_WITH_AUTOMATION_SPECS is defined to
// 1 only when Framedash.Build.cs sees FRAMEDASH_BUILD_AUTOMATION_SPECS=1 (set by the
// automation-spec CI job and the README local-run instructions), so the spec compiles
// ONLY for the dedicated automation build and never for BuildPlugin / a game project.
#if WITH_DEV_AUTOMATION_TESTS && FRAMEDASH_WITH_AUTOMATION_SPECS

#include "Misc/AutomationTest.h"
#include "UObject/UObjectGlobals.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"

#include "FramedashSubsystem.h"
#include "FramedashSettings.h"
#include "FramedashPersistenceProvider.h"
#include "FramedashTypes.h"

// In-engine coverage for the UFramedashSubsystem shutdown/durability contract. The
// engine-independent GoogleTest harness (sdks/ue5/Tests) cannot reach this path:
// ShutdownTelemetry / TakeUnpersistedEvents / the serialized persistence queue and the
// offline-queue restore in InitializeInternal are all UE-type-coupled (FString, TArray,
// and the file-backed FFilePersistence). Per the PLANS guardrail the event
// buffer and transport must NOT be extracted to pure C++, so their teardown contract is
// exercised here through the public subsystem API against a real on-disk offline queue.

namespace
{
	FFilePersistence ShutdownSpecQueue()
	{
		return FFilePersistence(FFilePersistence::QueueFilePathFor(
			TEXT("http://127.0.0.1:1"), TEXT("dummy-key")));
	}

	void ClearShutdownSpecQueueFiles()
	{
		ShutdownSpecQueue().Clear();
		FFilePersistence(FFilePersistence::LegacyQueueFilePath()).Clear();
	}

	FFramedashEvent MakeShutdownSpecEvent(const TCHAR* Name)
	{
		FFramedashEvent Event;
		Event.EventName = Name;
		Event.SessionId = TEXT("spec-session");
		return Event;
	}

	int32 CountEventsByName(const TArray<FFramedashEvent>& Events, const TCHAR* Name)
	{
		int32 Total = 0;
		for (const auto& Event : Events)
		{
			if (Event.EventName == Name)
			{
				++Total;
			}
		}
		return Total;
	}
}

BEGIN_DEFINE_SPEC(FFramedashShutdownDurabilitySpec, "Framedash.Shutdown.Durability",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	// The subsystem reads bEnableOfflineQueue / bCaptureCameraRotation / bTrackDiskIo /
	// bAutoInitialize from the shared settings CDO, so each test mutates it and must
	// restore the editor's CDO afterward.
	bool bSavedAutoInitialize = false;
	bool bSavedEnableOfflineQueue = true;
	bool bSavedCaptureCameraRotation = true;
	bool bSavedTrackDiskIo = false;

	// UFramedashSubsystem is a UGameInstanceSubsystem (ClassWithin=UGameInstance), so it
	// must be constructed with a UGameInstance outer -- a transient-package outer trips a
	// handled ensure. A bare, uninitialized GameInstance is a sufficient owner for driving
	// the public telemetry API directly: the shutdown/durability path never dereferences
	// the owning GameInstance. Rooting the returned subsystem keeps this owner alive via
	// the outer chain.
	UFramedashSubsystem* MakeSubsystem()
	{
		UGameInstance* Owner = NewObject<UGameInstance>(GEngine);
		return NewObject<UFramedashSubsystem>(Owner);
	}

END_DEFINE_SPEC(FFramedashShutdownDurabilitySpec)

void FFramedashShutdownDurabilitySpec::Define()
{
	BeforeEach([this]()
	{
		UFramedashSettings* Settings = GetMutableDefault<UFramedashSettings>();
		bSavedAutoInitialize = Settings->bAutoInitialize;
		bSavedEnableOfflineQueue = Settings->bEnableOfflineQueue;
		bSavedCaptureCameraRotation = Settings->bCaptureCameraRotation;
		bSavedTrackDiskIo = Settings->bTrackDiskIo;

		// A detached NewObject subsystem never runs the collection auto-init, but pin
		// these off so no other path can perturb the test. Camera capture is disabled
		// because a detached subsystem has no PlayerController to sample -- the read is
		// pointless noise for a durability test.
		Settings->bAutoInitialize = false;
		Settings->bCaptureCameraRotation = false;
		Settings->bTrackDiskIo = false;

		ClearShutdownSpecQueueFiles();
	});

	AfterEach([this]()
	{
		ClearShutdownSpecQueueFiles();

		UFramedashSettings* Settings = GetMutableDefault<UFramedashSettings>();
		Settings->bAutoInitialize = bSavedAutoInitialize;
		Settings->bEnableOfflineQueue = bSavedEnableOfflineQueue;
		Settings->bCaptureCameraRotation = bSavedCaptureCameraRotation;
		Settings->bTrackDiskIo = bSavedTrackDiskIo;
	});

	Describe("with the offline queue enabled", [this]()
	{
		It("persists events still buffered at teardown", [this]()
		{
			GetMutableDefault<UFramedashSettings>()->bEnableOfflineQueue = true;

			UFramedashSubsystem* Subsystem = MakeSubsystem();
			// Root against GC for the duration of the test: an async transport callback
			// may still be queued after teardown and would otherwise reference a
			// collected subsystem (it is dropped via the transport's alive flag, but
			// rooting removes any doubt while the synchronous body runs).
			Subsystem->AddToRoot();

			// Loopback http passes the endpoint-security check; nothing is flushed in
			// this case, so no request is ever made.
			Subsystem->InitializeTelemetry(TEXT("dummy-key"), TEXT("http://127.0.0.1:1"), TEXT("test-build"), TEXT(""));
			// session_start is auto-tracked at init; add two more so the buffer holds
			// three unsent events at teardown (well under the 100-event flush trigger).
			Subsystem->Track(TEXT("buffered_event_a"));
			Subsystem->Track(TEXT("buffered_event_b"));
			Subsystem->Deinitialize();

			const TArray<FFramedashEvent> Persisted = ShutdownSpecQueue().Load();
			TestEqual(TEXT("buffered_event_a persisted"), CountEventsByName(Persisted, TEXT("buffered_event_a")), 1);
			TestEqual(TEXT("buffered_event_b persisted"), CountEventsByName(Persisted, TEXT("buffered_event_b")), 1);
			TestEqual(TEXT("session_start persisted"), CountEventsByName(Persisted, TEXT("session_start")), 1);

			Subsystem->RemoveFromRoot();
		});

		It("persists an in-flight batch that was flushed but never delivered", [this]()
		{
			GetMutableDefault<UFramedashSettings>()->bEnableOfflineQueue = true;

			UFramedashSubsystem* Subsystem = MakeSubsystem();
			Subsystem->AddToRoot();

			// Port 1 on loopback is unroutable, so the HTTP POST can never succeed. The
			// batch is recorded as in-flight synchronously inside Flush(), while the send
			// itself is dispatched to a background task plus a game-thread AsyncTask that
			// cannot run before this synchronous test body returns. At Deinitialize the
			// batch is therefore still open and must be drained by TakeUnpersistedEvents.
			Subsystem->InitializeTelemetry(TEXT("dummy-key"), TEXT("http://127.0.0.1:1"), TEXT("test-build"), TEXT(""));
			Subsystem->Track(TEXT("inflight_event"));
			Subsystem->Flush();
			Subsystem->Deinitialize();

			const TArray<FFramedashEvent> Persisted = ShutdownSpecQueue().Load();
			TestEqual(TEXT("inflight_event persisted"), CountEventsByName(Persisted, TEXT("inflight_event")), 1);
			TestEqual(TEXT("session_start persisted"), CountEventsByName(Persisted, TEXT("session_start")), 1);

			Subsystem->RemoveFromRoot();
		});

		It("does not duplicate restored events when shutdown happens before delivery", [this]()
		{
			GetMutableDefault<UFramedashSettings>()->bEnableOfflineQueue = true;

			TArray<FFramedashEvent> Seed;
			for (int32 Index = 0; Index < 3; ++Index)
			{
				FFramedashEvent Event;
				Event.EventName = TEXT("restored_event");
				Event.SessionId = TEXT("seed-session");
				Event.TimestampUs = 1000 + Index;
				Seed.Add(MoveTemp(Event));
			}
			TestTrue(TEXT("seed written to disk"), ShutdownSpecQueue().Save(Seed));

			UFramedashSubsystem* Subsystem = MakeSubsystem();
			Subsystem->AddToRoot();
			Subsystem->InitializeTelemetry(TEXT("dummy-key"), TEXT("http://127.0.0.1:1"), TEXT("test-build"), TEXT(""));
			TestTrue(TEXT("init with a seeded queue succeeded"), Subsystem->IsInitialized());

			// Tear down without flushing. Restored events remain durable in the original
			// queue file, so only the fresh session_start event should be appended.
			Subsystem->Deinitialize();

			const TArray<FFramedashEvent> Persisted = ShutdownSpecQueue().Load();
			TestEqual(TEXT("restored events remain single-copy"),
				CountEventsByName(Persisted, TEXT("restored_event")), 3);
			TestEqual(TEXT("session_start persisted"), CountEventsByName(Persisted, TEXT("session_start")), 1);

			Subsystem->RemoveFromRoot();
		});

		It("adopts the legacy unpartitioned queue once and keeps other partitions apart", [this]()
		{
			GetMutableDefault<UFramedashSettings>()->bEnableOfflineQueue = true;

			FFramedashEvent LegacyEvent;
			LegacyEvent.EventName = TEXT("legacy_event");
			LegacyEvent.SessionId = TEXT("legacy-session");
			FFilePersistence LegacyQueue(FFilePersistence::LegacyQueueFilePath());
			TestTrue(TEXT("legacy seed written"), LegacyQueue.Save({ LegacyEvent }));

			FFilePersistence OtherQueue(FFilePersistence::QueueFilePathFor(
				TEXT("http://127.0.0.1:1"), TEXT("other-key")));
			FFramedashEvent OtherEvent;
			OtherEvent.EventName = TEXT("other_partition_event");
			OtherEvent.SessionId = TEXT("other-session");
			TestTrue(TEXT("other partition seeded"), OtherQueue.Save({ OtherEvent }));

			UFramedashSubsystem* Subsystem = MakeSubsystem();
			Subsystem->AddToRoot();
			Subsystem->InitializeTelemetry(TEXT("dummy-key"), TEXT("http://127.0.0.1:1"), TEXT("test-build"), TEXT(""));
			Subsystem->Deinitialize();

			const TArray<FFramedashEvent> Persisted = ShutdownSpecQueue().Load();
			TestEqual(TEXT("legacy event adopted once"), CountEventsByName(Persisted, TEXT("legacy_event")), 1);
			TestEqual(TEXT("other partition not restored here"),
				CountEventsByName(Persisted, TEXT("other_partition_event")), 0);
			TestEqual(TEXT("legacy file removed"), LegacyQueue.Load().Num(), 0);
			TestEqual(TEXT("other partition untouched"), OtherQueue.Load().Num(), 1);

			OtherQueue.Clear();
			Subsystem->RemoveFromRoot();
		});

		It("leaves the legacy queue alone when the partition already exists", [this]()
		{
			GetMutableDefault<UFramedashSettings>()->bEnableOfflineQueue = true;

			FFilePersistence LegacyQueue(FFilePersistence::LegacyQueueFilePath());
			TestTrue(TEXT("legacy seeded"), LegacyQueue.Save({ MakeShutdownSpecEvent(TEXT("legacy_event")) }));
			TestTrue(TEXT("own queue seeded"), ShutdownSpecQueue().Save({ MakeShutdownSpecEvent(TEXT("own_event")) }));

			UFramedashSubsystem* Subsystem = MakeSubsystem();
			Subsystem->AddToRoot();
			Subsystem->InitializeTelemetry(TEXT("dummy-key"), TEXT("http://127.0.0.1:1"), TEXT("test-build"), TEXT(""));
			Subsystem->Deinitialize();

			const TArray<FFramedashEvent> Persisted = ShutdownSpecQueue().Load();
			TestEqual(TEXT("legacy event not merged"), CountEventsByName(Persisted, TEXT("legacy_event")), 0);
			TestEqual(TEXT("own event kept"), CountEventsByName(Persisted, TEXT("own_event")), 1);
			TestEqual(TEXT("legacy file untouched"), LegacyQueue.Load().Num(), 1);

			Subsystem->RemoveFromRoot();
		});

		It("re-clamps restored events and restores at most the queue cap", [this]()
		{
			TArray<FFramedashEvent> Written;
			for (int32 Index = 0; Index < FramedashConstants::MaxPersistedEvents + 5; ++Index)
			{
				FFramedashEvent& Event = Written.Add_GetRef(MakeShutdownSpecEvent(TEXT("restored_event")));
				Event.MapId = FString::ChrN(300, TEXT('m'));
				Event.Position = FVector(2.0e9, 0.0, 0.0);
				Event.Fps = 5000.0f;
				Event.FrameTimeMs = -1.0f;
				Event.MemoryUsedBytes = -5;
				Event.Attributes.Add(FString::ChrN(100, TEXT('k')), FString::ChrN(600, TEXT('v')));
				Event.Metrics.Add(FString::ChrN(100, TEXT('q')), 1.0);
			}
			TestTrue(TEXT("unclamped events written"), ShutdownSpecQueue().Save(Written));

			TArray<FFramedashEvent> Restored;
			TestTrue(TEXT("queue read"), ShutdownSpecQueue().TryLoad(Restored));
			TestEqual(TEXT("restored count capped"), Restored.Num(), FramedashConstants::MaxPersistedEvents);
			if (Restored.Num() > 0)
			{
				const FFramedashEvent& Event = Restored[0];
				TestEqual(TEXT("map id clamped"), Event.MapId.Len(), FramedashConstants::MaxMapIdLength);
				TestEqual(TEXT("position clamped"), Event.Position.X, 1.0e9);
				TestEqual(TEXT("fps clamped"), Event.Fps, 1000.0f);
				TestEqual(TEXT("frame time clamped"), Event.FrameTimeMs, 0.0f);
				TestEqual(TEXT("memory clamped"), Event.MemoryUsedBytes, static_cast<int64>(0));
				TestEqual(TEXT("one attribute kept"), Event.Attributes.Num(), 1);
				for (const auto& Pair : Event.Attributes)
				{
					TestEqual(TEXT("attribute key clamped"), Pair.Key.Len(), FramedashConstants::MaxAttributeKeyLength);
					TestEqual(TEXT("attribute value clamped"), Pair.Value.Len(), FramedashConstants::MaxAttributeValueLength);
				}
				for (const auto& Pair : Event.Metrics)
				{
					TestEqual(TEXT("metric key clamped"), Pair.Key.Len(), FramedashConstants::MaxMetricKeyLength);
				}
			}
		});

		It("runs a second instance on the same partition without offline persistence", [this]()
		{
			GetMutableDefault<UFramedashSettings>()->bEnableOfflineQueue = true;

			UFramedashSubsystem* Owner = MakeSubsystem();
			Owner->AddToRoot();
			Owner->InitializeTelemetry(TEXT("dummy-key"), TEXT("http://127.0.0.1:1"), TEXT("test-build"), TEXT(""));

			UFramedashSubsystem* Second = MakeSubsystem();
			Second->AddToRoot();
			Second->InitializeTelemetry(TEXT("dummy-key"), TEXT("http://127.0.0.1:1"), TEXT("test-build"), TEXT(""));
			Second->Track(TEXT("second_instance_event"));
			Second->Deinitialize();

			TestEqual(TEXT("second instance persisted nothing"),
				CountEventsByName(ShutdownSpecQueue().Load(), TEXT("second_instance_event")), 0);

			Owner->Track(TEXT("owner_event"));
			Owner->Deinitialize();
			TestEqual(TEXT("owner still persists"),
				CountEventsByName(ShutdownSpecQueue().Load(), TEXT("owner_event")), 1);

			Second->RemoveFromRoot();
			Owner->RemoveFromRoot();
		});
	});

	Describe("with the offline queue disabled", [this]()
	{
		It("drops buffered events at teardown without crashing", [this]()
		{
			GetMutableDefault<UFramedashSettings>()->bEnableOfflineQueue = false;

			UFramedashSubsystem* Subsystem = MakeSubsystem();
			Subsystem->AddToRoot();
			Subsystem->InitializeTelemetry(TEXT("dummy-key"), TEXT("http://127.0.0.1:1"), TEXT("test-build"), TEXT(""));
			Subsystem->Track(TEXT("dropped_event"));
			// Fail-safe contract: teardown must not throw or crash even though the queue
			// is disabled -- the events are simply dropped.
			Subsystem->Deinitialize();

			TestFalse(TEXT("subsystem is no longer initialized"), Subsystem->IsInitialized());
			const TArray<FFramedashEvent> Persisted = ShutdownSpecQueue().Load();
			TestEqual(TEXT("nothing persisted when the offline queue is disabled"), Persisted.Num(), 0);

			Subsystem->RemoveFromRoot();
		});
	});
}

#endif
