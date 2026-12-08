// Copyright 2026 Crane Valley. All Rights Reserved.

#pragma once

#include <string>
#include <string_view>

namespace FramedashEditor
{
	std::string ExtractUrlHost(std::string_view Url);
	bool IsEndpointSecure(std::string_view Url);
	bool IsCrossOriginRedirect(std::string_view ConfiguredUrl, std::string_view EffectiveUrl);
	bool IsSameOrigin(std::string_view FirstUrl, std::string_view SecondUrl);

	struct FRedirectVerdict
	{
		bool bRefused = false;
		std::string EffectiveOrigin;
	};

	// libcurl follows redirects and repeats X-API-Key; as in the runtime transport, the final URL is checked afterwards.
	FRedirectVerdict EvaluateEffectiveUrl(std::string_view RequestUrl, std::string_view EffectiveUrl);

	constexpr std::string_view DefaultApiBaseUrl = "https://app.framedash.dev";

	struct FRequestTarget
	{
		std::string BaseUrl;
		std::string ApiKey;
		bool bEnvironmentKeyRefused = false;
	};

	// Anyone who can change the project can change its settings file; the environment key only follows a destination the same machine chose.
	FRequestTarget ResolveRequestTarget(
		std::string_view ConfiguredReadApiKey,
		std::string_view EnvironmentReadApiKey,
		std::string_view ConfiguredApiBaseUrl,
		std::string_view EnvironmentApiBaseUrl);
}
