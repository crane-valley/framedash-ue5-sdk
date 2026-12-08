// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashEditorEndpointSecurity.h"

#include <gtest/gtest.h>

using FramedashEditor::FRequestTarget;
using FramedashEditor::IsSameOrigin;
using FramedashEditor::ResolveRequestTarget;

TEST(EditorIsSameOrigin, ComparesSchemeHostAndPortOnly)
{
	EXPECT_TRUE(IsSameOrigin("https://app.framedash.dev", "https://APP.FRAMEDASH.DEV:443/api/v1"));
	EXPECT_TRUE(IsSameOrigin("http://localhost", "http://localhost:80"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev", "https://app.framedash.dev.evil.example"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev", "https://app.framedash.dev@evil.example"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev", "https://evil.example\\@app.framedash.dev"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev", "https://app.framedash.dev:8443"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev", "https://app.framedash.dev:443x"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev", "http://app.framedash.dev"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev", "app.framedash.dev"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev", ""));
	EXPECT_FALSE(IsSameOrigin("", "https://app.framedash.dev"));
}

TEST(EditorIsSameOrigin, ComparesPortsAsNumbers)
{
	EXPECT_TRUE(IsSameOrigin("https://app.framedash.dev", "https://app.framedash.dev:0443"));
	EXPECT_TRUE(IsSameOrigin("https://app.framedash.dev:00443", "https://app.framedash.dev:443/x"));
	EXPECT_TRUE(IsSameOrigin("http://localhost:080", "http://localhost"));
	EXPECT_TRUE(IsSameOrigin("https://[::1]:0443", "https://[::1]"));
	EXPECT_TRUE(IsSameOrigin("https://app.framedash.dev:8443", "https://app.framedash.dev:08443"));
	EXPECT_TRUE(IsSameOrigin("https://app.framedash.dev:65535", "https://app.framedash.dev:65535"));
}

TEST(EditorIsSameOrigin, RejectsAPortThatIsNotANumberFrom1To65535)
{
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev", "https://app.framedash.dev:"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev:", "https://app.framedash.dev:"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev:0", "https://app.framedash.dev:0"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev:65536", "https://app.framedash.dev:65536"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev:+443", "https://app.framedash.dev"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev:-443", "https://app.framedash.dev:-443"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev:\xEF\xBC\x94\xEF\xBC\x94\xEF\xBC\x93", "https://app.framedash.dev"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev:99999999999999999999443", "https://app.framedash.dev"));
	EXPECT_FALSE(IsSameOrigin("https://app.framedash.dev:443:1", "https://app.framedash.dev"));
}

TEST(EditorRequestTarget, EnvironmentKeyAndDefaultOrigin_SendsKey)
{
	const FRequestTarget Plain =
		ResolveRequestTarget("", " environment-key ", "https://app.framedash.dev", "");
	EXPECT_EQ(Plain.BaseUrl, "https://app.framedash.dev");
	EXPECT_EQ(Plain.ApiKey, "environment-key");
	EXPECT_FALSE(Plain.bEnvironmentKeyRefused);

	const FRequestTarget Spelled =
		ResolveRequestTarget("  ", "environment-key", " https://APP.Framedash.dev:443/ ", "");
	EXPECT_EQ(Spelled.BaseUrl, "https://APP.Framedash.dev:443");
	EXPECT_EQ(Spelled.ApiKey, "environment-key");
	EXPECT_FALSE(Spelled.bEnvironmentKeyRefused);
}

TEST(EditorRequestTarget, EnvironmentKeyAndSettingsBaseUrl_WithholdsKey)
{
	const char* const SettingsUrls[] = {
		"https://self-hosted.example",
		"https://app.framedash.dev.evil.example",
		"https://app.framedash.dev@evil.example",
		"https://evil.example/app.framedash.dev",
		"https://app.framedash.dev:8443",
		"http://app.framedash.dev",
		"http://localhost:3000",
		"not a url",
	};
	for (const auto& SettingsUrl : SettingsUrls)
	{
		const FRequestTarget Target =
			ResolveRequestTarget("", "environment-key", SettingsUrl, "");
		EXPECT_EQ(Target.BaseUrl, SettingsUrl);
		EXPECT_TRUE(Target.ApiKey.empty()) << SettingsUrl;
		EXPECT_TRUE(Target.bEnvironmentKeyRefused) << SettingsUrl;
	}
}

TEST(EditorRequestTarget, EnvironmentKeyAndEnvironmentBaseUrl_SendsKey)
{
	const FRequestTarget Target = ResolveRequestTarget(
		"", "environment-key", "https://from-settings.example", " https://self-hosted.example/ ");
	EXPECT_EQ(Target.BaseUrl, "https://self-hosted.example");
	EXPECT_EQ(Target.ApiKey, "environment-key");
	EXPECT_FALSE(Target.bEnvironmentKeyRefused);
}

TEST(EditorRequestTarget, TypedKeyAndSettingsBaseUrl_SendsKey)
{
	const FRequestTarget Target = ResolveRequestTarget(
		" typed-key ", "environment-key", "https://self-hosted.example//", "");
	EXPECT_EQ(Target.BaseUrl, "https://self-hosted.example");
	EXPECT_EQ(Target.ApiKey, "typed-key");
	EXPECT_FALSE(Target.bEnvironmentKeyRefused);
}

TEST(EditorRequestTarget, EnvironmentBaseUrl_OverridesSettingsForTypedKey)
{
	const FRequestTarget Target = ResolveRequestTarget(
		"typed-key", "", "https://from-settings.example", "https://from-environment.example");
	EXPECT_EQ(Target.BaseUrl, "https://from-environment.example");
	EXPECT_EQ(Target.ApiKey, "typed-key");
}

TEST(EditorRequestTarget, NoKey_IsNotReportedAsRefusal)
{
	const FRequestTarget Target =
		ResolveRequestTarget("", "", "https://self-hosted.example", "");
	EXPECT_TRUE(Target.ApiKey.empty());
	EXPECT_FALSE(Target.bEnvironmentKeyRefused);
}
