// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashPersistenceProvider.h"
#include "Framedash.h"
#include "FramedashCameraMath.h"
#include "FramedashEngineCompat.h"
#include "FramedashFieldClamps.h"
#include "FramedashIoStats.h"
#include "FramedashOfflineQueueLimits.h"
#include "FramedashQueuePartition.h"
#include "FramedashPartitionClaims.h"
#include "FramedashQueueDirectoryScan.h"
#include "FramedashStringUtil.h"
#include "FramedashTempRecovery.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformProcess.h"
#include "GenericPlatform/GenericPlatformFile.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/Archive.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

#include <atomic>

namespace
{
constexpr int32 PersistenceVersion = 1;
FCriticalSection QueueFileCriticalSection;

constexpr Framedash::FOfflineQueueFieldCaps QueueFieldCaps{
	FramedashConstants::MaxEventNameLength + FramedashConstants::MaxSessionIdLength
		+ FramedashConstants::MaxPlayerIdLength + FramedashConstants::MaxMapIdLength
		+ FramedashConstants::MaxBuildIdLength + FramedashConstants::MaxPlatformLength
		+ FramedashConstants::MaxEngineVersionLength,
	FramedashConstants::MaxAttributePairs,
	FramedashConstants::MaxAttributeKeyLength,
	FramedashConstants::MaxAttributeValueLength,
	FramedashConstants::MaxMetricPairs,
	FramedashConstants::MaxMetricKeyLength,
};
constexpr int64 MaxQueueFileBytes =
	Framedash::MaxOfflineQueueFileBytes(FramedashConstants::MaxPersistedEvents, QueueFieldCaps);

Framedash::FPartitionClaims& WriterClaims()
{
	static Framedash::FPartitionClaims Claims;
	return Claims;
}

TSharedRef<FJsonObject> MapStringToJsonObject(const TMap<FString, FString>& Map)
{
	TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
	for (const auto& Pair : Map)
	{
		Object->SetStringField(Pair.Key, Pair.Value);
	}
	return Object;
}

TSharedRef<FJsonObject> MapDoubleToJsonObject(const TMap<FString, double>& Map)
{
	TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
	for (const auto& Pair : Map)
	{
		Object->SetNumberField(Pair.Key, Pair.Value);
	}
	return Object;
}

TSharedRef<FJsonObject> EventToJsonObject(const FFramedashEvent& Event)
{
	TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
	Object->SetStringField(TEXT("eventName"), Event.EventName);
	Object->SetStringField(TEXT("timestampUs"), LexToString(Event.TimestampUs));
	Object->SetStringField(TEXT("sessionId"), Event.SessionId);
	Object->SetStringField(TEXT("playerId"), Event.PlayerId);

	TSharedRef<FJsonObject> Position = MakeShared<FJsonObject>();
	Position->SetNumberField(TEXT("x"), Event.Position.X);
	Position->SetNumberField(TEXT("y"), Event.Position.Y);
	Position->SetNumberField(TEXT("z"), Event.Position.Z);
	Object->SetObjectField(TEXT("position"), Position);

	Object->SetStringField(TEXT("mapId"), Event.MapId);
	Object->SetNumberField(TEXT("fps"), Event.Fps);
	Object->SetNumberField(TEXT("frameTimeMs"), Event.FrameTimeMs);
	Object->SetStringField(TEXT("memoryUsedBytes"), LexToString(Event.MemoryUsedBytes));
	Object->SetNumberField(TEXT("gpuTimeMs"), Event.GpuTimeMs);
	Object->SetObjectField(TEXT("attributes"), MapStringToJsonObject(Event.Attributes));
	Object->SetObjectField(TEXT("metrics"), MapDoubleToJsonObject(Event.Metrics));
	Object->SetNumberField(TEXT("source"), static_cast<int32>(Event.Source));
	Object->SetStringField(TEXT("buildId"), Event.BuildId);
	Object->SetStringField(TEXT("platform"), Event.Platform);
	Object->SetStringField(TEXT("engineVersion"), Event.EngineVersion);

	if (Event.CameraYaw.IsSet())
	{
		Object->SetNumberField(TEXT("cameraYaw"), Event.CameraYaw.GetValue());
	}
	if (Event.CameraPitch.IsSet())
	{
		Object->SetNumberField(TEXT("cameraPitch"), Event.CameraPitch.GetValue());
	}

	Object->SetNumberField(TEXT("gameThreadMs"), Event.GameThreadMs);
	Object->SetNumberField(TEXT("renderThreadMs"), Event.RenderThreadMs);
	return Object;
}

FString GetOptionalString(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName)
{
	FString Value;
	Object->TryGetStringField(FieldName, Value);
	return Value;
}

double GetOptionalNumber(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName)
{
	double Value = 0.0;
	Object->TryGetNumberField(FieldName, Value);
	return Value;
}

// The queue file is outside the SDK's control once written, and ingest rejects a whole batch
// for one out-of-range field, so restored fields get the same clamps as the live Track path.
FString GetClampedString(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, int32 MaxUnits)
{
	return Framedash::TruncateToUtf16Units(GetOptionalString(Object, FieldName), MaxUnits);
}

// Casting a double outside the float range is undefined, so it is bounded first; the field
// clamps then apply their own, much tighter, ranges.
float GetOptionalFloat(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName)
{
	const double Value = GetOptionalNumber(Object, FieldName);
	return FMath::IsFinite(Value) ? static_cast<float>(FMath::Clamp(Value, -1.0e12, 1.0e12)) : 0.0f;
}

int64 GetOptionalInt64String(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName)
{
	FString Value;
	if (!Object->TryGetStringField(FieldName, Value))
	{
		return 0;
	}
	return FCString::Strtoi64(*Value, nullptr, 10);
}

void ReadStringMap(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, TMap<FString, FString>& OutMap)
{
	const TSharedPtr<FJsonObject>* MapObject = nullptr;
	if (!Object->TryGetObjectField(FieldName, MapObject) || !MapObject || !MapObject->IsValid())
	{
		return;
	}

	// UE 5.8 changed FJsonObject::Values keys to UE::TSharedString, so a
	// const-ref TPair<FString,...> binds to a temporary there, while on <=5.7
	// (FString keys) a by-value TPair is a needless copy; Android clang
	// -Werror (-Wrange-loop-construct) rejects BOTH spellings depending on
	// engine version (Epic Fab bounced the 5.8.0 build; our 5.6 CI bounced
	// the by-value form). auto deduction binds directly to the element type on
	// every engine version, avoiding both the temporary and the copy, and
	// FString(Pair.Key) is the engine's own key-conversion idiom (see
	// JsonSerializerReader.cpp) -- do NOT rewrite to an explicit TPair type;
	// scripts/lint-ue5-range-for.ps1 enforces the auto-based form repo-wide.
	for (const auto& Pair : (*MapObject)->Values)
	{
		if (OutMap.Num() >= FramedashConstants::MaxAttributePairs)
		{
			break;
		}
		FString Value;
		if (Pair.Value.IsValid() && Pair.Value->TryGetString(Value))
		{
			const FString Key = Framedash::TruncateToUtf16Units(
				FString(Pair.Key), FramedashConstants::MaxAttributeKeyLength);
			if (!Key.IsEmpty())
			{
				OutMap.Add(Key, Framedash::TruncateToUtf16Units(
					Value, FramedashConstants::MaxAttributeValueLength));
			}
		}
	}
}

void ReadDoubleMap(const TSharedPtr<FJsonObject>& Object, const TCHAR* FieldName, TMap<FString, double>& OutMap)
{
	const TSharedPtr<FJsonObject>* MapObject = nullptr;
	if (!Object->TryGetObjectField(FieldName, MapObject) || !MapObject || !MapObject->IsValid())
	{
		return;
	}

	// See ReadStringMap for the settled auto-based rationale (UE 5.8
	// UE::TSharedString keys + Android clang -Wrange-loop-construct).
	for (const auto& Pair : (*MapObject)->Values)
	{
		if (OutMap.Num() >= FramedashConstants::MaxMetricPairs)
		{
			break;
		}
		double Value = 0.0;
		if (Pair.Value.IsValid() && Pair.Value->TryGetNumber(Value) && FMath::IsFinite(Value))
		{
			const FString Key = Framedash::TruncateToUtf16Units(
				FString(Pair.Key), FramedashConstants::MaxMetricKeyLength);
			if (!Key.IsEmpty())
			{
				OutMap.Add(Key, Value);
			}
		}
	}
}

bool TryReadEvent(const TSharedPtr<FJsonObject>& Object, FFramedashEvent& OutEvent)
{
	if (!Object.IsValid())
	{
		return false;
	}

	OutEvent.EventName = GetClampedString(Object, TEXT("eventName"), FramedashConstants::MaxEventNameLength);
	if (OutEvent.EventName.IsEmpty())
	{
		return false;
	}

	OutEvent.TimestampUs = GetOptionalInt64String(Object, TEXT("timestampUs"));
	OutEvent.SessionId = GetClampedString(Object, TEXT("sessionId"), FramedashConstants::MaxSessionIdLength);
	OutEvent.PlayerId = GetClampedString(Object, TEXT("playerId"), FramedashConstants::MaxPlayerIdLength);

	const TSharedPtr<FJsonObject>* Position = nullptr;
	if (Object->TryGetObjectField(TEXT("position"), Position) && Position && Position->IsValid())
	{
		OutEvent.Position.X = Framedash::FieldClamps::SanitizeCoord(GetOptionalNumber(*Position, TEXT("x")));
		OutEvent.Position.Y = Framedash::FieldClamps::SanitizeCoord(GetOptionalNumber(*Position, TEXT("y")));
		OutEvent.Position.Z = Framedash::FieldClamps::SanitizeCoord(GetOptionalNumber(*Position, TEXT("z")));
	}

	OutEvent.MapId = GetClampedString(Object, TEXT("mapId"), FramedashConstants::MaxMapIdLength);
	OutEvent.Fps = Framedash::FieldClamps::ClampFps(GetOptionalFloat(Object, TEXT("fps")));
	OutEvent.FrameTimeMs = Framedash::FieldClamps::ClampTimingMs(GetOptionalFloat(Object, TEXT("frameTimeMs")));
	OutEvent.MemoryUsedBytes = Framedash::FieldClamps::ClampMemoryBytes(
		GetOptionalInt64String(Object, TEXT("memoryUsedBytes")));
	OutEvent.GpuTimeMs = Framedash::FieldClamps::ClampTimingMs(GetOptionalFloat(Object, TEXT("gpuTimeMs")));
	ReadStringMap(Object, TEXT("attributes"), OutEvent.Attributes);
	ReadDoubleMap(Object, TEXT("metrics"), OutEvent.Metrics);

	double Source = static_cast<double>(EFramedashTelemetrySource::Player);
	Object->TryGetNumberField(TEXT("source"), Source);
	const uint8 SourceInt = static_cast<uint8>(Source);
	OutEvent.Source = SourceInt <= static_cast<uint8>(EFramedashTelemetrySource::Automated)
		? static_cast<EFramedashTelemetrySource>(SourceInt)
		: EFramedashTelemetrySource::Player;

	OutEvent.BuildId = GetClampedString(Object, TEXT("buildId"), FramedashConstants::MaxBuildIdLength);
	OutEvent.Platform = GetClampedString(Object, TEXT("platform"), FramedashConstants::MaxPlatformLength);
	OutEvent.EngineVersion = GetClampedString(
		Object, TEXT("engineVersion"), FramedashConstants::MaxEngineVersionLength);

	double CameraYaw = 0.0;
	if (Object->TryGetNumberField(TEXT("cameraYaw"), CameraYaw) && FMath::IsFinite(CameraYaw))
	{
		OutEvent.CameraYaw = Framedash::NormalizeYawDegrees(CameraYaw);
	}

	double CameraPitch = 0.0;
	if (Object->TryGetNumberField(TEXT("cameraPitch"), CameraPitch) && FMath::IsFinite(CameraPitch))
	{
		OutEvent.CameraPitch = Framedash::NormalizePitchDegrees(CameraPitch);
	}

	OutEvent.GameThreadMs = Framedash::FieldClamps::ClampTimingMs(GetOptionalFloat(Object, TEXT("gameThreadMs")));
	OutEvent.RenderThreadMs = Framedash::FieldClamps::ClampTimingMs(GetOptionalFloat(Object, TEXT("renderThreadMs")));
	return true;
}
}

