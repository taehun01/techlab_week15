#pragma once

#include "Core/Types.h"
#include "Math/Vector.h"
#include "Math/Rotator.h"
#include "Math/Matrix.h"
#include "Math/Frustum.h"
#include "Math/Rect.h"
#include "Render/RenderPacket.h"
#include "Render/PostProcess/FinalPostProcessSettings.h"
#include <algorithm>

class AActor;

// Immutable description of one camera view for the duration of a render.
struct FSceneView
{
	int32 ViewIndex = 0;
	FVector ViewLocation{};
	FRotator ViewRotation{};
	FVector ViewForward{};
	FMatrix ViewMatrix = FMatrix::Identity;
	FMatrix ProjectionMatrix = FMatrix::Identity;
	FMatrix ViewProjectionMatrix = FMatrix::Identity;
	FFrustumPlanes Frustum{};
	FFrustumCorners FrustumCorners;
	FRect ViewRect{};
	float FieldOfView = 60.0f;
	float AspectRatio = 16.0f / 9.0f;
	float NearClip = 10.0f;
	float FarClip = 1000000.0f;
	float OrthoWidth = 1000.0f;
	uint32 DirectionalShadowCascadeLimit = 0;
	bool bIsPerspective = true;
	bool bIsWireframe = false;
	bool bGameView = false;
	const AActor* FirstPersonPropOwner = nullptr;
	EMaterialRenderStyle PhotoFilterStyle = EMaterialRenderStyle::Default;
	FRect PhotoFilterRect{};

	FLinearColor OverlayColor{0.0f, 0.0f, 0.0f, 0.0f}; // rgb = 페이드 색, a = FadeAmount
	float LetterboxAmount = 0.0f;                      // 0~1 진행도
	float LetterboxAspect = 2.39f;                     // 목표 화면비
	float VignetteIntensity = 0.0f;

	FFinalPostProcessSettings FinalPostProcessSettings;

	bool NeedsCameraOverlay(bool bVignette, bool bOverlay) const
	{
		// 물리 렌즈 비네팅(LensVignetteAmount)도 같은 오버레이 패스가 그린다
		return (bOverlay && (OverlayColor.A > 0.0f || LetterboxAmount > 0.0f)) ||
		       (bVignette && (VignetteIntensity > 0.0f || (bIsPerspective && FinalPostProcessSettings.LensVignetteAmount > 0.0f)));
	}

	FViewContext ToViewContext() const
	{
		FViewContext Context{};
		Context.ViewIndex = ViewIndex;
		Context.Width = static_cast<uint32>(ViewRect.Width);
		Context.Height = static_cast<uint32>(ViewRect.Height);
		Context.CameraPosition = ViewLocation;
		Context.CameraForward = ViewForward;
		Context.ViewProjection = ViewProjectionMatrix;
		Context.NearZ = NearClip;
		Context.bOrthographic = !bIsPerspective;
		Context.bGameView = bGameView;
		Context.FirstPersonPropOwner = FirstPersonPropOwner;
		const float ScaleX = ProjectionMatrix.M[1][0];
		const float ScaleY = ProjectionMatrix.M[2][1];
		Context.ProjectionScaleSquared = std::max(ScaleX * ScaleX, ScaleY * ScaleY);
		Context.Prepare();
		return Context;
	}
};
