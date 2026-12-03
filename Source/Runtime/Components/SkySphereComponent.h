#pragma once
#include "SceneComponent.h"
#include "Render/Texture2D.h"
#include "SkySphereComponent.generated.h"

// 레벨별 하늘 배경을 지정한다. 등장방형 파노라마 텍스처(.hdr/.png/.dds) 한 장을 쓴다.
// 월드에 이 컴포넌트가 없거나 텍스처가 비어 있으면 렌더러의 기본 하늘(Sky.hdr)을 쓴다.
UCLASS()
class USkySphereComponent final : public USceneComponent
{
	GENERATED_BODY()

public:
	USkySphereComponent() = default;
	~USkySphereComponent() override = default;

	UTexture2D* GetPanorama() const { return Panorama; }
	void SetPanorama(UTexture2D* InTexture) { Panorama = InTexture; }

private:
	UPROPERTY(EditAnywhere)
	UTexture2D* Panorama = nullptr;
};
