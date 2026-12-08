// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashEditorHttpClient.h"

#include "HAL/PlatformMisc.h"
#include "FramedashEditor.h"
#include "FramedashEditorEndpointSecurity.h"
#include "FramedashEditorLogic.h"
#include "FramedashEditorSettings.h"

#include "GenericPlatform/GenericPlatformHttp.h"
#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/EngineVersionComparison.h"

#include <string>

namespace
{
	bool bEnvironmentKeyRefusalLogged = false;

	std::string ToUtf8String(const FString& Value)
	{
		const FTCHARToUTF8 Utf8(*Value);
		return std::string(Utf8.Get(), static_cast<std::size_t>(Utf8.Length()));
	}

	bool IsAllowedDays(int32 Days)
	{
		return Days == 1 || Days == 7 || Days == 14 || Days == 30;
	}

	bool IsAllowedCellSize(int32 CellSize)
	{
		return CellSize == 5 || CellSize == 10 || CellSize == 25 || CellSize == 50;
	}

}

FFramedashEditorHttpClient::~FFramedashEditorHttpClient()
{
	Shutdown();
}

void FFramedashEditorHttpClient::FetchMaps(
	const UFramedashEditorSettings& Settings,
	FMapsCallback Callback)
{
	FString BaseUrl;
	FString ApiKey;
	FString ProjectId;
	FString Error;
	if (!PrepareRequest(Settings, BaseUrl, ApiKey, ProjectId, Error))
	{
		Callback(false, {}, Error);
		return;
	}

	const FString Url = FString::Printf(
		TEXT("%s/api/v1/projects/%s/maps"),
		*BaseUrl,
		*FGenericPlatformHttp::UrlEncode(ProjectId));
	StartGet(Url, ApiKey,
		[Callback = MoveTemp(Callback)](
			bool bConnected,
			int32 StatusCode,
			FString&& Body,
			const FString& RequestError) mutable
		{
			FString ResponseError;
			if (!FramedashEditor::ValidateHttpResponse(
				bConnected,
				StatusCode,
				Body,
				RequestError,
				ResponseError))
			{
				Callback(false, {}, ResponseError);
				return;
			}

			TArray<FramedashEditor::FMapInfo> Maps;
			FString ParseError;
			if (!FramedashEditor::ParseMapsResponse(Body, Maps, ParseError))
			{
				Callback(false, {}, ParseError);
				return;
			}
			Callback(true, MoveTemp(Maps), FString());
		});
}

void FFramedashEditorHttpClient::FetchHeatmap(
	const UFramedashEditorSettings& Settings,
	const FString& MapId,
	FHeatmapCallback Callback)
{
	FString BaseUrl;
	FString ApiKey;
	FString ProjectId;
	FString Error;
	if (!PrepareRequest(Settings, BaseUrl, ApiKey, ProjectId, Error))
	{
		Callback(false, {}, Error);
		return;
	}
	if (MapId.IsEmpty())
	{
		Callback(false, {}, TEXT("Select a map before fetching heatmap data."));
		return;
	}
	if (!IsAllowedDays(Settings.Days))
	{
		Callback(false, {}, TEXT("Days must be one of 1, 7, 14, or 30."));
		return;
	}
	if (!IsAllowedCellSize(Settings.CellSize))
	{
		Callback(false, {}, TEXT("Cell size must be one of 5, 10, 25, or 50."));
		return;
	}

	FString Url = FString::Printf(
		TEXT("%s/api/v1/projects/%s/heatmap?mapId=%s&cellSize=%d&days=%d&includeZ=true"),
		*BaseUrl,
		*FGenericPlatformHttp::UrlEncode(ProjectId),
		*FGenericPlatformHttp::UrlEncode(MapId),
		Settings.CellSize,
		Settings.Days);
	if (!Settings.EventNameFilter.IsEmpty())
	{
		Url += TEXT("&eventName=") + FGenericPlatformHttp::UrlEncode(Settings.EventNameFilter);
	}

	StartGet(Url, ApiKey,
		[Callback = MoveTemp(Callback)](
			bool bConnected,
			int32 StatusCode,
			FString&& Body,
			const FString& RequestError) mutable
		{
			FString ResponseError;
			if (!FramedashEditor::ValidateHttpResponse(
				bConnected,
				StatusCode,
				Body,
				RequestError,
				ResponseError))
			{
				Callback(false, {}, ResponseError);
				return;
			}

			TArray<FramedashEditor::FHeatmapCell> Cells;
			FString ParseError;
			if (!FramedashEditor::ParseHeatmapResponse(Body, Cells, ParseError))
			{
				Callback(false, {}, ParseError);
				return;
			}
			Callback(true, MoveTemp(Cells), FString());
		});
}

void FFramedashEditorHttpClient::Shutdown()
{
	if (bShuttingDown)
	{
		return;
	}
	bShuttingDown = true;
	for (const auto& Request : ActiveRequests)
	{
		if (Request.IsValid())
		{
			Request->OnProcessRequestComplete().Unbind();
			Request->CancelRequest();
		}
	}
	ActiveRequests.Reset();
}