bool FNullPersistence::TryLoad(TArray<FFramedashEvent>& OutEvents)
{
	OutEvents.Reset();
	return true;
}

bool FNullPersistence::Save(const TArray<FFramedashEvent>& Events)
{
	(void)Events;
	return true;
}

bool FNullPersistence::Append(const TArray<FFramedashEvent>& Events, bool bWholeOnly, FFramedashAppendOutcome& OutOutcome)
{
	(void)bWholeOnly;
	OutOutcome.Accepted = Events.Num();
	OutOutcome.PriorSize = -1;
	return true;
}

bool FNullPersistence::DropOldest(int32 Count)
{
	(void)Count;
	return true;
}

bool FNullPersistence::Clear()
{
	return true;
}

FFilePersistence::FFilePersistence(FString InQueueFilePath)
	: QueueFilePath(MoveTemp(InQueueFilePath))
{
}

FFilePersistence::~FFilePersistence()
{
	if (!WriterLockKey.empty())
	{
		WriterLockHandle.Reset();
		WriterClaims().Release(WriterLockKey);
	}
}

bool FFilePersistence::TryLoad(TArray<FFramedashEvent>& OutEvents)
{
	FScopeLock Lock(&QueueFileCriticalSection);
	const EReadResult Result = RecoverInterruptedReplace() ? ReadFromDisk(OutEvents) : EReadResult::ReadFailed;
	if (Result == EReadResult::ReadFailed)
	{
		OutEvents.Reset();
	}
	if (Result == EReadResult::Unparseable)
	{
		ClearFromDisk();
	}
	const bool bReadSucceeded = Result != EReadResult::ReadFailed;
	Mirror = bReadSucceeded ? OutEvents : TArray<FFramedashEvent>();
	State.OnLoaded(Mirror.Num(), bReadSucceeded);
	bLoaded = true;
	return bReadSucceeded;
}

