#pragma once

#include "Camera/PlayerCameraManager.h"
#include "Core/EngineString.h"
#include "Core/Types.h"
#include "GameFramework/Actor.h"
#include "Render/RenderEnums.h"
#include "PhotoCaptureCamera.generated.h"

class FLineBatcher;
class USceneComponent;
class UStaticMeshComponent;
struct FSceneRenderOptions;

UENUM()
enum class EPhotoAspectPreset : uint8
{
	Landscape3x2,
	Portrait3x4,
	Custom
};

UENUM()
enum class EPhotoBackdropStyle : uint8
{
	Default,
	Grayscale,
	Painterly,
	Sketch,
	PixelArt
};

// 에디터 씬에서 구도를 잡아 원본 씬을 훼손하지 않고 .kphoto 사진 에셋과 분리 PNG를 구워내는 비파괴 촬영 도구 (#53)
UCLASS()
class APhotoCaptureCameraActor : public AActor
{
	GENERATED_BODY()

public:
	APhotoCaptureCameraActor();
	~APhotoCaptureCameraActor() override = default;

	void BeginPlay() override;
	void DrawEditorDebug(FLineBatcher* LineBatcher, bool bSelected) const override;

	// 저장할 .kphoto 사진 에셋 경로 (PNG 경로는 이 경로에서 자동 파생된다)
	UPROPERTY(EditAnywhere)
	FString OutputAssetPath = "Content/PhotoPuzzle/NewPhoto.kphoto";

	// 촬영 종횡비 프리셋 (3:2 가로, 3:4 하프프레임 세로, 커스텀)
	UPROPERTY(EditAnywhere)
	EPhotoAspectPreset AspectPreset = EPhotoAspectPreset::Landscape3x2;

	// AspectPreset이 Custom일 때 사용할 가로/세로 비율
	UPROPERTY(EditAnywhere, meta = (ClampMin = 0.25, ClampMax = 4.0, Delta = 0.05))
	float CustomAspect = 1.5f;

	// 전경 조각을 추출할 최대 깊이 (cm)
	UPROPERTY(EditAnywhere, meta = (ClampMin = 50.0, ClampMax = 50000.0, Delta = 25.0))
	float CaptureMaxDepth = 2000.0f;

	// 베이크 PNG 가로 해상도 (px)
	UPROPERTY(EditAnywhere, meta = (ClampMin = 128, ClampMax = 2048, Delta = 64))
	int32 CaptureWidth = 1024;

	// true면 전경 촬영 대상을 임시로 숨긴 2패스 렌더링으로 배경판 PNG 및 메시를 함께 생성한다
	UPROPERTY(EditAnywhere)
	bool bIncludeBackdrop = false;

	// 크롭 전 기준 카메라의 수직 화각 (도, 기본 60도)
	UPROPERTY(EditAnywhere, meta = (ClampMin = 20.0, ClampMax = 120.0, Delta = 1.0))
	float CaptureFOV = 60.0f;

	// true면 흑백 필터(Grayscale)를 썸네일·배경판 PNG 및 추출된 조각·액터에 적용한다
	UPROPERTY(EditAnywhere)
	bool bCaptureGrayscale = false;

	// bIncludeBackdrop이 true일 때 배경판(하늘·원경) 캡처에 적용할 렌더 스타일 (bCaptureGrayscale이 true면 Grayscale 우선)
	UPROPERTY(EditAnywhere)
	EPhotoBackdropStyle BackdropFilterStyle = EPhotoBackdropStyle::Default;

	// true면 촬영 카메라의 -Roll을 RequiredPlacementRoll로 저장해 배치 시 수직 정렬을 강제한다
	UPROPERTY(EditAnywhere)
	bool bRequireUprightPlacement = false;

	// 촬영 절두체 근평면 거리 (cm)
	UPROPERTY(EditAnywhere, meta = (ClampMin = 1.0, ClampMax = 500.0, Delta = 1.0))
	float NearClip = 10.0f;

	// 선택되지 않았을 때도 에디터 뷰포트에 촬영 절두체 와이어프레임을 표시할지 여부
	UPROPERTY(EditAnywhere)
	bool bDrawFrustumAlways = true;

	float GetEffectiveAspect() const;
	float GetCroppedVerticalFovDeg() const;
	void GetCaptureResolution(uint32& OutWidth, uint32& OutHeight) const;
	FString GetNormalizedOutputAssetPath() const;
	FString GetDerivedThumbnailPath() const;
	FString GetDerivedBackdropTexturePath() const;
	EMaterialRenderStyle GetEffectiveBackdropFilterStyle() const;
	FMinimalViewInfo BuildCaptureView(float FarClip = 100000.0f) const;

	void SnapToView(const FVector& Location, const FRotator& Rotation);
	bool BakePhoto(FString* OutError = nullptr, const FSceneRenderOptions* BaseRenderOptions = nullptr);

	const FString& GetLastBakeStatus() const { return LastBakeStatus; }
	bool WasLastBakeSuccess() const { return bLastBakeSuccess; }

private:
	float GetCaptureAspectForResolution() const;

	USceneComponent* CameraRoot = nullptr;
	UStaticMeshComponent* CameraMeshComponent = nullptr;
	FString LastBakeStatus;
	bool bLastBakeSuccess = false;
};
