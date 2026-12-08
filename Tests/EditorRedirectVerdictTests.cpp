// Copyright 2026 Crane Valley. All Rights Reserved.

#include "FramedashEditorEndpointSecurity.h"

#include <gtest/gtest.h>

using FramedashEditor::EvaluateEffectiveUrl;
using FramedashEditor::FRedirectVerdict;

namespace
{
constexpr const char* RequestUrl = "https://app.framedash.dev/api/v1/projects/p1/maps";
}

TEST(EditorRedirectVerdict, CrossOriginEffectiveUrl_IsRefusedAndNamesTheOrigin)
{
	const FRedirectVerdict Verdict =
		EvaluateEffectiveUrl(RequestUrl, "https://Attacker.example/collect?key=1");
	EXPECT_TRUE(Verdict.bRefused);
	EXPECT_EQ(Verdict.EffectiveOrigin, "https://attacker.example:443");
}

TEST(EditorRedirectVerdict, PortOrSchemeChange_IsRefused)
{
	EXPECT_TRUE(EvaluateEffectiveUrl(RequestUrl, "https://app.framedash.dev:8443/api").bRefused);
	const FRedirectVerdict Downgrade = EvaluateEffectiveUrl(RequestUrl, "http://app.framedash.dev/api");
	EXPECT_TRUE(Downgrade.bRefused);
	EXPECT_EQ(Downgrade.EffectiveOrigin, "http://app.framedash.dev:80");
}

TEST(EditorRedirectVerdict, SameOriginEffectiveUrl_IsAccepted)
{
	const FRedirectVerdict SamePath = EvaluateEffectiveUrl(RequestUrl, RequestUrl);
	EXPECT_FALSE(SamePath.bRefused);
	EXPECT_TRUE(SamePath.EffectiveOrigin.empty());

	EXPECT_FALSE(EvaluateEffectiveUrl(RequestUrl, "https://APP.framedash.dev:443/other/path").bRefused);
}

TEST(EditorRedirectVerdict, MissingEffectiveUrl_IsAcceptedLikeTheRuntimeTransport)
{
	EXPECT_FALSE(EvaluateEffectiveUrl(RequestUrl, "").bRefused);
}

TEST(EditorRedirectVerdict, UnreadableEffectiveUrl_IsRefusedWithoutEchoingIt)
{
	const FRedirectVerdict Userinfo =
		EvaluateEffectiveUrl(RequestUrl, "https://app.framedash.dev@evil.example/x");
	EXPECT_TRUE(Userinfo.bRefused);
	EXPECT_EQ(Userinfo.EffectiveOrigin, "an unrecognized address");

	const FRedirectVerdict Scheme = EvaluateEffectiveUrl(RequestUrl, "ftp://app.framedash.dev/x");
	EXPECT_TRUE(Scheme.bRefused);
	EXPECT_EQ(Scheme.EffectiveOrigin, "an unrecognized address");
}