void FFilePersistence::EnsureLoaded()
{
	if (!bLoaded)
	{
		TArray<FFramedashEvent> Events;
		const EReadResult Result = ReadFromDisk(Events);
		const bool bReadSucceeded = Result != EReadResult::ReadFailed;
		Mirror = bReadSucceeded ? MoveTemp(Events) : TArray<FFramedashEvent>();
		State.OnLoaded(Mirror.Num(), bReadSucceeded);
		bLoaded = true;
	}
}

bool FFilePersistence::WriteMirror(TArray<FFramedashEvent>&& Next)
{
	if (!SaveToDisk(Next))
	{
		State.OnWriteFailed();
		return false;
	}
	Mirror = MoveTemp(Next);
	State.CommitWrite(Mirror.Num());
	return true;
}

bool FFilePersistence::Save(const TArray<FFramedashEvent>& Events)
{
	FScopeLock Lock(&QueueFileCriticalSection);
	if (bClosed || !SaveToDisk(Events))
	{
		return false;
	}
	Mirror = Events;
	State.OnLoaded(Mirror.Num(), true);
	bLoaded = true;
	return true;
}

bool FFilePersistence::Append(const TArray<FFramedashEvent>& Events, bool bWholeOnly, FFramedashAppendOutcome& OutOutcome)
{
	OutOutcome = FFramedashAppendOutcome();
	FScopeLock Lock(&QueueFileCriticalSection);
	if (bClosed)
	{
		return false;
	}
	EnsureLoaded();
	if (!State.CanWrite())
	{
		return false;
	}
	const int32 PriorSize = State.IsLatched() ? -1 : State.GetSize();
	const int32 Accepted = State.PlanAppend(Events.Num(), FramedashConstants::MaxPersistedEvents, bWholeOnly);
	// A diverged file still needs the full rewrite even when nothing new fits.
	if (Accepted == 0 && !State.NeedsRewrite())
	{
		OutOutcome.PriorSize = PriorSize;
		return true;
	}
	TArray<FFramedashEvent> Next = Mirror;
	Next.Reserve(Next.Num() + Accepted);
	for (int32 Index = 0; Index < Accepted; ++Index)
	{
		Next.Add(Events[Index]);
	}
	if (!WriteMirror(MoveTemp(Next)))
	{
		return false;
	}
	OutOutcome.Accepted = Accepted;
	OutOutcome.PriorSize = PriorSize;
	return true;
}

