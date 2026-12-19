#include "Modules/ModuleManager.h"

#if (UE_BUILD_TEST || UE_BUILD_DEVELOPMENT) && PLATFORM_WINDOWS && !WITH_EDITOR && !UE_SERVER
#include <atomic>
#include "CoreGlobals.h"
#include "DynamicRHI.h"
#include "RHIGlobals.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "FramedashSubsystem.h"
#include "FramedashTypes.h"
#include "HAL/PlatformTime.h"
#include "HAL/PlatformProcess.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/EngineVersion.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

namespace FdProbe
{
constexpr int32 Warmup = 120;
constexpr int32 Capacity = 20000;
struct FProbeFrame
{
	uint64 Number = 0;
	double Begin = 0;
	double Tick = 0;
	int32 Calls = 0;
	bool bPaused = false;
	float Dilation = 1;
};

static std::atomic<uint32> RenderFrames{0};
static FProbeFrame Frames[Capacity + 1];
static int32 Index = -Warmup;
static bool bInFrame = false;
static UFramedashSubsystem* Observed = nullptr;
}

void FdProbeObserve(const UFramedashSubsystem* Instance, double Now, uint64 Number)
{
	using namespace FdProbe;
	if (Instance == Observed && Index >= 0 && bInFrame)
	{
		FProbeFrame& Row = Frames[Index];
		++Row.Calls;
		if (Row.Number == Number)
		{
			Row.Tick = Now;
		}
	}
}

namespace FdProbe
{
static uint64 ScopeCycles[Capacity + 1];
static int32 ScopeCount = 0;
}

void FdProbeScope(const UFramedashSubsystem* Instance, uint64 Elapsed)
{
	using namespace FdProbe;
	if (Instance == Observed && Index >= 0 && bInFrame && Index <= Capacity)
	{
		ScopeCycles[Index] = Elapsed;
		++ScopeCount;
	}
}

class FFdProbeModule final : public FDefaultGameModuleImpl
{
public:
	virtual void StartupModule() override
	{
		FParse::Value(FCommandLine::Get(), TEXT("FdFrames="), Count);
		FParse::Value(FCommandLine::Get(), TEXT("FdPort="), Port);
		FParse::Value(FCommandLine::Get(), TEXT("FdFps="), Fps);
		FParse::Value(FCommandLine::Get(), TEXT("FdRun="), Run);
		bControls = FParse::Param(FCommandLine::Get(), TEXT("FdControls"));
		bEdges = FParse::Param(FCommandLine::Get(), TEXT("FdEdges"));
		FParse::Value(FCommandLine::Get(), TEXT("FdId="), RunId);
		FParse::Value(FCommandLine::Get(), TEXT("FdCase="), Case);
		bOff = FParse::Param(FCommandLine::Get(), TEXT("FdOff"));
		FCoreDelegates::OnEndFrameRT.AddStatic(+[] { FdProbe::RenderFrames.fetch_add(1, std::memory_order_relaxed); });
		FCoreDelegates::OnBeginFrame.AddRaw(this, &FFdProbeModule::Begin);
		FCoreDelegates::OnEndFrame.AddRaw(this, &FFdProbeModule::End);
	}

