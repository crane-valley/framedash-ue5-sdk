// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashSubsystem.h"
#include "FramedashPerformanceRun.h"
#include "FramedashEventBuffer.h"
#include "FramedashFlushPolicy.h"
#include "FramedashSessionManager.h"
#include "DynamicRHI.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/PlatformMisc.h"
#include "Misc/App.h"
#include "RHIGlobals.h"
#include "UnrealClient.h"

struct FFramedashPerformanceRun
{
	Framedash::FPerformanceRunWindow Window;
	FFramedashEvent Marker;
	TWeakObjectPtr<UWorld> World;
	FIntPoint Size;
	uint64 Generation = 0;
	bool bFocused = false;

	bool Stable(UWorld* Current) const
	{
		if (!Current || Current != World.Get() || FApp::HasFocus() != bFocused)
		{
			return false;
		}
		const AWorldSettings* Settings = Current->GetWorldSettings(false, false);
		if (!Settings || Current->IsPaused()) return false;

		const UGameViewportClient* Client = Current->GetGameViewport();
		return Client && Client->Viewport && Client->Viewport->GetSizeXY() == Size &&
			Settings->GetEffectiveTimeDilation() == 1.0f;
	}
};

namespace
{
	int64 PerformanceRunTimestamp()
	{
		return (FDateTime::UtcNow().GetTicks() - FDateTime(1970, 1, 1).GetTicks()) / 10;
	}

#if (UE_BUILD_DEVELOPMENT || UE_BUILD_TEST) && PLATFORM_WINDOWS && !WITH_EDITOR && !UE_SERVER
	bool ValidRunLabel(const FString& Value)
	{
		if (Value.Len() > 128 || Value.TrimStartAndEnd().IsEmpty()) return false;
		for (int32 I = 0; I < Value.Len(); ++I)
		{
			const uint32 C = Value[I];
			if (C < 32 || C == 127 || (C >= 0xdc00 && C <= 0xdfff)) return false;
			if (C >= 0xd800 && C <= 0xdbff)
			{
				if (++I >= Value.Len() || Value[I] < 0xdc00 || Value[I] > 0xdfff) return false;
			}
		}
		return true;
	}
#endif
}

bool UFramedashSubsystem::BeginPerformanceRunFromEnvironment(FString& OutRunId, int32 WarmupFrames, int32 TargetFrames)
{
	OutRunId.Reset();
#if (UE_BUILD_DEVELOPMENT || UE_BUILD_TEST) && PLATFORM_WINDOWS && !WITH_EDITOR && !UE_SERVER
	if (!IsInGameThread() || !bInitialized || PerformanceRun.IsValid()) return false;
	const FString& Build = SessionBuildId.IsEmpty() ? CachedBuildId : SessionBuildId;
	if (!Build.Equals(FPlatformMisc::GetEnvironmentVariable(TEXT("FRAMEDASH_BUILD_ID")), ESearchCase::CaseSensitive)) return false;

	FFramedashPerformanceRunOptions Options;
	Options.RunId = FPlatformMisc::GetEnvironmentVariable(TEXT("FRAMEDASH_PERFORMANCE_RUN_ID"));
	Options.Scenario = FPlatformMisc::GetEnvironmentVariable(TEXT("FRAMEDASH_TEST_SCENARIO"));
	Options.Hardware = FPlatformMisc::GetEnvironmentVariable(TEXT("FRAMEDASH_PERFORMANCE_HARDWARE"));
	Options.Graphics = FPlatformMisc::GetEnvironmentVariable(TEXT("FRAMEDASH_PERFORMANCE_GRAPHICS"));
	Options.Branch = FPlatformMisc::GetEnvironmentVariable(TEXT("FRAMEDASH_GIT_BRANCH"));
	Options.Commit = FPlatformMisc::GetEnvironmentVariable(TEXT("FRAMEDASH_GIT_COMMIT"));
	Options.WarmupFrames = WarmupFrames;
	Options.TargetFrames = TargetFrames;
	if (!BeginPerformanceRun(Options)) return false;
	OutRunId = MoveTemp(Options.RunId);
	return true;
#else
	return false;
#endif
}