bool FFilePersistence::DropOldest(int32 Count)
{
	FScopeLock Lock(&QueueFileCriticalSection);
	if (bClosed)
	{
		return false;
	}
	EnsureLoaded();
	const int32 DropCount = State.PlanDrop(Count);
	if (DropCount == 0)
	{
		return true;
	}
	TArray<FFramedashEvent> Next = Mirror;
	Next.RemoveAt(0, DropCount, FRAMEDASH_ALLOW_SHRINKING_NO);
	return WriteMirror(MoveTemp(Next));
}

void FFilePersistence::StopAcknowledging()
{
	FScopeLock Lock(&QueueFileCriticalSection);
	State.Latch();
}

bool FFilePersistence::RewriteIfDiverged()
{
	FScopeLock Lock(&QueueFileCriticalSection);
	if (bClosed)
	{
		return false;
	}
	if (!State.NeedsRewrite())
	{
		return true;
	}
	TArray<FFramedashEvent> Next = Mirror;
	return WriteMirror(MoveTemp(Next));
}

bool FFilePersistence::Clear()
{
	FScopeLock Lock(&QueueFileCriticalSection);
	if (bClosed || !ClearFromDisk())
	{
		return false;
	}
	Mirror.Reset();
	State.OnLoaded(0, true);
	bLoaded = true;
	return true;
}

