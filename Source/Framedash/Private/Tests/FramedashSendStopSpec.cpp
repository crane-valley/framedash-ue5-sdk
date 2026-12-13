// Copyright 2026 Crane Valley. All Rights Reserved.

#include "CoreMinimal.h"

// Same opt-in gate as FramedashShutdownSpec.cpp; the Sockets dependency exists only with the
// direct-socket fallback.
#if WITH_DEV_AUTOMATION_TESTS && FRAMEDASH_WITH_AUTOMATION_SPECS && FRAMEDASH_WITH_DIRECT_SOCKET_TLS

#include "Misc/AutomationTest.h"
#include "Async/Async.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "IPAddress.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Paths.h"
#include "SocketSubsystem.h"
#include "Sockets.h"
#include "UObject/UObjectGlobals.h"

#include "FramedashPersistenceProvider.h"
#include "FramedashSettings.h"
#include "FramedashSubsystem.h"
#include "FramedashTypes.h"

#include <atomic>

namespace
{
	const TCHAR* const SendStopSpecKey = TEXT("send-stop-spec-key");
	constexpr int32 HoldRequest = 0;

	const TCHAR* ReasonPhrase(int32 Status)
	{
		switch (Status)
		{
		case 202: return TEXT("Accepted");
		case 404: return TEXT("Not Found");
		case 413: return TEXT("Content Too Large");
		case 503: return TEXT("Service Unavailable");
		default: return TEXT("Status");
		}
	}

	int32 FindHeaderEnd(const TArray<uint8>& Data)
	{
		for (int32 Index = 0; Index + 3 < Data.Num(); ++Index)
		{
			if (Data[Index] == '\r' && Data[Index + 1] == '\n' && Data[Index + 2] == '\r' && Data[Index + 3] == '\n')
			{
				return Index;
			}
		}
		return INDEX_NONE;
	}

	bool EndsWithLastChunk(const TArray<uint8>& Data, int32 BodyStart)
	{
		static const uint8 LastChunk[] = { '0', '\r', '\n', '\r', '\n' };
		const int32 Length = static_cast<int32>(sizeof(LastChunk));
		if (Data.Num() - BodyStart < Length)
		{
			return false;
		}
		return FMemory::Memcmp(Data.GetData() + Data.Num() - Length, LastChunk, Length) == 0;
	}

	class FLoopbackIngest
	{
	public:
		explicit FLoopbackIngest(TArray<int32> InReplies)
			: Replies(MoveTemp(InReplies))
		{
		}

		~FLoopbackIngest()
		{
			Stop();
		}

		bool Start()
		{
			Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
			if (Sockets == nullptr)
			{
				return false;
			}
			TSharedRef<FInternetAddr> Address = Sockets->CreateInternetAddr();
			bool bValidIp = false;
			Address->SetIp(TEXT("127.0.0.1"), bValidIp);
			Address->SetPort(0);
			Listener = Sockets->CreateSocket(NAME_Stream, TEXT("FramedashSendStopSpecListener"), false);
			// A full queue splits into 16 concurrent requests before the listener thread gets to accept them.
			if (Listener == nullptr || !bValidIp || !Listener->Bind(*Address) || !Listener->Listen(32))
			{
				return false;
			}
			Listener->GetAddress(*Address);
			Port = Address->GetPort();
			Worker = Async(EAsyncExecution::Thread, [this]() { Run(); });
			return true;
		}

		void Stop()
		{
			bStop.store(true);
			if (Worker.IsValid())
			{
				Worker.Wait();
				Worker = TFuture<void>();
			}
			if (Listener != nullptr)
			{
				Listener->Close();
				Sockets->DestroySocket(Listener);
				Listener = nullptr;
			}
		}

		FString Endpoint() const
		{
			return FString::Printf(TEXT("http://127.0.0.1:%d/v1/events"), Port);
		}

		int32 PostCount() const
		{
			return Posts.load();
		}

		int32 HeldCount() const
		{
			return Holding.load();
		}

		int32 HeldClosedByClientCount() const
		{
			return HeldClosed.load();
		}

		TArray<uint8> Body(int32 Index) const
		{
			FScopeLock Lock(&BodiesCS);
			return Bodies.IsValidIndex(Index) ? Bodies[Index] : TArray<uint8>();
		}

