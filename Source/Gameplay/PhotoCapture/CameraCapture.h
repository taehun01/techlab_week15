#pragma once

#include "Math/Frustum.h"
#include "Math/Transform.h"

class AActor;
class UMaterial;
class UPrimitiveComponent;
class UStaticMesh;
class UWorld;
struct FPhotoFrame;
struct FSceneView;

// 사진 촬영 (1) 단계: 카메라 View Frustum 기준 물체 판정
//   1. 사진 프레임 영역의 네 꼭짓점을 VP 역행렬로 월드 방향으로 바꾸고, 사진용 Near/Far 거리에서 꼭짓점 8개를 만든다
//   2. 꼭짓점으로 평면 6개(법선은 안쪽)를 만든다. 규약은 Math/Frustum.h와 같다: dot(N, P) + Distance >= 0 이면 안쪽
//   3. 셔터를 누르면 모든 StaticMeshComponent를 AABB-Frustum으로 판정해 내부 / 걸침 / 밖으로 나눈다
//      - bPhotoCapture(Camera)가 꺼진 것, 플레이어·컨트롤러에 붙은 것은 판정하지 않는다
//      - bPhotoSlice(Slice)가 꺼진 것은 걸침 없이 AABB 중심이 안이면 내부, 아니면 밖
//   4. 내부·걸침 후보만 Ray로 가시성을 확인한다. 카메라에서 한 점도 보이지 않으면 가려진 것으로 빼낸다
//      - 프레임 격자 Ray: 화면 속 사진 영역을 고르게 쏴서 맞은 컴포넌트 (큰 벽·바닥처럼 표본점이 사진 밖에 있는 물체용)
//      - 표본점 Ray: 로컬 AABB 안쪽 27점 중 사진 안에 있는 점으로 쏴서 그 물체가 처음 맞으면 보임
//   5. 보이는 물체를 찍은 순간 값으로 복사해 FCameraCapture에 저장한다

// 물체가 사진과 어떤 관계인지
enum class EPhotoCaptureState : uint8
{
	Outside,  // 사진 밖
	Partial,  // 사진에 걸침 (다음 단계에서 잘린다)
	Inside,   // 사진 내부 (통째로 담긴다)
};

const char* ToString(EPhotoCaptureState State);

// 찍은 순간의 카메라. 놓을 때 같은 모양의 Frustum을 다시 만드는 데 쓴다
struct FCaptureCameraState
{
	FVector Location;
	FRotator Rotation;
	FVector Forward;
	FMatrix ViewProjection;

	// 사진 프레임의 네 꼭짓점 NDC (왼위, 오른위, 오른아래, 왼아래)
	FVector2 FrameNdc[4];
	float PhotoNear = 0.0f;
	float PhotoFar = 0.0f;

	// 월드 꼭짓점 8개: 0~3 Near (왼위, 오른위, 오른아래, 왼아래), 4~7 Far (같은 순서)
	FVector Corners[8];
	// 0 Near, 1 Far, 2 Top, 3 Right, 4 Bottom, 5 Left. 법선은 모두 안쪽
	FFrustumPlanes Planes;

	FTransform GetCameraTransform() const { return FTransform(Rotation, Location); }
};

// 사진에 담긴 물체 하나. 액터를 가리키지 않고 찍은 순간 값을 복사해 둔다
struct FCapturedObject
{
	FString SourceName;                  // 디버그용: 원본 액터 이름
	UStaticMesh* Mesh = nullptr;         // 공유 에셋
	TArray<UMaterial*> Materials;        // 컴포넌트가 실제로 쓰던 머티리얼 (오버라이드 포함)
	FTransform WorldTransform;           // 찍은 순간의 월드 Transform
	FTransform CameraRelativeTransform;  // 카메라 기준 Transform. 놓을 때 지금 카메라에 대입한다
	FBox WorldBounds;
	EPhotoCaptureState CaptureState = EPhotoCaptureState::Inside;
	bool bSlice = true;                  // 원본의 bPhotoSlice
	bool bSimulatePhysics = false;       // 놓을 때 물리를 켤지
};

struct FCameraCapture
{
	FCaptureCameraState Camera;
	TArray<FCapturedObject> Objects;     // 내부·걸침만

	int32 NumInside = 0;
	int32 NumPartial = 0;
	int32 NumOutside = 0;
	int32 NumOccluded = 0;               // Frustum 안이지만 다른 물체에 완전히 가려짐
	int32 NumIgnored = 0;                // Camera 플래그가 꺼졌거나 제외 대상
	TArray<FBox> OutsideBounds;          // 디버그 표시용. 저장 대상은 아니다
	TArray<FBox> OccludedBounds;         // 디버그 표시용
};

namespace CameraCapture
{
	// 촬영한 화면(View)과 사진 프레임으로 사진 Frustum을 만든다. Near/Far는 카메라 전방 축 기준 거리(cm)
	FCaptureCameraState BuildCameraState(const FSceneView& View, const FPhotoFrame& Frame, float PhotoNear, float PhotoFar);

	// AABB 하나를 판정한다. bSlice가 꺼져 있으면 걸침 없이 중심점으로 내부/밖만 고른다
	EPhotoCaptureState Classify(const FBox& WorldBounds, const FCaptureCameraState& Camera, bool bSlice);

	// 점이 사진 Frustum 안(사진 프레임 안 + Near~Far)에 있으면 true
	bool IsPointInPhoto(const FCaptureCameraState& Camera, const FVector& Point);

	// 카메라에서 Point 방향으로 Near~Far 구간에 Ray를 쏴서 처음 맞은 컴포넌트. 렌더 메시 삼각형 기준 (UWorld::LineTraceSingle)
	UPrimitiveComponent* TracePhotoRay(UWorld& World, const FCaptureCameraState& Camera, const FVector& Point);

	// 사진 프레임을 GridSize x GridSize로 나눠 (가장자리 10% 안쪽) Ray를 쏘고 맞은 컴포넌트를 모은다
	TArray<const UPrimitiveComponent*> TraceFrameGrid(UWorld& World, const FCaptureCameraState& Camera, int32 GridSize = 3);

	// 로컬 AABB 안쪽 27점 중 사진 안에 있고 Ray가 이 컴포넌트에 처음 맞는 점이 하나라도 있으면 true
	bool HasVisibleSample(UWorld& World, const FCaptureCameraState& Camera, const UPrimitiveComponent& Component);

	// 월드의 모든 StaticMeshComponent를 판정해 보이는 것만 담는다. IgnoreActors에 붙은 컴포넌트는 판정하지 않는다
	FCameraCapture Capture(UWorld& World, const FCaptureCameraState& Camera, const TArray<const AActor*>& IgnoreActors);

	// Frustum 선과 물체별 판정 결과를 이번 프레임 디버그 선으로 넣는다 (UWorld::AddDebugLine)
	//   Frustum: 하늘색, 내부: 초록, 걸침: 노랑, Slice 꺼진 내부: 보라, 가려짐: 빨강, 밖: 회색
	void DrawDebug(UWorld& World, const FCameraCapture& Capture);

	// 판정 결과를 로그로 남긴다
	void LogCapture(const FCameraCapture& Capture);
}