bool FFilePersistence::Purge()
{
	FScopeLock Lock(&QueueFileCriticalSection);
	bClosed = true;
	Mirror.Reset();
	if (WriterLockKey.empty())
	{
		return false;
	}
	TArray<FString> Stored;
	if (!FindStoredFiles(Stored))
	{
		return false;
	}
	IFileManager& FileManager = IFileManager::Get();
	bool bAllDeleted = true;
	for (const auto& Path : Stored)
	{
		if (!FileManager.Delete(*Path, false, true, true))
		{
			bAllDeleted = false;
		}
	}
	return bAllDeleted && FindStoredFiles(Stored) && Stored.Num() == 0
		&& !FileManager.FileExists(*QueueFilePath) && !FileManager.FileExists(*LegacyQueueFilePath());
}

// Windows reports success for a listing that could not start, so the held claim's ".lock" entry is
// what shows the directory was read. A listing that stops part-way is not reported on any platform.
bool FFilePersistence::FindStoredFiles(TArray<FString>& OutPaths) const
{
	OutPaths.Reset();
	const FString Directory = FPaths::GetPath(QueueFilePath);
	std::vector<std::string> Names;
	const bool bListed = FPlatformFileManager::Get().GetPlatformFile().IterateDirectory(*Directory,
		[&Names](const TCHAR* Path, bool bIsDirectory)
		{
			if (!bIsDirectory)
			{
				Names.emplace_back(TCHAR_TO_UTF8(*FPaths::GetCleanFilename(Path)));
			}
			return true;
		});
	const Framedash::FQueueDirectoryScan Scan = Framedash::ScanQueueDirectory(Names,
		TCHAR_TO_UTF8(*FPaths::GetCleanFilename(QueueFilePath)),
		TCHAR_TO_UTF8(*FPaths::GetCleanFilename(LegacyQueueFilePath())));
	for (const auto& Name : Scan.Stored)
	{
		OutPaths.Add(FPaths::Combine(Directory, UTF8_TO_TCHAR(Name.c_str())));
	}
	return bListed && Scan.bSawWriterClaim;
}

bool FFilePersistence::AcquireWriterLock()
{
	if (!WriterLockKey.empty())
	{
		return true;
	}
	const FString LockPath = QueueFilePath + TEXT(".lock");
	const FTCHARToUTF8 Key(*FPaths::ConvertRelativePathToFull(LockPath));
	const std::string LockKey(Key.Get(), static_cast<size_t>(Key.Length()));
	if (!WriterClaims().TryClaim(LockKey))
	{
		return false;
	}

	// Best effort across processes: the open is exclusive on Windows only, so two processes of
	// the same game sharing one Saved directory elsewhere are not kept apart.
	IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
	PlatformFile.CreateDirectoryTree(*FPaths::GetPath(LockPath));
	WriterLockHandle.Reset(PlatformFile.OpenWrite(*LockPath, true, false));
	if (!WriterLockHandle.IsValid())
	{
		WriterClaims().Release(LockKey);
		return false;
	}
	WriterLockKey = LockKey;
	return true;
}