	virtual void ShutdownModule() override
	{
		FCoreDelegates::OnBeginFrame.RemoveAll(this);
		FCoreDelegates::OnEndFrame.RemoveAll(this);
	}

private:
	void Begin()
	{
		using namespace FdProbe;
		if (bFinished || !GEngine || !GEngine->GameViewport || !GEngine->GameViewport->Viewport)
		{
			return;
		}
		UWorld* World = GEngine->GameViewport->GetWorld();
		if (!World || !World->HasBegunPlay() || !World->GetGameInstance())
		{
			return;
		}
		auto* Sdk = World->GetGameInstance()->GetSubsystem<UFramedashSubsystem>();
		if (!Sdk || Count < 1000 || Count > Capacity || Run < 1 || Fps < 0 || Fps > 1000 ||
			(!bOff && (Port < 1 || Port > 65535)) || !GDynamicRHI || GUsingNullRHI)
		{
			Fail();
			return;
		}
		if (!Observed)
		{
			Observed = Sdk;
			GEngine->SetMaxFPS(static_cast<float>(Fps));
			if (!bOff && !Sdk->IsInitialized())
			{
				Sdk->InitializeTelemetry(FGuid::NewGuid().ToString(),
					FString::Printf(TEXT("http://127.0.0.1:%d/v1/events"), Port), TEXT("fd-probe-test"));
			}
		}
		if (Observed != Sdk || Sdk->IsInitialized() == bOff)
		{
			Fail();
			return;
		}
		if (Index == -Warmup && !RunId.IsEmpty())
		{
			Options.RunId = RunId;
			Options.Scenario = TEXT("template-default");
			Options.Hardware = TEXT("probe-pc");
			Options.Graphics = FString::Printf(TEXT("vsync-off-limit-%d"), Fps);
			Options.Commit = TEXT("181ef082-local");
			Options.Branch = TEXT("feature/ue5-test-environment");
			Options.TargetFrames = Count;
			if (Case == TEXT("labels"))
			{
				Options.Scenario = Options.Hardware = Options.Graphics = Options.Commit =
					Options.Branch = FString::ChrN(128, 0x8a08);
			}
			auto Invalid = Options;
			Invalid.RunId = TEXT("invalid");
			if (Sdk->BeginPerformanceRun(Invalid)) { Fail(); return; }
			Invalid = Options;
			Invalid.Scenario = FString::ChrN(129, 'a');
			if (Sdk->BeginPerformanceRun(Invalid)) { Fail(); return; }
			const double Before = FPlatformTime::Seconds();
			FString ActualId;
			const bool bFromPlan = FParse::Param(FCommandLine::Get(), TEXT("FdFromPlan"));
			const bool bStarted = bFromPlan
				? Sdk->BeginPerformanceRunFromEnvironment(ActualId, Options.WarmupFrames, Count)
				: Sdk->BeginPerformanceRun(Options);
			if (bFromPlan && ActualId != RunId) { Fail(); return; }
			StartUs = (FPlatformTime::Seconds() - Before) * 1e6;
			if (!bStarted || Sdk->BeginPerformanceRun(Options) || Sdk->IsPerformanceRunWindowEnded())
			{
				Fail();
				return;
			}
		}
		if (Index >= 0)
		{
			FProbeFrame& Row = Frames[Index];
			if (Index == 0)
			{
				FirstRender = RenderFrames.load(std::memory_order_relaxed);
			}
			Row.Number = GFrameCounter;
			Row.Begin = FPlatformTime::Seconds();
			if (Index == 350)
			{
				if (Case == TEXT("hitch")) FPlatformProcess::SleepNoStats(0.12f);
				if (Case == TEXT("identity")) Sdk->BeginAutomatedSession(TEXT("other-build"));
				if (Case == TEXT("early") && Sdk->EndPerformanceRun()) { Fail(); return; }
			}
			if (bControls)
			{
				if (Index == 200 || Index == 300)
				{
					UGameplayStatics::SetGamePaused(World, Index == 200);
				}
				if (Index == 500 || Index == 600)
				{
					UGameplayStatics::SetGlobalTimeDilation(World, Index == 500 ? 0.25f : 1.0f);
				}
			}
			Unfocused += FApp::HasFocus() ? 0 : 1;
			if (bEdges)
			{
				if (Index == 100)
				{
					UWorld* Extra = UWorld::CreateWorld(EWorldType::Game, false);
					if (!Extra)
					{
						Fail();
						return;
					}
					FTickableGameObject::TickObjects(Extra, LEVELTICK_All, false, 1.0f / 60.0f);
					Extra->DestroyWorld(false);
					bExtraWorld = true;
				}
				if (Index == 700)
				{
					OriginalWorld = World;
					UGameplayStatics::OpenLevel(World, TEXT("/Engine/Maps/Templates/Template_Default"));
				}
				if (Index > 700 && World != OriginalWorld.Get())
				{
					bTraveled = true;
				}
			}
			Row.bPaused = UGameplayStatics::IsGamePaused(World);
			Row.Dilation = UGameplayStatics::GetGlobalTimeDilation(World);
		}
		bInFrame = true;
	}