	private:
		void Run()
		{
			while (!bStop.load())
			{
				PollHeld();
				bool bPending = false;
				if (!Listener->WaitForPendingConnection(bPending, FTimespan::FromMilliseconds(20)))
				{
					FPlatformProcess::Sleep(0.01f);
					continue;
				}
				if (!bPending)
				{
					continue;
				}
				if (FSocket* Client = Listener->Accept(TEXT("FramedashSendStopSpecClient")))
				{
					Serve(Client);
				}
			}
			for (int32 Index = 0; Index < Held.Num(); ++Index)
			{
				Close(Held[Index]);
			}
			Held.Reset();
		}

		// A held request whose client went away reads as closed; that is the cancellation signal.
		void PollHeld()
		{
			for (int32 Index = Held.Num() - 1; Index >= 0; --Index)
			{
				uint8 Byte = 0;
				int32 Read = 0;
				if (!Held[Index]->Recv(&Byte, 1, Read, ESocketReceiveFlags::Peek))
				{
					HeldClosed.fetch_add(1);
					Close(Held[Index]);
					Held.RemoveAt(Index);
				}
			}
		}

		void Serve(FSocket* Client)
		{
			TArray<uint8> Data;
			int32 BodyStart = INDEX_NONE;
			int64 ContentLength = 0;
			bool bChunked = false;
			bool bPost = false;
			bool bComplete = false;
			const double Deadline = FPlatformTime::Seconds() + 5.0;
			while (!bComplete && !bStop.load() && FPlatformTime::Seconds() < Deadline)
			{
				if (Client->Wait(ESocketWaitConditions::WaitForRead, FTimespan::FromMilliseconds(20)))
				{
					uint8 Buffer[4096];
					int32 Read = 0;
					if (!Client->Recv(Buffer, static_cast<int32>(sizeof(Buffer)), Read))
					{
						break;
					}
					Data.Append(Buffer, Read);
				}
				if (BodyStart == INDEX_NONE)
				{
					const int32 HeaderEnd = FindHeaderEnd(Data);
					if (HeaderEnd == INDEX_NONE)
					{
						continue;
					}
					BodyStart = HeaderEnd + 4;
					const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Data.GetData()), HeaderEnd);
					const FString Head = FString(Converted.Length(), Converted.Get()).ToLower();
					bPost = Head.StartsWith(TEXT("post "));
					bChunked = Head.Contains(TEXT("\r\ntransfer-encoding: chunked"));
					const FString LengthHeader = TEXT("\r\ncontent-length:");
					const int32 LengthAt = Head.Find(LengthHeader);
					if (LengthAt != INDEX_NONE)
					{
						ContentLength = FCString::Atoi64(*Head.Mid(LengthAt + LengthHeader.Len()).TrimStart());
					}
					if (Head.Contains(TEXT("\r\nexpect: 100-continue")))
					{
						SendText(Client, TEXT("HTTP/1.1 100 Continue\r\n\r\n"));
					}
				}
				bComplete = bChunked ? EndsWithLastChunk(Data, BodyStart) : Data.Num() - BodyStart >= ContentLength;
			}
			if (!bComplete)
			{
				Close(Client);
				return;
			}
			if (!bPost)
			{
				Respond(Client, 404);
				return;
			}