bool FFilePersistence::AdoptLegacyQueue(const FString& LegacyQueueFilePath)
{
	FScopeLock Lock(&QueueFileCriticalSection);
	IFileManager& FileManager = IFileManager::Get();
	if (LegacyQueueFilePath == QueueFilePath || !FileManager.FileExists(*LegacyQueueFilePath))
	{
		return true;
	}
	// An interrupted write of this partition is newer than the legacy file, so it is recovered
	// first and the legacy file cannot displace it.
	if (!RecoverInterruptedReplace())
	{
		return false;
	}

	// A rename is atomic, so adoption either happens whole or not at all. Merging into an
	// existing partition would need recovery state for an interrupted write; the legacy file
	// is left untouched instead.
	if (FileManager.FileExists(*QueueFilePath))
	{
		static std::atomic<bool> bLoggedUnmerged{false};
		if (!bLoggedUnmerged.exchange(true))
		{
			UE_LOG(LogFramedash, Warning,
				TEXT("Legacy offline queue %s was not merged because %s already exists."),
				*LegacyQueueFilePath, *QueueFilePath);
		}
		return true;
	}
	if (!FileManager.Move(*QueueFilePath, *LegacyQueueFilePath, false, true))
	{
		UE_LOG(LogFramedash, Warning, TEXT("Failed to adopt legacy offline queue %s."), *LegacyQueueFilePath);
		return false;
	}
	UE_LOG(LogFramedash, Log, TEXT("Adopted the legacy offline queue as %s."), *QueueFilePath);
	return true;
}

FString FFilePersistence::QueueFilePathFor(const FString& EndpointUrl, const FString& ApiKey)
{
	const FString Discriminator = EndpointUrl + TEXT("\n") + ApiKey;
	const FTCHARToUTF8 Utf8(*Discriminator);
	const uint32 Hash = Framedash::QueuePartitionHash(
		reinterpret_cast<const uint8_t*>(Utf8.Get()), static_cast<size_t>(Utf8.Length()));
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Framedash"),
		FString::Printf(TEXT("offline-queue-%08x.json"), Hash));
}

FString FFilePersistence::LegacyQueueFilePath()
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Framedash"), TEXT("offline-queue.json"));
}

bool FFilePersistence::SaveToDisk(const TArray<FFramedashEvent>& Events) const
{
	if (Events.Num() == 0)
	{
		return ClearFromDisk();
	}

	TSharedRef<FJsonObject> RootObject = MakeShared<FJsonObject>();
	RootObject->SetNumberField(TEXT("version"), PersistenceVersion);

	TArray<TSharedPtr<FJsonValue>> EventValues;
	EventValues.Reserve(Events.Num());
	for (const auto& Event : Events)
	{
		EventValues.Add(MakeShared<FJsonValueObject>(EventToJsonObject(Event)));
	}
	RootObject->SetArrayField(TEXT("events"), MoveTemp(EventValues));

	FString Json;
	TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
		TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Json);
	if (!FJsonSerializer::Serialize(RootObject, Writer))
	{
		UE_LOG(LogFramedash, Warning, TEXT("Failed to serialize offline queue."));
		return false;
	}

	const FString Directory = FPaths::GetPath(QueueFilePath);
	if (!IFileManager::Get().MakeDirectory(*Directory, true))
	{
		UE_LOG(LogFramedash, Warning, TEXT("Failed to create offline queue directory: %s"), *Directory);
		return false;
	}

	// A fresh name per save: after a failed replace the previous temp file may be the only copy of
	// the queue, so it must survive until a newer one is fully written.
	static std::atomic<uint32> SaveSequence{0};
	const FString TempPath = QueueFilePath + FString::Printf(TEXT(".%u-%u.tmp"),
		FPlatformProcess::GetCurrentProcessId(), ++SaveSequence);
	if (!FFileHelper::SaveStringToFile(Json, *TempPath))
	{
		UE_LOG(LogFramedash, Warning, TEXT("Failed to write offline queue: %s"), *TempPath);
		return false;
	}

	if (!ReplaceQueueFile(TempPath))
	{
		// Once the old queue is gone the temp file is the only copy; recovery adopts it.
		if (IFileManager::Get().FileExists(*QueueFilePath))
		{
			IFileManager::Get().Delete(*TempPath, false, true);
		}
		else
		{
			bTempRetained = true;
		}
		UE_LOG(LogFramedash, Warning, TEXT("Failed to replace offline queue: %s"), *QueueFilePath);
		return false;
	}

	if (bTempRetained)
	{
		DeleteTempFiles();
		bTempRetained = false;
	}
	return true;
}