	void End()
	{
		using namespace FdProbe;
		if (!bInFrame)
		{
			return;
		}
		bInFrame = false;
		if (++Index <= Count)
		{
			return;
		}
		bFinished = true;
		const uint32 Rendered = RenderFrames.load(std::memory_order_relaxed) - FirstRender;
		bool bComplete = false;
		if (!RunId.IsEmpty())
		{
			if (Case == TEXT("overflow") || Case == TEXT("recovered"))
			{
				for (int32 I = 0; I < FramedashConstants::EventBufferCapacity * 2; ++I)
				{
					Observed->Track(TEXT("probe_fill"), TEXT(""), FVector::ZeroVector, EFramedashTelemetrySource::Automated);
				}
			}
			if (Case == TEXT("recovered") && !Observed->FlushBlocking(5000)) { Fail(); return; }
			if (Observed->IsPerformanceRunWindowEnded() != (Case != TEXT("early"))) { Fail(); return; }
			const double Before = FPlatformTime::Seconds();
			bComplete = Observed->EndPerformanceRun(Case != TEXT("abort"));
			EndUs = (FPlatformTime::Seconds() - Before) * 1e6;
			if (Observed->EndPerformanceRun() || Observed->IsPerformanceRunWindowEnded() ||
				Observed->BeginPerformanceRun(Options)) { Fail(); return; }
		}
		const bool bDelivered = !bOff && Observed->FlushBlocking(5000);
		const FIntPoint Size = GEngine->GameViewport->Viewport->GetSizeXY();
		FString Csv = TEXT("frame,begin_s,tick_s,calls,paused,dilation\n");
		Csv.Reserve((Count + 1) * 80);
		for (int32 I = 0; I <= Count; ++I)
		{
			const FProbeFrame& Row = Frames[I];
			Csv += FString::Printf(TEXT("%llu,%.17f,%.17f,%d,%d,%.3f\n"),
				static_cast<unsigned long long>(Row.Number), Row.Begin, Row.Tick, Row.Calls,
				static_cast<int32>(Row.bPaused), Row.Dilation);
		}
		const FString Prefix = FPaths::ProjectSavedDir() / FString::Printf(TEXT("FdProbe-%d"), Run);
		const FString Info = FString::Printf(
			TEXT("{\"complete\":%s,\"startUs\":%.3f,\"endUs\":%.3f,")
			TEXT("\"flushed\":%s,\"unfocused\":%d,\"extraWorld\":%s,\"traveled\":%s,")
			TEXT("\"test\":%s,\"editor\":false,\"platform\":\"Win64\",\"engine\":\"%s\",\"sdk\":\"%s\",")
			TEXT("\"initialized\":%s,\"rhi\":\"%s\",\"width\":%d,\"height\":%d,\"renderFrames\":%u,\"warmup\":%d,")
			TEXT("\"intervals\":%d,\"fpsLimit\":%d,\"run\":%d,\"map\":\"%s\"}"),
			bComplete ? TEXT("true") : TEXT("false"), StartUs, EndUs,
			bDelivered ? TEXT("true") : TEXT("false"), Unfocused, bExtraWorld ? TEXT("true") : TEXT("false"),
			bTraveled ? TEXT("true") : TEXT("false"),
			UE_BUILD_TEST ? TEXT("true") : TEXT("false"), *FEngineVersion::Current().ToString(), FRAMEDASH_SDK_VERSION,
			Observed->IsInitialized() ? TEXT("true") : TEXT("false"), GDynamicRHI->GetName(),
			Size.X, Size.Y, Rendered, Warmup, Count, Fps, Run, *GEngine->GameViewport->GetWorld()->GetMapName());
		const auto Encoding = FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM;
		if (ScopeCount > 0)
		{
			FString Scope = TEXT("frame,cycles,ns_per_cycle\n");
			for (int32 I = 1; I <= Count; ++I)
			{
				Scope += FString::Printf(TEXT("%llu,%llu,%.9f\n"), static_cast<unsigned long long>(Frames[I].Number),
					static_cast<unsigned long long>(ScopeCycles[I]), FPlatformTime::GetSecondsPerCycle64() * 1e9);
			}
			if (ScopeCount != Count + 1 || !FFileHelper::SaveStringToFile(Scope, *(Prefix + TEXT(".scope.csv")), Encoding))
			{
				Fail();
				return;
			}
		}
		if (!FFileHelper::SaveStringToFile(Csv, *(Prefix + TEXT(".csv")), Encoding) ||
			!FFileHelper::SaveStringToFile(Info, *(Prefix + TEXT(".json")), Encoding))
		{
			Fail();
			return;
		}
		FPlatformMisc::RequestExit(false);
	}

	void Fail()
	{
		bFinished = true;
		FPlatformMisc::RequestExitWithStatus(false, 2);
	}

	TWeakObjectPtr<UWorld> OriginalWorld;
	FString Case;
	FString RunId;
	FFramedashPerformanceRunOptions Options;
	double StartUs = 0;
	double EndUs = 0;
	bool bEdges = false;
	bool bExtraWorld = false;
	bool bTraveled = false;
	int32 Unfocused = 0;
	uint32 FirstRender = 0;
	int32 Port = 0;
	int32 Run = 0;
	int32 Count = 3600;
	int32 Fps = 60;
	bool bControls = false;
	bool bOff = false;
	bool bFinished = false;
};
#else
using FFdProbeModule = FDefaultGameModuleImpl;
#endif

IMPLEMENT_PRIMARY_GAME_MODULE(FFdProbeModule, FdProbe, "FdProbe");