bool UFramedashSubsystem::BeginPerformanceRun(const FFramedashPerformanceRunOptions& Options)
{
#if (UE_BUILD_DEVELOPMENT || UE_BUILD_TEST) && PLATFORM_WINDOWS && !WITH_EDITOR && !UE_SERVER
	if (!IsInGameThread() || !bInitialized || bDiscardInProgress || PerformanceRun.IsValid() ||
		!GDynamicRHI || GUsingNullRHI || !EventBuffer.IsValid()) return false;

	const EBuildConfiguration Configuration = FApp::GetBuildConfiguration();
	if (Configuration != EBuildConfiguration::Development && Configuration != EBuildConfiguration::Test) return false;

	const FString& Build = SessionBuildId.IsEmpty() ? CachedBuildId : SessionBuildId;
	FGuid Id;
	if (Options.RunId.Len() != 36 || Options.RunId[14] != '4' ||
		!FString(TEXT("89ab")).Contains(Options.RunId.Mid(19, 1), ESearchCase::CaseSensitive) ||
		!FGuid::ParseExact(Options.RunId, EGuidFormats::DigitsWithHyphens, Id) ||
		!Options.RunId.Equals(Id.ToString(EGuidFormats::DigitsWithHyphensLower), ESearchCase::CaseSensitive) ||
		PerformanceRunIds.Contains(Id) || !ValidRunLabel(Build) || !ValidRunLabel(Options.Scenario) ||
		!ValidRunLabel(Options.Hardware) || !ValidRunLabel(Options.Graphics) ||
		!ValidRunLabel(Options.Commit) || !ValidRunLabel(Options.Branch)) return false;

	UWorld* World = GetWorld();
	UGameViewportClient* Client = World ? World->GetGameViewport() : nullptr;
	if (!Client || !Client->Viewport || Client->GetWorld() != World) return false;

	auto Run = MakePimpl<FFramedashPerformanceRun>();
	Run->World = World;
	Run->Size = Client->Viewport->GetSizeXY();
	Run->bFocused = FApp::HasFocus();
	if (Run->Size.X <= 0 || Run->Size.Y <= 0 || !Run->Stable(World) ||
		!Run->Window.Start(Options.WarmupFrames, Options.TargetFrames)) return false;

	FFramedashEvent& Marker = Run->Marker;
	Marker.EventName = TEXT("perf_run_start");
	Marker.TimestampUs = PerformanceRunTimestamp();
	Marker.Source = EFramedashTelemetrySource::Automated;
	Marker.SessionId = SessionManager->GetSessionId();
	Marker.PlayerId = SessionManager->GetPlayerId();
	Marker.BuildId = Build;
	Marker.EngineVersion = CachedEngineVersion;
	Marker.Platform = CachedPlatform;
	auto& A = Marker.Attributes;
	A.Add(TEXT("pr.v"), TEXT("1"));
	A.Add(TEXT("pr.id"), Options.RunId);
	A.Add(TEXT("pr.method"), TEXT("ue5-subsystem-tick-v1"));
	A.Add(TEXT("pr.sdk"), FRAMEDASH_SDK_VERSION);
	A.Add(TEXT("pr.scenario"), Options.Scenario);
	A.Add(TEXT("pr.hardware"), Options.Hardware);
	A.Add(TEXT("pr.graphics"), Options.Graphics);
	A.Add(TEXT("pr.resolution"), FString::Printf(TEXT("%dx%d"), Run->Size.X, Run->Size.Y));
	A.Add(TEXT("pr.configuration"), FString::Printf(TEXT("%s/%s"), Configuration == EBuildConfiguration::Test ? TEXT("Test") : TEXT("Development"), GDynamicRHI->GetName()));
	A.Add(TEXT("pr.commit"), Options.Commit);
	A.Add(TEXT("pr.branch"), Options.Branch);
	A.Add(TEXT("pr.warmup"), FString::FromInt(Options.WarmupFrames));
	A.Add(TEXT("pr.target"), FString::FromInt(Options.TargetFrames));

	Run->Generation = EventBuffer->GetLossGeneration();
	if (!EventBuffer->TryEnqueuePreservingOldest(Marker)) return false;
	PerformanceRun = MoveTemp(Run);
	PerformanceRunIds.Add(Id);
	EstimatedPayloadBytes += FlushPolicy->GetBytesPerEventEstimate();
	if (FlushPolicy->ShouldRequestFlush(EventBuffer->Count(), EstimatedPayloadBytes)) Flush();
	return true;
#else
	return false;
#endif
}