bool FFramedashEditorHttpClient::PrepareRequest(
	const UFramedashEditorSettings& Settings,
	FString& OutBaseUrl,
	FString& OutApiKey,
	FString& OutProjectId,
	FString& OutError) const
{
	if (bShuttingDown)
	{
		OutError = TEXT("Framedash editor client is shutting down.");
		return false;
	}

	const FramedashEditor::FRequestTarget Target = FramedashEditor::ResolveRequestTarget(
		ToUtf8String(Settings.ReadApiKey.TrimStartAndEnd()),
		ToUtf8String(
			FPlatformMisc::GetEnvironmentVariable(TEXT("FRAMEDASH_ANALYTICS_API_KEY")).TrimStartAndEnd()),
		ToUtf8String(Settings.ApiBaseUrl.TrimStartAndEnd()),
		ToUtf8String(
			FPlatformMisc::GetEnvironmentVariable(TEXT("FRAMEDASH_API_BASE_URL")).TrimStartAndEnd()));
	OutBaseUrl = FString(UTF8_TO_TCHAR(Target.BaseUrl.c_str()));
	OutApiKey = FString(UTF8_TO_TCHAR(Target.ApiKey.c_str()));
	OutProjectId = Settings.ProjectId.TrimStartAndEnd();
	if (OutBaseUrl.IsEmpty())
	{
		OutError = TEXT("Configure the Framedash API base URL in Editor Preferences.");
		return false;
	}

	const FTCHARToUTF8 Utf8Url(*OutBaseUrl);
	if (!FramedashEditor::IsEndpointSecure(
			std::string_view(Utf8Url.Get(), static_cast<std::size_t>(Utf8Url.Length()))))
	{
		OutError = TEXT("The API base URL is not secure. Use HTTPS, or HTTP only for canonical localhost.");
		return false;
	}
	if (Target.bEnvironmentKeyRefused)
	{
		OutError = TEXT("FRAMEDASH_ANALYTICS_API_KEY is not sent to an API base URL that comes from project settings. Enter the read API key in Editor Preferences, or set FRAMEDASH_API_BASE_URL to the base URL before launching Unreal Editor.");
		if (!bEnvironmentKeyRefusalLogged)
		{
			bEnvironmentKeyRefusalLogged = true;
			UE_LOG(LogFramedashEditor, Warning, TEXT("%s"), *OutError);
		}
		return false;
	}
	if (OutApiKey.IsEmpty())
	{
		OutError = TEXT("Configure an analytics:read API key in Editor Preferences or set FRAMEDASH_ANALYTICS_API_KEY before launching Unreal Editor.");
		return false;
	}
	if (OutProjectId.IsEmpty())
	{
		OutError = TEXT("Configure a Framedash project ID in Editor Preferences.");
		return false;
	}
	return true;
}

void FFramedashEditorHttpClient::StartGet(
	const FString& Url,
	const FString& ApiKey,
	FResponseCallback Callback)
{
	if (bShuttingDown)
	{
		Callback(false, 0, FString(), FString());
		return;
	}

	const FHttpRequestRef Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(Url);
	Request->SetVerb(TEXT("GET"));
	Request->SetHeader(TEXT("Accept"), TEXT("application/json, application/problem+json"));
	Request->SetHeader(TEXT("X-API-Key"), ApiKey);

	const TWeakPtr<FFramedashEditorHttpClient> WeakSelf = AsShared();
	Request->OnProcessRequestComplete().BindLambda(
		[WeakSelf, Callback, Url](
			FHttpRequestPtr CompletedRequest,
			FHttpResponsePtr Response,
			bool bConnectedSuccessfully) mutable
		{
			const TSharedPtr<FFramedashEditorHttpClient> Self = WeakSelf.Pin();
			if (!Self.IsValid() || Self->bShuttingDown)
			{
				return;
			}
			Self->RemoveRequest(CompletedRequest);

#if !UE_VERSION_OLDER_THAN(5, 4, 0)
			const FString EffectiveUrl = CompletedRequest.IsValid()
				? CompletedRequest->GetEffectiveURL()
				: FString();
			if (!EffectiveUrl.IsEmpty() && Url != EffectiveUrl)
			{
				const FramedashEditor::FRedirectVerdict Verdict = FramedashEditor::EvaluateEffectiveUrl(
					ToUtf8String(Url), ToUtf8String(EffectiveUrl));
				if (Verdict.bRefused)
				{
					UE_LOG(LogFramedashEditor, Error,
						TEXT("The Framedash API redirected the heatmap request to %s. The engine HTTP stack repeats X-API-Key to a redirect target, so the analytics read key may have been sent there; rotate it. The response was discarded."),
						UTF8_TO_TCHAR(Verdict.EffectiveOrigin.c_str()));
					Callback(false, 0, FString(),
						TEXT("Framedash request was redirected to another origin; the response was discarded and the analytics read key may have been exposed. Rotate the key (see the Output Log)."));
					return;
				}
			}
#endif

			const int32 StatusCode = Response.IsValid() ? Response->GetResponseCode() : 0;
			FString Body = Response.IsValid() ? Response->GetContentAsString() : FString();
			Callback(bConnectedSuccessfully && Response.IsValid(), StatusCode, MoveTemp(Body), FString());
		});

	ActiveRequests.Add(Request);
	if (!Request->ProcessRequest())
	{
		Request->OnProcessRequestComplete().Unbind();
		RemoveRequest(Request);
		Callback(false, 0, FString(), FString());
	}
}

void FFramedashEditorHttpClient::RemoveRequest(const FHttpRequestPtr& Request)
{
	ActiveRequests.Remove(Request);
}