// Move deletes the old queue before renaming the fully written temp file over it. A crash in
// between leaves only the temp file, which RecoverInterruptedReplace adopts on the next load.
// Going through IFileManager keeps the platform file chain (sandboxing, long paths), and
// bDoNotRetryOrError skips the engine's half-second retry sleeps, which a backgrounding game
// thread waits on.
bool FFilePersistence::ReplaceQueueFile(const FString& From) const
{
	return IFileManager::Get().Move(*QueueFilePath, *From, true, true, false, true);
}

TArray<FString> FFilePersistence::FindTempFiles() const
{
	IFileManager& FileManager = IFileManager::Get();
	const FString Directory = FPaths::GetPath(QueueFilePath);
	TArray<FString> TempNames;
	FileManager.FindFiles(TempNames, *(QueueFilePath + TEXT(".*.tmp")), true, false);
	TArray<FString> TempPaths;
	for (const auto& TempName : TempNames)
	{
		TempPaths.Add(FPaths::Combine(Directory, TempName));
	}
	return TempPaths;
}

void FFilePersistence::DeleteTempFiles() const
{
	for (const auto& TempPath : FindTempFiles())
	{
		IFileManager::Get().Delete(*TempPath, false, true, true);
	}
}

// A replace interrupted before its rename leaves the new content in a PID-named temp file. It is
// adopted only when the queue file itself is missing; next to an existing queue it is a write that
// never committed, and the queue keeps its last committed state.
bool FFilePersistence::RecoverInterruptedReplace() const
{
	IFileManager& FileManager = IFileManager::Get();
	TArray<FString> TempPaths = FindTempFiles();
	if (TempPaths.Num() == 0)
	{
		return true;
	}
	if (FileManager.FileExists(*QueueFilePath))
	{
		DeleteTempFiles();
		return true;
	}

	TempPaths.Sort([&FileManager](const FString& A, const FString& B)
	{
		return Framedash::IsNewerTemp(
			FileManager.GetTimeStamp(*A).GetTicks(), Framedash::TempSequence(TCHAR_TO_UTF8(*FPaths::GetCleanFilename(A))),
			FileManager.GetTimeStamp(*B).GetTicks(), Framedash::TempSequence(TCHAR_TO_UTF8(*FPaths::GetCleanFilename(B))));
	});
	std::vector<Framedash::ETempAction> Actions;
	const bool bAllRead = Framedash::PlanTempRecovery(TempPaths.Num(), [&TempPaths](int32_t Index)
	{
		TArray<FFramedashEvent> Events;
		switch (ReadQueueFile(TempPaths[Index], Events))
		{
		case EReadResult::Loaded:
			return Framedash::ETempRead::Parsed;
		case EReadResult::Missing:
			return Framedash::ETempRead::Missing;
		case EReadResult::ReadFailed:
			return Framedash::ETempRead::ReadFailed;
		default:
			return Framedash::ETempRead::Unparseable;
		}
	}, Actions);
	if (!bAllRead)
	{
		UE_LOG(LogFramedash, Warning, TEXT("An interrupted offline-queue write could not be read; it is kept for the next run."));
		return false;
	}

	for (int32 Index = 0; Index < TempPaths.Num(); ++Index)
	{
		if (Actions[Index] != Framedash::ETempAction::Adopt)
		{
			continue;
		}
		if (!ReplaceQueueFile(TempPaths[Index]))
		{
			UE_LOG(LogFramedash, Warning, TEXT("Failed to recover the offline queue from %s; it is kept for the next run."), *TempPaths[Index]);
			return false;
		}
		UE_LOG(LogFramedash, Log, TEXT("Recovered the offline queue from an interrupted write: %s"), *TempPaths[Index]);
	}
	for (int32 Index = 0; Index < TempPaths.Num(); ++Index)
	{
		if (Actions[Index] == Framedash::ETempAction::Delete)
		{
			FileManager.Delete(*TempPaths[Index], false, true, true);
		}
	}
	return true;
}

