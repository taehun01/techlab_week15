#pragma once

#include "Core/Types.h"
#include "Math/Rect.h"

#include <atomic>
#include <filesystem>
#include <functional>

class FTexture2D;
class UTexture2D;
struct FSceneView;

struct FPhotoFrame
{
	uint32 X, Y, Width, Height;
	static FPhotoFrame Centered(uint32 ScreenWidth, uint32 ScreenHeight, float HeightFraction, float Aspect);
	// 크롭 프레임을 렌더링 화면의 픽셀 단위 사각형으로 변환한다.
	FRect ToRect() const { return {static_cast<float>(X), static_cast<float>(Y), static_cast<float>(Width), static_cast<float>(Height)}; }
};

// 다음 렌더 프레임에서 뷰파인더 영역을 잘라 PNG로 저장하거나 게임용 텍스처로 전달한다.
// 사진 모드 인스턴스가 요청을 소유하고, 해당 뷰포트만 처리한다.
class FPhotoCapture
{
public:
	using FOnPhotoReady = std::function<void(UTexture2D*, const FSceneView&, const FPhotoFrame&)>;

	// FrameHeightFraction: 화면 높이 대비 프레임 높이, FrameAspect: 프레임 가로/세로
	void Request(float FrameHeightFraction, float FrameAspect);
	// The receiver owns the transient texture. A null texture reports capture failure.
	void Request(float FrameHeightFraction, float FrameAspect, FOnPhotoReady OnReady);
	void Cancel() { bPending = false; OnPhotoReady = {}; }
	// 다음 렌더 프레임에서 처리할 촬영 요청이 있는지 확인한다.
	bool HasPendingCapture() const { return bPending; }

	// UI를 그리기 직전에 부른다. View는 FinalColor를 그린 카메라다.
	void ExecutePending(FTexture2D* FinalColor, const FSceneView& View);
	void ExecutePending(FTexture2D* FinalColor, const FSceneView& View, bool bGrayscale);

	// GPU 렌더 타겟 텍스처에서 지정 크롭 영역을 읽어 새 UTexture2D로 생성한다.
	static UTexture2D* CreateCroppedTexture(FTexture2D* Source, const FPhotoFrame& Frame, bool bGrayscale = false);

	// 지금까지 파일로 저장을 끝낸 장 수 (저장은 다른 스레드에서 끝난다)
	static uint32 GetSavedCount() { return SavedCount.load(); }

	// 오프스크린 렌더 타겟 텍스처를 즉시 PNG 파일로 저장한다 (시각 검증·디버그용)
	static bool SaveTextureToPNG(FTexture2D* FinalColor, const std::filesystem::path& OutPath);

	// RGBA 픽셀 버퍼나 GPU/UTexture2D 텍스처를 지정 경로에 PNG로 동기 저장한다 (임시 파일 기록 후 원자적 교체)
	static bool SaveRgbaPixelsToPng(const std::filesystem::path& Path, uint32 Width, uint32 Height,
		const uint8* RgbaPixels, uint32 RowPitch = 0, bool bForceOpaqueAlpha = false);
	static bool SaveTextureToPng(FTexture2D* Texture, const std::filesystem::path& Path,
		const FPhotoFrame* CropFrame = nullptr, bool bGrayscale = false);
	static bool SaveTextureToPng(UTexture2D* Texture, const std::filesystem::path& Path);

private:
	bool bPending = false;
	float PendingFrameHeight = 1.0f;
	float PendingFrameAspect = 1.5f;
	FOnPhotoReady OnPhotoReady;
	static inline std::atomic<uint32> SavedCount{ 0 };
};