			int32 Index = 0;
			{
				FScopeLock Lock(&BodiesCS);
				Index = Bodies.Emplace(Data.GetData() + BodyStart, Data.Num() - BodyStart);
			}
			Posts.store(Index + 1);
			const int32 Reply = Replies.IsValidIndex(Index) ? Replies[Index] : 202;
			if (Reply == HoldRequest)
			{
				Client->SetNonBlocking(true);
				Held.Add(Client);
				Holding.fetch_add(1);
				return;
			}
			Respond(Client, Reply);
		}

		void Respond(FSocket* Client, int32 Status)
		{
			SendText(Client, *FString::Printf(
				TEXT("HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}"),
				Status, ReasonPhrase(Status)));
			Client->Shutdown(ESocketShutdownMode::Write);
			Close(Client);
		}

		static void SendText(FSocket* Client, const TCHAR* Text)
		{
			const FTCHARToUTF8 Utf8(Text);
			int32 Sent = 0;
			Client->Send(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length(), Sent);
		}

		void Close(FSocket* Client)
		{
			Client->Close();
			Sockets->DestroySocket(Client);
		}

		TArray<int32> Replies;
		ISocketSubsystem* Sockets = nullptr;
		FSocket* Listener = nullptr;
		int32 Port = 0;
		TFuture<void> Worker;
		std::atomic<bool> bStop{false};
		std::atomic<int32> Posts{0};
		std::atomic<int32> Holding{0};
		std::atomic<int32> HeldClosed{0};
		TArray<FSocket*> Held;
		mutable FCriticalSection BodiesCS;
		TArray<TArray<uint8>> Bodies;
	};

	FString SendStopQueuePath(const FString& Endpoint)
	{
		return FFilePersistence::QueueFilePathFor(Endpoint, SendStopSpecKey);
	}

	TArray<FFramedashEvent> LoadSendStopQueue(const FString& Endpoint)
	{
		return FFilePersistence(SendStopQueuePath(Endpoint)).Load();
	}

	int32 CountNamed(const TArray<FFramedashEvent>& Events, const TCHAR* Name)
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

	void DeleteSendStopFiles(const FString& Endpoint)
	{
		IFileManager& FileManager = IFileManager::Get();
		const FString QueuePath = SendStopQueuePath(Endpoint);
		TArray<FString> Temps;
		FileManager.FindFiles(Temps, *(QueuePath + TEXT(".*.tmp")), true, false);
		for (const auto& Temp : Temps)
		{
			FileManager.Delete(*FPaths::Combine(FPaths::GetPath(QueuePath), Temp), false, true, true);
		}
		FileManager.Delete(*QueuePath, false, true, true);
		FileManager.Delete(*(QueuePath + TEXT(".lock")), false, true, true);
	}

	// Automation tests run from the engine loop, outside FTSTicker::Tick, so ticking the core ticker
	// here is not re-entrant and advances the retry backoff in ticker time.
	void Pump(UFramedashSubsystem* Subsystem, float TickerSeconds)
	{
		FTSTicker::GetCoreTicker().Tick(TickerSeconds);
		if (Subsystem != nullptr && Subsystem->IsInitialized())
		{
			Subsystem->Tick(0.0f);
		}
		FPlatformProcess::Sleep(0.005f);
	}

	template <typename TCondition>
	bool PumpUntil(UFramedashSubsystem* Subsystem, TCondition&& Condition, double TimeoutSeconds)
	{
		const double Deadline = FPlatformTime::Seconds() + TimeoutSeconds;
		while (!Condition())
		{
			if (FPlatformTime::Seconds() >= Deadline)
			{
				return false;
			}
			Pump(Subsystem, 0.01f);
		}
		return true;
	}

	// Several seconds of ticker time, well past the 1 s first backoff, and enough wall time for a
	// retried request to reach the listener.
	void PumpPastBackoff(UFramedashSubsystem* Subsystem)
	{
		const double End = FPlatformTime::Seconds() + 2.0;
		while (FPlatformTime::Seconds() < End)
		{
			Pump(Subsystem, 0.1f);
		}
	}

	// The SDK binds the same handler to will-deactivate, but that one also stops editor services
	// such as UdpMessaging.
	void BackgroundAndResume()
	{
		FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Broadcast();
		FCoreDelegates::ApplicationHasEnteredForegroundDelegate.Broadcast();
	}
}

