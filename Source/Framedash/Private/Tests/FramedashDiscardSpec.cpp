// Copyright 2026 Crane Valley. All Rights Reserved.

#include "CoreMinimal.h"

// Same opt-in gate as FramedashShutdownSpec.cpp: this spec deletes the project's offline queue.
#if WITH_DEV_AUTOMATION_TESTS && FRAMEDASH_WITH_AUTOMATION_SPECS

#include "Misc/AutomationTest.h"
#include "Async/Async.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UObject/UObjectGlobals.h"

#include "FramedashIoStats.h"
#include "FramedashPersistenceProvider.h"
#include "FramedashSettings.h"
#include "FramedashSubsystem.h"
#include "FramedashTypes.h"

#if FRAMEDASH_WITH_DIRECT_SOCKET_TLS
#include "FramedashDirectSocketSender.h"
#include "IPAddress.h"
#include "SocketSubsystem.h"
#include "Sockets.h"
#endif

#include <atomic>

namespace
{
	const TCHAR* const DiscardSpecEndpoint = TEXT("http://127.0.0.1:1");
	const TCHAR* const DiscardSpecKey = TEXT("dummy-key");

	FString DiscardSpecQueuePath()
	{
		return FFilePersistence::QueueFilePathFor(DiscardSpecEndpoint, DiscardSpecKey);
	}

	FString OtherPartitionPath()
	{
		return FFilePersistence::QueueFilePathFor(DiscardSpecEndpoint, TEXT("other-key"));
	}

	FString BuiltInEndpointQueuePath()
	{
		return FFilePersistence::QueueFilePathFor(TEXT("https://ingest.framedash.dev/v1/events"), DiscardSpecKey);
	}

	FFramedashEvent MakeDiscardSpecEvent(const TCHAR* Name)
	{
		FFramedashEvent Event;
		Event.EventName = Name;
		Event.SessionId = TEXT("spec-session");
		return Event;
	}

	bool SeedQueue(const FString& Path, const TCHAR* EventName)
	{
		return FFilePersistence(Path).Save({ MakeDiscardSpecEvent(EventName) });
	}

	int32 CountByName(const TArray<FFramedashEvent>& Events, const TCHAR* Name)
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

	void DeleteDiscardSpecFiles()
	{
		IFileManager& FileManager = IFileManager::Get();
		const FString Directory = FPaths::GetPath(DiscardSpecQueuePath());
		for (const auto& Path : { DiscardSpecQueuePath(), OtherPartitionPath(), BuiltInEndpointQueuePath(),
			FFilePersistence::LegacyQueueFilePath() })
		{
			TArray<FString> Temps;
			FileManager.FindFiles(Temps, *(Path + TEXT(".*.tmp")), true, false);
			for (const auto& Temp : Temps)
			{
				FileManager.Delete(*FPaths::Combine(Directory, Temp), false, true, true);
			}
			FileManager.Delete(*Path, false, true, true);
		}
	}
}