void UFramedashSubsystem::TickPerformanceRun(double NowSeconds)
{
	if (PerformanceRun->Window.Ended()) return;
	PerformanceRun->Window.Tick(GFrameCounter, NowSeconds, PerformanceRun->Stable(GetWorld()));
}

void UFramedashSubsystem::InterruptPerformanceRun()
{
	if (PerformanceRun.IsValid()) PerformanceRun->Window.Interrupt();
}

bool UFramedashSubsystem::IsPerformanceRunWindowEnded() const
{
	return IsInGameThread() && PerformanceRun.IsValid() && PerformanceRun->Window.Ended();
}

bool UFramedashSubsystem::EndPerformanceRun(bool bCompleted)
{
	if (!IsInGameThread() || !bInitialized || !PerformanceRun.IsValid()) return false;
	auto Run = MoveTemp(PerformanceRun);
	FFramedashEvent& Marker = Run->Marker;
	const int64 Now = PerformanceRunTimestamp();
	if (Now <= Marker.TimestampUs) return false;

	const bool bComplete = bCompleted && Run->Window.CanComplete() &&
		EventBuffer->GetLossGeneration() == Run->Generation;
	Marker.EventName = TEXT("perf_run_end");
	Marker.TimestampUs = Now;
	Marker.Attributes.Add(TEXT("pr.state"), bComplete ? TEXT("complete") : TEXT("incomplete"));
	const auto& Data = Run->Window.Stats();
	for (int32 Chunk = 0; Chunk < 8; ++Chunk)
	{
		FString Counts;
		Counts.Reserve(256);
		for (int32 I = 0; I < 32; ++I)
		{
			if (I) Counts.AppendChar(',');
			Counts.AppendInt(Data.Histogram[Chunk * 32 + I]);
		}
		Marker.Attributes.Add(FString::Printf(TEXT("pr.hist.%d"), Chunk), MoveTemp(Counts));
	}
	Marker.Metrics.Add(TEXT("pr.samples"), Data.Samples);
	Marker.Metrics.Add(TEXT("pr.dropped"), Data.DroppedSamples);
	Marker.Metrics.Add(TEXT("pr.warmup_seen"), Data.WarmupSamples);
	Marker.Metrics.Add(TEXT("pr.duration_ms"), static_cast<float>(Data.DurationMs));
	Marker.Metrics.Add(TEXT("pr.hitch_16"), Data.Hitches[0]);
	Marker.Metrics.Add(TEXT("pr.hitch_33"), Data.Hitches[1]);
	Marker.Metrics.Add(TEXT("pr.hitch_50"), Data.Hitches[2]);
	Marker.Metrics.Add(TEXT("pr.hitch_100"), Data.Hitches[3]);

	if (!EventBuffer->TryEnqueuePreservingOldest(MoveTemp(Marker), bComplete ? &Run->Generation : nullptr))
	{
		return false;
	}
	EstimatedPayloadBytes += FlushPolicy->GetBytesPerEventEstimate();
	if (bCompleted && FlushPolicy->ShouldRequestFlush(EventBuffer->Count(), EstimatedPayloadBytes)) Flush();
	return bComplete;
}