BEGIN_DEFINE_SPEC(FFramedashSendStopSpec, "Framedash.SendStop",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

	bool bSavedAutoInitialize = false;
	bool bSavedEnableOfflineQueue = true;
	bool bSavedCaptureCameraRotation = true;
	bool bSavedTrackDiskIo = false;

	TUniquePtr<FLoopbackIngest> Ingest;
	FString Endpoint;
	UGameInstance* GameInstance = nullptr;
	UWorld* World = nullptr;
	bool bGameInstanceShutDown = false;

	bool StartIngest(TArray<int32> Replies)
	{
		Ingest = MakeUnique<FLoopbackIngest>(MoveTemp(Replies));
		if (!Ingest->Start())
		{
			return false;
		}
		Endpoint = Ingest->Endpoint();
		DeleteSendStopFiles(Endpoint);
		return true;
	}

	// Built through a GameInstance so the subsystem collection binds the lifecycle delegates.
	UFramedashSubsystem* StartSession()
	{
		GameInstance = NewObject<UGameInstance>(GEngine);
		GameInstance->AddToRoot();
		GameInstance->InitializeStandalone();
		bGameInstanceShutDown = false;
		World = GameInstance->GetWorld();
		UFramedashSubsystem* Subsystem = GameInstance->GetSubsystem<UFramedashSubsystem>();
		if (Subsystem != nullptr)
		{
			Subsystem->InitializeTelemetry(SendStopSpecKey, Endpoint, TEXT("test-build"), TEXT(""));
		}
		return Subsystem;
	}

	void ShutdownSession()
	{
		if (GameInstance != nullptr && !bGameInstanceShutDown)
		{
			GameInstance->Shutdown();
			bGameInstanceShutDown = true;
		}
	}

	void DestroySession()
	{
		ShutdownSession();
		if (World != nullptr)
		{
			GEngine->DestroyWorldContext(World);
			World->DestroyWorld(false);
			World = nullptr;
		}
		if (GameInstance != nullptr)
		{
			GameInstance->RemoveFromRoot();
			GameInstance = nullptr;
		}
	}

	void TrackWave(UFramedashSubsystem* Subsystem, const TCHAR* Name, int32 Count)
	{
		for (int32 Index = 0; Index < Count; ++Index)
		{
			Subsystem->Track(Name, TEXT(""), FVector::ZeroVector, EFramedashTelemetrySource::Automated);
		}
	}

	// Waiting for the applied outcome, not only the POST, means a 503's ticker retry is scheduled.
	bool FlushUntilApplied(UFramedashSubsystem* Subsystem, int32 Requests)
	{
		const int32 AppliedBefore = Subsystem->GetAppliedTransportCompletionCountForTesting();
		Subsystem->Flush();
		return PumpUntil(Subsystem, [this, Subsystem, AppliedBefore, Requests]()
		{
			return Ingest->PostCount() >= Requests
				&& Subsystem->GetAppliedTransportCompletionCountForTesting() >= AppliedBefore + Requests;
		}, 15.0);
	}

END_DEFINE_SPEC(FFramedashSendStopSpec)

void FFramedashSendStopSpec::Define()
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
		FFilePersistence(FFilePersistence::LegacyQueueFilePath()).Clear();
	});

	AfterEach([this]()
	{
		DestroySession();
		Ingest.Reset();
		if (!Endpoint.IsEmpty())
		{
			DeleteSendStopFiles(Endpoint);
			Endpoint.Reset();
		}
		FFilePersistence(FFilePersistence::LegacyQueueFilePath()).Clear();
		UFramedashSettings* Settings = GetMutableDefault<UFramedashSettings>();
		Settings->bAutoInitialize = bSavedAutoInitialize;
		Settings->bEnableOfflineQueue = bSavedEnableOfflineQueue;
		Settings->bCaptureCameraRotation = bSavedCaptureCameraRotation;
		Settings->bTrackDiskIo = bSavedTrackDiskIo;
	});

	Describe("entering the background during a retry backoff", [this]()
	{
		It("stops the retry once the offline queue holds the wave", [this]()
		{
			if (!TestTrue(TEXT("listener started"), StartIngest({ 503 })))
			{
				return;
			}
			UFramedashSubsystem* Subsystem = StartSession();
			if (!TestNotNull(TEXT("subsystem"), Subsystem))
			{
				return;
			}
			TrackWave(Subsystem, TEXT("stopped_wave_event"), 3);
			if (!TestTrue(TEXT("first POST answered 503 and applied"), FlushUntilApplied(Subsystem, 1)))
			{
				return;
			}

			BackgroundAndResume();
			PumpPastBackoff(Subsystem);

			TestEqual(TEXT("POSTs received"), Ingest->PostCount(), 1);
			const TArray<FFramedashEvent> Queued = LoadSendStopQueue(Endpoint);
			TestEqual(TEXT("wave events queued"), CountNamed(Queued, TEXT("stopped_wave_event")), 3);
			TestEqual(TEXT("session_start queued"), CountNamed(Queued, TEXT("session_start")), 1);

			DestroySession();
			const TArray<FFramedashEvent> AfterShutdown = LoadSendStopQueue(Endpoint);
			TestEqual(TEXT("wave queued once after shutdown"), CountNamed(AfterShutdown, TEXT("stopped_wave_event")), 3);
			TestEqual(TEXT("session_start queued once after shutdown"), CountNamed(AfterShutdown, TEXT("session_start")), 1);
		});

		It("retries a wave when the offline queue is disabled", [this]()
		{
			GetMutableDefault<UFramedashSettings>()->bEnableOfflineQueue = false;
			if (!TestTrue(TEXT("listener started"), StartIngest({ 503 })))
			{
				return;
			}
			UFramedashSubsystem* Subsystem = StartSession();
			if (!TestNotNull(TEXT("subsystem"), Subsystem))
			{
				return;
			}
			TrackWave(Subsystem, TEXT("unqueued_wave_event"), 2);
			if (!TestTrue(TEXT("first POST answered 503 and applied"), FlushUntilApplied(Subsystem, 1)))
			{
				return;
			}

			BackgroundAndResume();
			PumpPastBackoff(Subsystem);

			TestEqual(TEXT("POSTs received"), Ingest->PostCount(), 2);
			TestTrue(TEXT("second POST resends the same payload"), Ingest->Body(1) == Ingest->Body(0));
			TestFalse(TEXT("no queue file"), IFileManager::Get().FileExists(*SendStopQueuePath(Endpoint)));
		});

		It("retries a wave the full offline queue refused", [this]()
		{
			if (!TestTrue(TEXT("listener started"), StartIngest({ 503 })))
			{
				return;
			}
			UFramedashSubsystem* Subsystem = StartSession();
			if (!TestNotNull(TEXT("subsystem"), Subsystem))
			{
				return;
			}
			TrackWave(Subsystem, TEXT("refused_wave_event"), 2);
			if (!TestTrue(TEXT("first POST answered 503 and applied"), FlushUntilApplied(Subsystem, 1)))
			{
				return;
			}
			// Buffered events are appended before the in-flight wave, so these fill the queue to its
			// cap and the wave is refused.
			TrackWave(Subsystem, TEXT("queue_filler"), FramedashConstants::MaxPersistedEvents);

			BackgroundAndResume();
			PumpPastBackoff(Subsystem);

			TestEqual(TEXT("POSTs received"), Ingest->PostCount(), 2);
			TestTrue(TEXT("second POST resends the same payload"), Ingest->Body(1) == Ingest->Body(0));
			const TArray<FFramedashEvent> Queued = LoadSendStopQueue(Endpoint);
			TestEqual(TEXT("queue filled to the cap"), CountNamed(Queued, TEXT("queue_filler")), FramedashConstants::MaxPersistedEvents);
			TestEqual(TEXT("refused wave not queued"), CountNamed(Queued, TEXT("refused_wave_event")), 0);
		});

		It("stops the retry of a 413 split half", [this]()
		{
			if (!TestTrue(TEXT("listener started"), StartIngest({ 413, 202, 503 })))
			{
				return;
			}
			UFramedashSubsystem* Subsystem = StartSession();
			if (!TestNotNull(TEXT("subsystem"), Subsystem))
			{
				return;
			}
			TrackWave(Subsystem, TEXT("split_wave_event"), 4);
			if (!TestTrue(TEXT("413, then both halves answered and applied"), FlushUntilApplied(Subsystem, 3)))
			{
				return;
			}

			BackgroundAndResume();
			PumpPastBackoff(Subsystem);

			TestEqual(TEXT("POSTs received"), Ingest->PostCount(), 3);
			const TArray<FFramedashEvent> Queued = LoadSendStopQueue(Endpoint);
			TestEqual(TEXT("whole wave queued"), CountNamed(Queued, TEXT("split_wave_event")), 4);
			TestEqual(TEXT("session_start queued"), CountNamed(Queued, TEXT("session_start")), 1);
		});
	});

	Describe("shutting down with a request in flight", [this]()
	{
		It("cancels the request and queues the wave whole", [this]()
		{
			if (!TestTrue(TEXT("listener started"), StartIngest({ HoldRequest })))
			{
				return;
			}
			UFramedashSubsystem* Subsystem = StartSession();
			if (!TestNotNull(TEXT("subsystem"), Subsystem))
			{
				return;
			}
			TrackWave(Subsystem, TEXT("shutdown_wave_event"), 3);
			Subsystem->Flush();
			if (!TestTrue(TEXT("first POST held open"), PumpUntil(Subsystem, [this]() { return Ingest->HeldCount() >= 1; }, 15.0)))
			{
				return;
			}

			ShutdownSession();
			TestTrue(TEXT("held request cancelled by the client"),
				PumpUntil(nullptr, [this]() { return Ingest->HeldClosedByClientCount() >= 1; }, 5.0));
			PumpPastBackoff(nullptr);

			TestEqual(TEXT("POSTs received"), Ingest->PostCount(), 1);
			const TArray<FFramedashEvent> Queued = LoadSendStopQueue(Endpoint);
			TestEqual(TEXT("wave events queued"), CountNamed(Queued, TEXT("shutdown_wave_event")), 3);
			TestEqual(TEXT("session_start queued"), CountNamed(Queued, TEXT("session_start")), 1);
		});
	});

	Describe("restoring the offline queue at initialization", [this]()
	{
		It("sends a restore below the flush trigger without waiting for the interval", [this]()
		{
			if (!TestTrue(TEXT("listener started"), StartIngest({ 202 })))
			{
				return;
			}
			TArray<FFramedashEvent> Seed;
			for (int32 Index = 0; Index < 5; ++Index)
			{
				FFramedashEvent Event;
				Event.EventName = TEXT("restored_event");
				Event.SessionId = TEXT("seed-session");
				Event.TimestampUs = 1000 + Index;
				Seed.Add(MoveTemp(Event));
			}
			if (!TestTrue(TEXT("seed written"), FFilePersistence(SendStopQueuePath(Endpoint)).Save(Seed)))
			{
				return;
			}
			UFramedashSubsystem* Subsystem = StartSession();
			if (!TestNotNull(TEXT("subsystem"), Subsystem))
			{
				return;
			}

			TestTrue(TEXT("restore posted well before the interval flush"),
				PumpUntil(Subsystem, [this]() { return Ingest->PostCount() >= 1; }, 5.0));
			TestTrue(TEXT("restore acknowledged"), PumpUntil(Subsystem, [this]()
			{
				return CountNamed(LoadSendStopQueue(Endpoint), TEXT("restored_event")) == 0;
			}, 5.0));
			PumpPastBackoff(Subsystem);
			TestEqual(TEXT("POSTs received"), Ingest->PostCount(), 1);
		});
	});

	// Android's order; will-deactivate also stops editor services that has-reactivated restarts.
	Describe("returning to the foreground", [this]()
	{
		It("sends the events persisted on backgrounding without waiting for the interval", [this]()
		{
			if (!TestTrue(TEXT("listener started"), StartIngest({ 202 })))
			{
				return;
			}
			UFramedashSubsystem* Subsystem = StartSession();
			if (!TestNotNull(TEXT("subsystem"), Subsystem))
			{
				return;
			}
			TrackWave(Subsystem, TEXT("backgrounded_event"), 3);

			FCoreDelegates::ApplicationWillDeactivateDelegate.Broadcast();
			FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Broadcast();
			TestEqual(TEXT("events persisted on backgrounding"),
				CountNamed(LoadSendStopQueue(Endpoint), TEXT("backgrounded_event")), 3);
			FCoreDelegates::ApplicationHasEnteredForegroundDelegate.Broadcast();
			FCoreDelegates::ApplicationHasReactivatedDelegate.Broadcast();

			TestTrue(TEXT("posted on reactivation"),
				PumpUntil(Subsystem, [this]() { return Ingest->PostCount() >= 1; }, 5.0));
			TestTrue(TEXT("acknowledged after delivery"), PumpUntil(Subsystem, [this]()
			{
				return CountNamed(LoadSendStopQueue(Endpoint), TEXT("backgrounded_event")) == 0;
			}, 5.0));
			PumpPastBackoff(Subsystem);
			TestEqual(TEXT("POSTs received"), Ingest->PostCount(), 1);
		});

		It("sends nothing on the reactivation that follows launch", [this]()
		{
			if (!TestTrue(TEXT("listener started"), StartIngest({ 202 })))
			{
				return;
			}
			UFramedashSubsystem* Subsystem = StartSession();
			if (!TestNotNull(TEXT("subsystem"), Subsystem))
			{
				return;
			}
			TrackWave(Subsystem, TEXT("launch_event"), 3);

			FCoreDelegates::ApplicationHasEnteredForegroundDelegate.Broadcast();
			FCoreDelegates::ApplicationHasReactivatedDelegate.Broadcast();

			TestFalse(TEXT("posted on reactivation"),
				PumpUntil(Subsystem, [this]() { return Ingest->PostCount() >= 1; }, 3.0));
			TestEqual(TEXT("POSTs received"), Ingest->PostCount(), 0);
		});

		It("sends the buffered events once a send in flight at reactivation succeeds", [this]()
		{
			if (!TestTrue(TEXT("listener started"), StartIngest({ 503, 202 })))
			{
				return;
			}
			UFramedashSubsystem* Subsystem = StartSession();
			if (!TestNotNull(TEXT("subsystem"), Subsystem))
			{
				return;
			}
			TrackWave(Subsystem, TEXT("retried_wave_event"), 2);
			if (!TestTrue(TEXT("first POST answered 503 and applied"), FlushUntilApplied(Subsystem, 1)))
			{
				return;
			}
			// The queue takes these as the durable prefix and refuses the wave in its retry backoff, so
			// that send keeps running through backgrounding.
			TrackWave(Subsystem, TEXT("queue_filler"), FramedashConstants::MaxPersistedEvents);

			FCoreDelegates::ApplicationWillDeactivateDelegate.Broadcast();
			FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Broadcast();
			FCoreDelegates::ApplicationHasEnteredForegroundDelegate.Broadcast();
			FCoreDelegates::ApplicationHasReactivatedDelegate.Broadcast();
			TestEqual(TEXT("nothing new posted while the wave is in its backoff"), Ingest->PostCount(), 1);

			TestTrue(TEXT("retry answered 202"), PumpUntil(Subsystem, [this]() { return Ingest->PostCount() >= 2; }, 5.0));
			TestTrue(TEXT("buffered events posted after the retry succeeded"),
				PumpUntil(Subsystem, [this]() { return Ingest->PostCount() >= 3; }, 3.0));
			TestTrue(TEXT("buffered events acknowledged"), PumpUntil(Subsystem, [this]()
			{
				return CountNamed(LoadSendStopQueue(Endpoint), TEXT("queue_filler")) == 0;
			}, 10.0));
		});
	});

	Describe("entering the background with a full offline queue", [this]()
	{
		It("reports the events left in memory once per backgrounding", [this]()
		{
			if (!TestTrue(TEXT("listener started"), StartIngest({ HoldRequest })))
			{
				return;
			}
			UFramedashSubsystem* Subsystem = StartSession();
			if (!TestNotNull(TEXT("subsystem"), Subsystem))
			{
				return;
			}
			TrackWave(Subsystem, TEXT("held_wave_event"), 3);
			Subsystem->Flush();
			if (!TestTrue(TEXT("first POST held open"), PumpUntil(Subsystem, [this]() { return Ingest->HeldCount() >= 1; }, 15.0)))
			{
				return;
			}
			// The queue takes 1,000 of these; the other 2 and the 4-event wave in flight stay in memory.
			TrackWave(Subsystem, TEXT("queue_filler"), FramedashConstants::MaxPersistedEvents + 2);

			AddExpectedError(TEXT("Could not persist 6 event\\(s\\) on entering background"),
				EAutomationExpectedErrorFlags::Contains, 1);
			FCoreDelegates::ApplicationWillDeactivateDelegate.Broadcast();
			FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Broadcast();
			FCoreDelegates::ApplicationHasEnteredForegroundDelegate.Broadcast();
			FCoreDelegates::ApplicationHasReactivatedDelegate.Broadcast();
		});
	});
}

#endif
