#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/CatActor.h"
#include "Gameplay/PhotoPuzzle/PhotoPuzzle.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Asset/AssetManager.h"
#include "Camera/CameraComponent.h"
#include "Core/Misc/Paths.h"
#include "Engine/World.h"
#include "Render/Material.h"
#include "Render/SkeletalMesh.h"
#include "GameFramework/Pawn.h"
#include <cmath>

namespace
{
	FVector Flatten(const FVector& V)
	{
		return FVector(V.X, V.Y, 0.0f).GetSafeNormal();
	}

	FVector OriginOf(const FMatrix& M)
	{
		return M.TransformPosition(FVector::ZeroVector);
	}
}

bool UCatMeshComponent::CacheBones()
{
	if (HeadIndex >= 0)
		return true;

	const int32 Head = FindBoneIndex("head");
	NeckIndex = FindBoneIndex("neck");
	PelvisIndex = FindBoneIndex("pelvis");
	if (Head < 0 || NeckIndex < 0 || PelvisIndex < 0)
		return false;

	// 이 모델은 머리가 몸 정면에서 옆으로 꺾여 있다. 얼굴 앞에 놓인 look 본이 있으면 머리 → look 방향을 얼굴로 쓰고,
	// 없으면 몸 정면(골반 → 목의 수평 방향)을 쓴다. 그 방향을 머리 로컬 공간으로 옮겨 둔다
	const TArray<FBoneInfo>& Bones = GetBones();
	const FVector PelvisBind = OriginOf(Bones[PelvisIndex].InverseBindPose.Inverse());
	const FVector NeckBind = OriginOf(Bones[NeckIndex].InverseBindPose.Inverse());
	const FVector HeadBind = OriginOf(Bones[Head].InverseBindPose.Inverse());
	const int32 Look = FindBoneIndex("look");
	const FVector FaceBind = Look >= 0 ? Flatten(OriginOf(Bones[Look].InverseBindPose.Inverse()) - HeadBind) : Flatten(NeckBind - PelvisBind);
	HeadLocalForward = Bones[Head].InverseBindPose.TransformVector(FaceBind).GetSafeNormal();
	HeadIndex = Head;
	return true;
}

void UCatMeshComponent::PostEvaluateAnimation(float DeltaTime)
{
	if (!CacheBones())
		return;

	// 이번 프레임 애니메이션 포즈의 컴포넌트 공간 행렬을 먼저 만든다
	RefreshBoneTransforms();

	// 쳐다보지 않을 때의 머리 기본 회전: 위쪽 축으로 HeadRestYaw만큼 늘 돌려 둔다
	const int32 Parent = GetBones()[HeadIndex].ParentIndex;
	const FMatrix ParentInverse = GetBoneComponentMatrix(Parent).Inverse();
	const FVector ParentUp = ParentInverse.TransformVector(FVector(0, 0, 1)).GetSafeNormal();
	FTransform Local = GetBoneLocalTransform(HeadIndex);
	Local.Rotation = (FQuat::MakeFromAxisAngle(ParentUp, FMath::DegreesToRadians(HeadRestYaw)) * Local.Rotation).Normalized();

	const FVector HeadPos = OriginOf(GetBoneComponentMatrix(HeadIndex));
	float TargetWeight = 0.0f;

	UWorld* World = GetWorld();
	if (APawn* Player = World ? World->GetPlayerPawn() : nullptr)
	{
		FVector Eye = Player->GetActorLocation();
		if (auto* Character = Cast<APhotoPuzzleCharacter>(Player))
			Eye = Character->GetEyeCamera()->GetWorldLocation();

		const FMatrix WorldMatrix = GetWorldMatrix();
		const FVector ToEye = WorldMatrix.Inverse().TransformPosition(Eye) - HeadPos;
		const FVector BodyForward = Flatten(OriginOf(GetBoneComponentMatrix(NeckIndex)) - OriginOf(GetBoneComponentMatrix(PelvisIndex)));
		const float BodyAngle = FMath::RadiansToDegrees(std::acos(FMath::Clamp(BodyForward.Dot(Flatten(ToEye)), -1.0f, 1.0f)));
		const float Distance = FVector::Distance(Eye, WorldMatrix.TransformPosition(HeadPos));

		if (Distance <= LookRadius && BodyAngle <= MaxBodyAngle)
		{
			TargetWeight = 1.0f;
			LastLookDirection = ToEye.GetSafeNormal();
		}
	}

	LookWeight += (TargetWeight - LookWeight) * FMath::Clamp(DeltaTime * BlendSpeed, 0.0f, 1.0f);
	if (LookWeight >= 0.001f && LastLookDirection.SizeSquared() >= KINDA_SMALL_NUMBER)
	{
		// 목표 방향을 머리의 부모(목) 공간으로 옮겨, 보정된 머리 회전 위에 덧붙인다
		const FVector Desired = ParentInverse.TransformVector(LastLookDirection).GetSafeNormal();
		const FVector Current = Local.Rotation.RotateVector(HeadLocalForward).GetSafeNormal();
		const FVector Axis = Current.Cross(Desired).GetSafeNormal();
		if (Axis.SizeSquared() >= KINDA_SMALL_NUMBER)
		{
			const float Angle = std::acos(FMath::Clamp(Current.Dot(Desired), -1.0f, 1.0f));
			const float Applied = FMath::Min(Angle, FMath::DegreesToRadians(MaxHeadAngle)) * LookWeight;
			Local.Rotation = (FQuat::MakeFromAxisAngle(Axis, Applied) * Local.Rotation).Normalized();
		}
	}
	SetBoneLocalTransform(HeadIndex, Local);
}

ACatActor::ACatActor()
{
	CatMesh = CreateDefaultSubobject<UCatMeshComponent>("CatMesh");
	if (FPaths::HasProject())
		ApplyDefaultAssets();
}

void ACatActor::ApplyDefaultAssets()
{
	if (auto* Mesh = UAssetManager::GetAssetByPath<USkeletalMesh>(DefaultMeshPath))
		CatMesh->SetSkeletalMesh(Mesh);
	else
		KRS_LOG(Error, "Cat mesh could not be loaded: {}", DefaultMeshPath);

	if (UMaterial* Material = UAssetManager::Get().LoadMaterial(DefaultMaterialPath))
		CatMesh->SetMaterial(0, Material);

	if (UAnimSequence* Idle = UAssetManager::Get().LoadAnimSequence(DefaultIdlePath))
	{
		CatMesh->SetAnimation(Idle);
		if (UAnimSingleNodeInstance* Instance = CatMesh->GetSingleNodeInstance())
			Instance->SetLooping(true);
	}
}