// A temp file left beside a queue that is later emptied would otherwise be adopted on the next
// launch and resend events that were acknowledged since.
bool FFilePersistence::ClearFromDisk() const
{
	DeleteTempFiles();
	if (!IFileManager::Get().FileExists(*QueueFilePath))
	{
		return true;
	}
	return IFileManager::Get().Delete(*QueueFilePath, false, true);
}

FFilePersistence::EReadResult FFilePersistence::ReadFromDisk(TArray<FFramedashEvent>& OutEvents) const
{
	return ReadQueueFile(QueueFilePath, OutEvents);
}

FFilePersistence::EReadResult FFilePersistence::ReadQueueFile(const FString& Path, TArray<FFramedashEvent>& OutEvents)
{
	// Suppress disk-IO metering for the SDK's OWN offline-queue read on this
	// thread: recovering/maintaining persisted telemetry must not be reported as
	// game io.read_* (see FFramedashIoTrackingPlatformFile). The read below
	// (FFileHelper::LoadFileToString) is synchronous on the calling thread, so this
	// scope precisely covers it. No-op cost when disk-IO tracking is off.
	Framedash::FIoMeteringSuppressionScope IoMeteringSuppress;

	OutEvents.Reset();

	if (!IFileManager::Get().FileExists(*Path))
	{
		return EReadResult::Missing;
	}

	TUniquePtr<FArchive> File(IFileManager::Get().CreateFileReader(*Path));
	if (!File || File->TotalSize() < 0)
	{
		return EReadResult::ReadFailed;
	}
	if (!Framedash::IsOfflineQueueFileSizeAllowed(File->TotalSize(), MaxQueueFileBytes))
	{
		UE_LOG(LogFramedash, Warning, TEXT("Offline queue is larger than any queue this SDK writes; discarding it: %s"), *Path);
		return EReadResult::Unparseable;
	}

	FString Json;
	if (!FFileHelper::LoadFileToString(Json, *File) || File->IsError())
	{
		UE_LOG(LogFramedash, Warning, TEXT("Failed to read offline queue: %s"), *Path);
		return EReadResult::ReadFailed;
	}

	TSharedPtr<FJsonObject> RootObject;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	if (!FJsonSerializer::Deserialize(Reader, RootObject) || !RootObject.IsValid())
	{
		UE_LOG(LogFramedash, Warning, TEXT("Unreadable offline queue: %s"), *Path);
		return EReadResult::Unparseable;
	}

	double Version = 0.0;
	if (!RootObject->TryGetNumberField(TEXT("version"), Version) ||
		static_cast<int32>(Version) != PersistenceVersion)
	{
		UE_LOG(LogFramedash, Warning, TEXT("Incompatible offline queue: %s"), *Path);
		return EReadResult::Unparseable;
	}

	const TArray<TSharedPtr<FJsonValue>>* EventValues = nullptr;
	if (!RootObject->TryGetArrayField(TEXT("events"), EventValues) || !EventValues)
	{
		return EReadResult::Loaded;
	}

	const int32 EventCount = Framedash::RestorableOfflineQueueEventCount(
		EventValues->Num(), FramedashConstants::MaxPersistedEvents);
	if (EventCount < EventValues->Num())
	{
		UE_LOG(LogFramedash, Warning, TEXT("Offline queue holds %d events; only the first %d are restored: %s"),
			EventValues->Num(), EventCount, *Path);
	}
	OutEvents.Reserve(EventCount);
	for (int32 Index = 0; Index < EventCount; ++Index)
	{
		const TSharedPtr<FJsonValue>& Value = (*EventValues)[Index];
		FFramedashEvent Event;
		if (Value.IsValid() && TryReadEvent(Value->AsObject(), Event))
		{
			OutEvents.Add(MoveTemp(Event));
		}
	}

	return EReadResult::Loaded;
}
