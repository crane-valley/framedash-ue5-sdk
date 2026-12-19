// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "FramedashTypes.generated.h"

/** Source of the telemetry event. */
UENUM(BlueprintType)
enum class EFramedashTelemetrySource : uint8
{
	Unspecified = 0,
	Player = 1,
	Automated = 2,
};

USTRUCT(BlueprintType)
struct FRAMEDASH_API FFramedashPerformanceRunOptions
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Framedash|Performance")
	FString RunId;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Framedash|Performance")
	FString Scenario;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Framedash|Performance")
	FString Hardware;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Framedash|Performance")
	FString Graphics;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Framedash|Performance")
	FString Commit;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Framedash|Performance")
	FString Branch;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Framedash|Performance")
	int32 WarmupFrames = 120;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Framedash|Performance")
	int32 TargetFrames = 3600;
};

struct FFramedashEvent
{
	FString EventName;
	int64 TimestampUs = 0;
	FString SessionId;
	FString PlayerId;
	FVector Position = FVector::ZeroVector;
	FString MapId;
	float Fps = 0.0f;
	float FrameTimeMs = 0.0f;
	int64 MemoryUsedBytes = 0;
	float GpuTimeMs = 0.0f;
	TMap<FString, FString> Attributes;
	TMap<FString, double> Metrics;
	EFramedashTelemetrySource Source = EFramedashTelemetrySource::Player;
	FString BuildId;
	FString Platform;
	FString EngineVersion;
	TOptional<float> CameraYaw;
	TOptional<float> CameraPitch;
	float GameThreadMs = 0.0f;
	float RenderThreadMs = 0.0f;
};

struct FFramedashPerformanceSnapshot
{
	float Fps = 0.0f;
	float FrameTimeMs = 0.0f;
	int64 MemoryUsedBytes = 0;
	float GpuTimeMs = 0.0f;
	float GameThreadMs = 0.0f;
	float RenderThreadMs = 0.0f;
};

namespace FramedashConstants
{
	constexpr int32 MaxBatchSize = 100;
	constexpr float FlushIntervalSeconds = 30.0f;
	constexpr float HeartbeatIntervalSeconds = 10.0f;
	constexpr int32 MaxPayloadBytes = 102400;
	constexpr int32 MaxRetries = 5;
	// Whole-request timeout. Bounded to 10s (not 30s) so a broken-IPv6 network -- a
	// global AAAA advertised via Router Advertisement with no working route -- fails
	// fast instead of stalling the flush for 30s. libcurl's default Happy Eyeballs
	// (~200ms IPv4 fallback) is active through IHttpRequest, but the connect can
	// still block up to the request timeout on some broken-IPv6 paths, and
	// IHttpRequest exposes no portable way to tune address-family behavior.
	// Mirrors the Unity SDK's 30s -> 10s bound (#1217).
	// This is fail-fast, NOT a fallback: a timed-out batch is appended to the
	// default-on offline queue and retried on the next run/initialization, once a
	// run resolves a reachable IPv4; a permanently-broken-IPv6 client that never
	// yields IPv4 still bounds at the persisted-queue cap. The complete fix
	// (prefer-IPv4 transport) is deferred -- IHttpRequest exposes no portable
	// CURLOPT_IPRESOLVE, so it needs a bespoke direct-socket path like Unity #1218.
	constexpr float HttpTimeoutSeconds = 10.0f;
	constexpr int32 MaxEventNameLength = 128;
	constexpr int32 MaxAttributePairs = 50;
	constexpr int32 MaxMetricPairs = 50;
	// Per-field client-side string-length caps mirroring the ingest server limits
	// (packages/ingest-core/src/config.ts). Ingest validation drops the WHOLE
	// batch when any single event field exceeds a limit, so the SDK truncates each
	// string field before enqueue via TruncateToUtf16Units (FramedashStringUtil.h),
	// which counts UTF-16 code units -- the server's JS string-length unit -- on
	// both 2- and 4-byte TCHAR builds. The numeric clamps (position / fps / timing
	// / memory) live in FramedashFieldClamps.h, which is kept Unreal-header-free so
	// it can be unit-tested without an editor build.
	constexpr int32 MaxMapIdLength = 128;
	constexpr int32 MaxBuildIdLength = 128;
	constexpr int32 MaxPlayerIdLength = 128;
	constexpr int32 MaxSessionIdLength = 64;
	constexpr int32 MaxAttributeKeyLength = 64;
	constexpr int32 MaxAttributeValueLength = 512;
	// Metric keys share the attribute-key cap server-side (validation.ts checks
	// metric keys against MAX_ATTRIBUTE_KEY_LEN too); alias rather than duplicate
	// the literal so the two cannot drift while the metric call site stays readable.
	constexpr int32 MaxMetricKeyLength = MaxAttributeKeyLength;
	constexpr int32 MaxPlatformLength = 64;
	constexpr int32 MaxEngineVersionLength = 64;
	constexpr int32 MaxPersistedEvents = 1000;
	constexpr int32 EventBufferCapacity = MaxPersistedEvents + MaxBatchSize;
	constexpr int32 EstimatedBytesPerEvent = 500;
	// Upper bound for FlushBlocking's caller-supplied budget. A synchronous flush
	// blocks the game thread, so cap the wait even if a caller passes a larger value
	// -- telemetry delivery must never stall the game for more than a visible-hitch
	// window. Mirrors the Unity/Godot synchronous-flush clamp.
	constexpr int32 MaxFlushBlockingMs = 30000;
	// Per-iteration step of the FlushBlocking pump loop: the delta fed to the HTTP
	// manager tick and the sleep between iterations. Small enough to keep completion
	// latency low, large enough to yield the core so the socket/OS makes progress
	// instead of busy-spinning.
	constexpr float BlockingPumpStepSeconds = 0.002f;
}

// String constants outside namespace to avoid UHT parsing issues with inline variables
#define FRAMEDASH_SDK_VERSION TEXT("0.1.18")
#define FRAMEDASH_SDK_NAME TEXT("ue5")