BEGIN_DEFINE_SPEC(FFramedashDiscardSpec, "Framedash.Shutdown.Discard",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool bSavedAutoInitialize = false;
	bool bSavedEnableOfflineQueue = true;
	bool bSavedCaptureCameraRotation = true;
	bool bSavedTrackDiskIo = false;

	UFramedashSubsystem* MakeSubsystem()
	{
		UGameInstance* Owner = NewObject<UGameInstance>(GEngine);
		UFramedashSubsystem* Subsystem = NewObject<UFramedashSubsystem>(Owner);
		Subsystem->AddToRoot();
		return Subsystem;
	}

	void Initialize(UFramedashSubsystem* Subsystem)
	{
		Subsystem->InitializeTelemetry(DiscardSpecKey, DiscardSpecEndpoint, TEXT("test-build"), TEXT(""));
	}

END_DEFINE_SPEC(FFramedashDiscardSpec)

void FFramedashDiscardSpec::Define()
{
	BeforeEach([this]()
	{
		UFramedashSettings* Settings = GetMutableDefault<UFramedashSettings>();
		bSavedAutoInitialize = Settings->bAutoInitialize;
		bSavedEnableOfflineQueue = Settings->bEnableOfflineQueue;
		bSavedCaptureCameraRotation = Settings->bCaptureCameraRotation;
		bSavedTrackDiskIo = Settings->bTrackDiskIo;
		Settings->bAutoInitialize = false;
		Settings->bEnableOfflineQueue = true;
		Settings->bCaptureCameraRotation = false;
		Settings->bTrackDiskIo = false;
		DeleteDiscardSpecFiles();
	});

	AfterEach([this]()
	{
		DeleteDiscardSpecFiles();
		UFramedashSettings* Settings = GetMutableDefault<UFramedashSettings>();
		Settings->bAutoInitialize = bSavedAutoInitialize;
		Settings->bEnableOfflineQueue = bSavedEnableOfflineQueue;
		Settings->bCaptureCameraRotation = bSavedCaptureCameraRotation;
		Settings->bTrackDiskIo = bSavedTrackDiskIo;
	});

	Describe("ShutdownAndDiscardTelemetry", [this]()
	{
		It("deletes the partition, its temps and the legacy queue, and persists nothing", [this]()
		{
			IFileManager& FileManager = IFileManager::Get();
			TestTrue(TEXT("own queue seeded"), SeedQueue(DiscardSpecQueuePath(), TEXT("seeded_event")));
			TestTrue(TEXT("legacy queue seeded"), SeedQueue(FFilePersistence::LegacyQueueFilePath(), TEXT("legacy_event")));
			TestTrue(TEXT("other partition seeded"), SeedQueue(OtherPartitionPath(), TEXT("other_event")));

			UFramedashSubsystem* Subsystem = MakeSubsystem();
			Initialize(Subsystem);
			Subsystem->Track(TEXT("in_flight_event"));
			Subsystem->Flush();
			Subsystem->Track(TEXT("buffered_event"));

			const FString PartitionTemp = DiscardSpecQueuePath() + TEXT(".4242-1.tmp");
			const FString LegacyTemp = FFilePersistence::LegacyQueueFilePath() + TEXT(".4242.tmp");
			TestTrue(TEXT("partition temp written"), FFileHelper::SaveStringToFile(TEXT("{}"), *PartitionTemp));
			TestTrue(TEXT("legacy temp written"), FFileHelper::SaveStringToFile(TEXT("{}"), *LegacyTemp));

			TestTrue(TEXT("discard confirmed the delete"), Subsystem->ShutdownAndDiscardTelemetry());
			TestFalse(TEXT("not initialized after the discard"), Subsystem->IsInitialized());
			TestFalse(TEXT("own queue deleted"), FileManager.FileExists(*DiscardSpecQueuePath()));
			TestFalse(TEXT("partition temp deleted"), FileManager.FileExists(*PartitionTemp));
			TestFalse(TEXT("legacy queue deleted"), FileManager.FileExists(*FFilePersistence::LegacyQueueFilePath()));
			TestFalse(TEXT("legacy temp deleted"), FileManager.FileExists(*LegacyTemp));
			TestEqual(TEXT("other partition untouched"), FFilePersistence(OtherPartitionPath()).Load().Num(), 1);

			FFilePersistence Reclaimed(DiscardSpecQueuePath());
			TestTrue(TEXT("writer claim released"), Reclaimed.AcquireWriterLock());

			Subsystem->Deinitialize();
			TestFalse(TEXT("teardown after the discard persists nothing"), FileManager.FileExists(*DiscardSpecQueuePath()));
			Subsystem->RemoveFromRoot();
		});

		It("deletes a stored queue when the session ran without the offline queue", [this]()
		{
			GetMutableDefault<UFramedashSettings>()->bEnableOfflineQueue = false;
			TestTrue(TEXT("leftover queue seeded"), SeedQueue(DiscardSpecQueuePath(), TEXT("leftover_event")));

			UFramedashSubsystem* Subsystem = MakeSubsystem();
			Initialize(Subsystem);
			Subsystem->Track(TEXT("buffered_event"));

			TestTrue(TEXT("discard confirmed the delete"), Subsystem->ShutdownAndDiscardTelemetry());
			TestFalse(TEXT("leftover queue deleted"), IFileManager::Get().FileExists(*DiscardSpecQueuePath()));

			Subsystem->Deinitialize();
			Subsystem->RemoveFromRoot();
		});

		It("returns false and keeps the queue while another instance holds its claim", [this]()
		{
			TestTrue(TEXT("queue seeded"), SeedQueue(DiscardSpecQueuePath(), TEXT("seeded_event")));

			UFramedashSubsystem* Owner = MakeSubsystem();
			Initialize(Owner);
			UFramedashSubsystem* Second = MakeSubsystem();
			Initialize(Second);

			TestFalse(TEXT("discard without the claim reports failure"), Second->ShutdownAndDiscardTelemetry());
			TestFalse(TEXT("second instance still shut down"), Second->IsInitialized());
			TestEqual(TEXT("queue kept"), CountByName(FFilePersistence(DiscardSpecQueuePath()).Load(), TEXT("seeded_event")), 1);

			Second->Deinitialize();
			Owner->Deinitialize();
			Second->RemoveFromRoot();
			Owner->RemoveFromRoot();
		});

		It("is refused when not initialized or off the game thread", [this]()
		{
			UFramedashSubsystem* Subsystem = MakeSubsystem();
			TestFalse(TEXT("refused before initialization"), Subsystem->ShutdownAndDiscardTelemetry());

			Initialize(Subsystem);
			const bool bOffThread = Async(EAsyncExecution::Thread, [Subsystem]()
			{
				return Subsystem->ShutdownAndDiscardTelemetry();
			}).Get();
			TestFalse(TEXT("refused off the game thread"), bOffThread);
			TestTrue(TEXT("still initialized after the refusal"), Subsystem->IsInitialized());

			TestTrue(TEXT("discard on the game thread"), Subsystem->ShutdownAndDiscardTelemetry());
			TestFalse(TEXT("refused a second time"), Subsystem->ShutdownAndDiscardTelemetry());

			Subsystem->Deinitialize();
			Subsystem->RemoveFromRoot();
		});

		It("releases the session components and initializes again", [this]()
		{
			UFramedashSubsystem* Subsystem = MakeSubsystem();
			Initialize(Subsystem);
			Subsystem->SetPlayerId(TEXT("discarded-player"));
			Subsystem->Track(TEXT("discarded_event"));

			TestTrue(TEXT("discard"), Subsystem->ShutdownAndDiscardTelemetry());
			TestFalse(TEXT("session components released"), Subsystem->HasSessionComponentsForTesting());
			TestTrue(TEXT("no session id"), Subsystem->GetSessionId().IsEmpty());

			Initialize(Subsystem);
			TestTrue(TEXT("reinitialized"), Subsystem->IsInitialized());
			TestTrue(TEXT("session components recreated"), Subsystem->HasSessionComponentsForTesting());
			TestFalse(TEXT("new session id"), Subsystem->GetSessionId().IsEmpty());
			Subsystem->Track(TEXT("next_session_event"));
			Subsystem->Deinitialize();

			const TArray<FFramedashEvent> Persisted = FFilePersistence(DiscardSpecQueuePath()).Load();
			TestEqual(TEXT("next session persisted at teardown"), CountByName(Persisted, TEXT("next_session_event")), 1);
			TestEqual(TEXT("discarded event not persisted"), CountByName(Persisted, TEXT("discarded_event")), 0);
			for (const auto& Event : Persisted)
			{
				TestNotEqual(TEXT("old player id not carried over"), Event.PlayerId, FString(TEXT("discarded-player")));
			}
			Subsystem->RemoveFromRoot();
		});

		It("leaves disk-IO metering balanced across a discard and a reinitialization", [this]()
		{
			const FString ProbePath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Framedash"), TEXT("discard-spec-io-probe.txt"));
			TestTrue(TEXT("probe written"), FFileHelper::SaveStringToFile(FString::ChrN(4096, TEXT('x')), *ProbePath));
			auto CountProbeReadOps = [&ProbePath]()
			{
				const Framedash::FIoSnapshot Before = Framedash::GlobalIoStats().ReadCumulative();
				FString Contents;
				FFileHelper::LoadFileToString(Contents, *ProbePath);
				return Framedash::GlobalIoStats().ReadCumulative().ReadOps - Before.ReadOps;
			};

			GetMutableDefault<UFramedashSettings>()->bTrackDiskIo = true;
			UFramedashSubsystem* Subsystem = MakeSubsystem();
			Initialize(Subsystem);
			TestTrue(TEXT("discard"), Subsystem->ShutdownAndDiscardTelemetry());
			Initialize(Subsystem);
			TestTrue(TEXT("reinitialized"), Subsystem->IsInitialized());
			TestTrue(TEXT("the reinitialized session meters reads"), CountProbeReadOps() > 0);
			Subsystem->Deinitialize();
			Subsystem->RemoveFromRoot();
			GetMutableDefault<UFramedashSettings>()->bTrackDiskIo = false;

			TestEqual(TEXT("metering stopped once the last session ended"), CountProbeReadOps(), static_cast<int64_t>(0));
			IFileManager::Get().Delete(*ProbePath, false, true, true);
		});

		It("does not stamp the next session_start with the discarded session's camera", [this]()
		{
			GetMutableDefault<UFramedashSettings>()->bCaptureCameraRotation = true;
			UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
			GameInstance->AddToRoot();
			GameInstance->InitializeStandalone();
			UWorld* World = GameInstance->GetWorld();
			UFramedashSubsystem* Subsystem = GameInstance->GetSubsystem<UFramedashSubsystem>();
			APlayerController* Controller = World ? World->SpawnActor<APlayerController>() : nullptr;
			// The standalone dummy world never initializes its actors for play, so the spawn skips the
			// PostInitializeComponents that registers the controller and spawns its camera manager.
			if (Controller != nullptr && World->GetFirstPlayerController() != Controller)
			{
				World->AddController(Controller);
			}
			if (Controller != nullptr && Controller->PlayerCameraManager == nullptr)
			{
				Controller->SpawnPlayerCameraManager();
			}
			if (!TestNotNull(TEXT("subsystem"), Subsystem) || !TestNotNull(TEXT("player controller"), Controller)
				|| !TestNotNull(TEXT("camera manager"), Controller->PlayerCameraManager.Get()))
			{
				GameInstance->Shutdown();
				GameInstance->RemoveFromRoot();
				return;
			}
			FMinimalViewInfo View;
			View.Rotation = FRotator(20.0, 45.0, 0.0);
			Controller->PlayerCameraManager->SetCameraCachePOV(View);

			Initialize(Subsystem);
			Subsystem->Tick(0.0f);
			TestTrue(TEXT("camera sampled before the discard"), Subsystem->HasCachedCameraForTesting());
			TestTrue(TEXT("discard"), Subsystem->ShutdownAndDiscardTelemetry());
			TestFalse(TEXT("camera cache cleared"), Subsystem->HasCachedCameraForTesting());
			Initialize(Subsystem);
			GameInstance->Shutdown();

			const TArray<FFramedashEvent> Persisted = FFilePersistence(DiscardSpecQueuePath()).Load();
			TestEqual(TEXT("one session_start persisted"), CountByName(Persisted, TEXT("session_start")), 1);
			for (const auto& Event : Persisted)
			{
				TestFalse(TEXT("no camera yaw carried over"), Event.CameraYaw.IsSet());
				TestFalse(TEXT("no camera pitch carried over"), Event.CameraPitch.IsSet());
			}

			GEngine->DestroyWorldContext(World);
			World->DestroyWorld(false);
			GameInstance->RemoveFromRoot();
		});
	});

	Describe("DeleteOfflineQueue", [this]()
	{
		It("is refused while initialized and deletes the queue afterwards", [this]()
		{
			UFramedashSubsystem* Subsystem = MakeSubsystem();
			Initialize(Subsystem);
			TestTrue(TEXT("queue seeded"), SeedQueue(OtherPartitionPath(), TEXT("other_event")));
			TestFalse(TEXT("refused while initialized"), Subsystem->DeleteOfflineQueue(TEXT("other-key"), DiscardSpecEndpoint));
			TestTrue(TEXT("queue kept"), IFileManager::Get().FileExists(*OtherPartitionPath()));

			TestTrue(TEXT("discard"), Subsystem->ShutdownAndDiscardTelemetry());
			TestTrue(TEXT("own queue seeded again"), SeedQueue(DiscardSpecQueuePath(), TEXT("seeded_event")));
			TestTrue(TEXT("deleted once not initialized"), Subsystem->DeleteOfflineQueue(DiscardSpecKey, DiscardSpecEndpoint));
			TestFalse(TEXT("own queue gone"), IFileManager::Get().FileExists(*DiscardSpecQueuePath()));
			TestTrue(TEXT("other partition deleted on request"), Subsystem->DeleteOfflineQueue(TEXT("other-key"), DiscardSpecEndpoint));
			TestFalse(TEXT("other partition gone"), IFileManager::Get().FileExists(*OtherPartitionPath()));

			Subsystem->Deinitialize();
			Subsystem->RemoveFromRoot();
		});

		It("uses the built-in endpoint for an empty endpoint and refuses an empty key", [this]()
		{
			TestTrue(TEXT("queue seeded"), SeedQueue(BuiltInEndpointQueuePath(), TEXT("seeded_event")));
			UFramedashSubsystem* Subsystem = MakeSubsystem();

			TestFalse(TEXT("empty key refused"), Subsystem->DeleteOfflineQueue(TEXT(""), TEXT("")));
			TestTrue(TEXT("queue kept after the refusal"), IFileManager::Get().FileExists(*BuiltInEndpointQueuePath()));
			TestTrue(TEXT("deleted"), Subsystem->DeleteOfflineQueue(DiscardSpecKey, TEXT("")));
			TestFalse(TEXT("queue gone"), IFileManager::Get().FileExists(*BuiltInEndpointQueuePath()));

			Subsystem->RemoveFromRoot();
		});

		It("returns false and keeps the queue while another instance holds its claim", [this]()
		{
			TestTrue(TEXT("queue seeded"), SeedQueue(DiscardSpecQueuePath(), TEXT("seeded_event")));
			UFramedashSubsystem* Owner = MakeSubsystem();
			Initialize(Owner);
			UFramedashSubsystem* Other = MakeSubsystem();

			TestFalse(TEXT("refused without the claim"), Other->DeleteOfflineQueue(DiscardSpecKey, DiscardSpecEndpoint));
			TestEqual(TEXT("queue kept"), CountByName(FFilePersistence(DiscardSpecQueuePath()).Load(), TEXT("seeded_event")), 1);

			Owner->Deinitialize();
			Owner->RemoveFromRoot();
			Other->RemoveFromRoot();
		});
	});

#if FRAMEDASH_WITH_DIRECT_SOCKET_TLS
	Describe("the direct-socket fallback", [this]()
	{
		It("does not connect once the transport is discarded", [this]()
		{
			ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
			if (!TestNotNull(TEXT("socket subsystem"), Sockets))
			{
				return;
			}
			TSharedRef<FInternetAddr> Bound = Sockets->CreateInternetAddr();
			bool bValidIp = false;
			Bound->SetIp(TEXT("127.0.0.1"), bValidIp);
			Bound->SetPort(0);
			FSocket* Listener = Sockets->CreateSocket(NAME_Stream, TEXT("FramedashDiscardSpecListener"), false);
			if (!TestNotNull(TEXT("listener"), Listener))
			{
				return;
			}
			const bool bListening = Listener->Bind(*Bound) && Listener->Listen(1);
			TestTrue(TEXT("listening"), bListening);
			Listener->GetAddress(*Bound);

			Framedash::FAddressPlan Plan;
			Plan.Attempts.push_back({ Framedash::EIpFamily::IPv4, "127.0.0.1" });
			Plan.HostHeader = "localhost";
			Plan.CommonName = "localhost";
			Plan.RequestTarget = "/v1/events";
			Plan.Port = Bound->GetPort();
			const FramedashDirectSocket::FTlsClientContext NoTls(nullptr);
			const std::atomic<bool> bDiscarded{true};
			const int32 Status = FramedashDirectSocket::PostBlocking(
				Plan, 0, "POST /v1/events HTTP/1.1\r\n\r\n", TArray<uint8>(), 1.0, NoTls, bDiscarded);

			bool bPending = false;
			TestTrue(TEXT("pending-connection query succeeded"), Listener->HasPendingConnection(bPending));
			TestEqual(TEXT("no status"), Status, 0);
			TestFalse(TEXT("no connection attempted"), bPending);

			Listener->Close();
			Sockets->DestroySocket(Listener);
		});
	});
#endif
}

#endif
