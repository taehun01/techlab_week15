#pragma once

#include "Containers/Array.h"
#include "Core/Types.h"
#include "UObject/WeakObjectPtr.h"

#include <functional>

class AActor;
class APortalActor;
class UPrimitiveComponent;
class UTexture2D;
class UWorld;
struct FFrustumPlanes;
struct FPhotoFrame;
struct FSceneRenderOptions;
struct FSceneView;

namespace PhotoBackdropCapture
{
	struct FPortalBackdropClassification
	{
		bool bHideInBackdrop = false;
		bool bCloneActor = false;
	};

	// 촬영 볼륨과 순간이동기(APortalActor)의 교차·가시성을 판정하여
	// 배경판 전경 숨김 여부(bPhotoCaptureTarget 무관)와 복제 여부(ADR 0006)를 반환한다.
	FPortalBackdropClassification ClassifyPortalForCapture(const APortalActor& Portal, const FFrustumPlanes& Volume);

	// 월드 내 촬영 볼륨에 포함된 순간이동기를 배경판 전경 숨김 목록에 추가한다.
	void CollectPortalForegroundActors(
		const UWorld& World,
		const FFrustumPlanes& Volume,
		TArray<TWeakObjectPtr<AActor>>& OutForegroundActors);

	// TWeakObjectPtr<AActor> 목록에서 살아 있고 파괴 대기 중이 아닌 전경 액터를 순서대로 중복 없이 수집한다.
	TArray<AActor*> CollectForegroundActors(const UWorld* World, const TArray<TWeakObjectPtr<AActor>>& RawActors);

	// 배경판 오프스크린 렌더 동안 전경 액터의 모든 UPrimitiveComponent 가시성을 임시 숨기고,
	// 스코프 종료 시 원래의 IsVisible/IsHiddenInGame 상태를 정확히 복원한다.
	class FScopedHideForegroundActors
	{
	public:
		FScopedHideForegroundActors(UWorld* InWorld, const TArray<AActor*>& InActors);
		~FScopedHideForegroundActors();

		FScopedHideForegroundActors(const FScopedHideForegroundActors&) = delete;
		FScopedHideForegroundActors& operator=(const FScopedHideForegroundActors&) = delete;
		FScopedHideForegroundActors(FScopedHideForegroundActors&&) = delete;
		FScopedHideForegroundActors& operator=(FScopedHideForegroundActors&&) = delete;

	private:
		struct FComponentBackup
		{
			TWeakObjectPtr<UPrimitiveComponent> Primitive;
			bool bVisible = true;
			bool bHiddenInGame = false;
		};

		UWorld* World = nullptr;
		TArray<FComponentBackup> Backups;
	};

	// 전경 액터가 없으면 오프스크린 렌더 패스를 생략하고 PrimaryTexture를 배경판으로 재사용한다.
	// 전경 액터가 있으면 RAII로 전경을 숨긴 상태에서 OffscreenRenderPass를 실행한 뒤 가시성을 즉시 원복한다.
	TSharedPtr<UTexture2D> ResolveBackdropWithHiddenForeground(
		UWorld* World,
		const TArray<TWeakObjectPtr<AActor>>& RawForegroundActors,
		const TSharedPtr<UTexture2D>& PrimaryTexture,
		const std::function<TSharedPtr<UTexture2D>()>& OffscreenRenderPass);

	// 촬영 시점 뷰 파라미터와 크롭 프레임을 그대로 사용해 전경이 숨겨진 깨끗한 배경판 텍스처를 오프스크린 1패스로 생성한다.
	TSharedPtr<UTexture2D> CaptureOffscreenBackdrop(
		UWorld& World,
		const FSceneView& CaptureView,
		const FPhotoFrame& CropFrame,
		const TArray<TWeakObjectPtr<AActor>>& RawForegroundActors,
		const TSharedPtr<UTexture2D>& PrimaryTexture,
		const FSceneRenderOptions* BaseRenderOptions = nullptr,
		bool bGrayscale = false);
}
