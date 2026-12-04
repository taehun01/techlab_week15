#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PerspectivePhoto.h"
#include "Gameplay/PhotoPuzzle/PerspectivePhotoMath.h"

#include "Asset/AssetManager.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Level.h"
#include "Engine/PhotoCapture.h"
#include "Engine/World.h"
#include "Launch/LaunchEngineLoop.h"
#include "Render/Material.h"
#include "Render/RenderCommand.h"
#include "Render/Renderer.h"
#include "Render/SceneRenderer.h"
#include "Render/SceneViewTargets.h"
#include "Render/Texture2D.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr float ExactPositionToleranceCm = 0.5f;
constexpr float ExactAngleToleranceDeg = 0.15f;

UStaticMesh* CreateRuntimeStaticMesh(UObject* Owner, FStaticMeshData Data,
	const TArray<UMaterial*>& Materials)
{
	if (Data.Vertices.IsEmpty() || Data.Indices.IsEmpty())
		return nullptr;

	auto Vertices = RenderCommand::CreateStaticVertexBuffer(Data.Vertices.GetData(),
		sizeof(FVertex) * static_cast<uint32>(Data.Vertices.Num()), sizeof(FVertex));
	auto Indices = RenderCommand::CreateStaticIndexBuffer(Data.Indices.GetData(), Data.Indices.Num());
	if (!Vertices || !Indices)
		return nullptr;

	UStaticMesh* Mesh = NewObject<UStaticMesh>(Owner);
	Mesh->MeshData = std::move(Data);
	Mesh->VertexBuffer = std::move(Vertices);
	Mesh->IndexBuffer = std::move(Indices);
	Mesh->Materials = Materials;
	Mesh->Materials.SetNum(Mesh->MeshData.MaterialSlots.Num());
	Mesh->RebuildRenderData();
	return Mesh;
}

FPlane TransformPlaneByWorldMatrix(const FPlane& LocalPlane, const FMatrix& WorldToLocal)
{
	const FVector& N = LocalPlane.Normal;
	return {
		{FVector::Dot(N, WorldToLocal.TransformVector(XAxisVector)),
		 FVector::Dot(N, WorldToLocal.TransformVector(YAxisVector)),
		 FVector::Dot(N, WorldToLocal.TransformVector(ZAxisVector))},
		FVector::Dot(N, WorldToLocal.TransformPosition(ZeroVector)) + LocalPlane.Distance};
}
}

APerspectivePhotoActor::APerspectivePhotoActor()
{
	ViewpointRoot = CreateDefaultSubobject<USceneComponent>("ViewpointRoot");
	SetRootComponent(ViewpointRoot);
	EnsureDefaultFragments();
}

APerspectivePhotoActor::~APerspectivePhotoActor()
{
	ClearFragments();
	ClearCapturedTexture();
}

void APerspectivePhotoActor::EnsureDefaultFragments()
{
	if (!Fragments.IsEmpty())
		return;

	// 기본 3조각 계단형 배치 (서로 다른 깊이에 분산되지만 목표 시점에서 1장의 액자로 정렬)
	Fragments.Add({0.0f, 0.0f, 0.46f, 1.0f, 220.0f, true});
	Fragments.Add({0.46f, 0.0f, 1.0f, 0.52f, 330.0f, false});
	Fragments.Add({0.46f, 0.52f, 1.0f, 1.0f, 430.0f, true});
}

void APerspectivePhotoActor::PostConstruct()
{
	Super::PostConstruct();
	// PIE 복제(StaticDuplicateObject) 중에는 PostConstruct 직후 AActor::Serialize(PPF_Duplicate)가
	// Components 배열을 덮어쓰므로 여기서 동적 AddComponent를 호출하면 고아 컴포넌트가 생긴다.
	// 실제 생성은 직렬화·복제가 끝난 뒤 RegisterAllComponents / PostDuplicate / BeginPlay에서 수행한다.
	bFragmentsDirty = true;
}

void APerspectivePhotoActor::PostDuplicate(bool bDuplicateForPIE)
{
	Super::PostDuplicate(bDuplicateForPIE);
	if (HasAnyFlags(EObjectFlags::RF_ClassDefaultObject))
		return;
	bFragmentsDirty = true;
	if (!bDuplicateForPIE)
		RebuildFragments();
}

void APerspectivePhotoActor::RegisterAllComponents()
{
	if (bFragmentsDirty && !HasAnyFlags(EObjectFlags::RF_ClassDefaultObject))
	{
		bFragmentsDirty = false;
		RebuildFragments();
	}
	Super::RegisterAllComponents();
}

void APerspectivePhotoActor::PostEditChangeProperty(const FProperty& Property)
{
	Super::PostEditChangeProperty(Property);
	if (HasAnyFlags(EObjectFlags::RF_ClassDefaultObject))
		return;
	bFragmentsDirty = false;
	RebuildFragments();
	if (bAutoCaptureScene && GetWorld())
		CaptureSceneFromViewpoint();
}

void APerspectivePhotoActor::Serialize(FStructuredArchive::FRecord Record)
{
	Super::Serialize(Record);
	const FArchive& Ar = Record.GetUnderlyingArchive();
	if (Ar.IsLoading() && !Ar.HasAnyPortFlags(EPropertyPortFlags::PPF_Duplicate) &&
		!HasAnyFlags(EObjectFlags::RF_ClassDefaultObject))
	{
		EnsureDefaultFragments();
		bFragmentsDirty = true;
	}
}

void APerspectivePhotoActor::RemoveOwnedComponent(UActorComponent* Component)
{
	if (auto* MeshComp = Cast<UStaticMeshComponent>(Component))
	{
		FragmentPictureComponents.Remove(MeshComp);
		FragmentFrameComponents.Remove(MeshComp);
	}
	Super::RemoveOwnedComponent(Component);
}

bool APerspectivePhotoActor::ShouldSerializeComponent(const UActorComponent* Component) const
{
	for (const UStaticMeshComponent* Comp : FragmentPictureComponents)
		if (Comp == Component)
			return false;
	for (const UStaticMeshComponent* Comp : FragmentFrameComponents)
		if (Comp == Component)
			return false;
	return Super::ShouldSerializeComponent(Component);
}

void APerspectivePhotoActor::ClearFragments()
{
	const TArray<UStaticMeshComponent*> PicCopy = FragmentPictureComponents;
	const TArray<UStaticMeshComponent*> FrmCopy = FragmentFrameComponents;
	FragmentPictureComponents.Reset();
	FragmentFrameComponents.Reset();

	for (UStaticMeshComponent* Comp : PicCopy)
	{
		if (Comp && Components.Find(Comp) != INDEX_NONE)
		{
			Comp->SetStaticMesh(nullptr);
			DestroyComponent(Comp);
		}
	}
	for (UStaticMeshComponent* Comp : FrmCopy)
	{
		if (Comp && Components.Find(Comp) != INDEX_NONE)
		{
			Comp->SetStaticMesh(nullptr);
			DestroyComponent(Comp);
		}
	}

	const TArray<TWeakObjectPtr<UStaticMesh>> MeshesCopy = FragmentMeshes;
	FragmentMeshes.Reset();
	for (const TWeakObjectPtr<UStaticMesh>& MeshPtr : MeshesCopy)
	{
		if (UStaticMesh* Mesh = MeshPtr.Get())
			delete Mesh;
	}
}

void APerspectivePhotoActor::ClearCapturedTexture()
{
	if (UMaterial* PicMat = PictureMaterial.Get())
	{
		PicMat->SetBaseColorTexture(nullptr);
		PicMat->bInverseToneMap = false;
	}
	if (UTexture2D* Tex = CapturedSceneTexture.Get())
	{
		CapturedSceneTexture.Reset();
		delete Tex;
	}
	else
	{
		CapturedSceneTexture.Reset();
	}
}

void APerspectivePhotoActor::RefreshMaterials()
{
	LoadedTexture = ImagePath.empty() ? nullptr : UAssetManager::Get().LoadTexture(ImagePath, false);

	UMaterial* PicMat = PictureMaterial.Get();
	if (!PicMat)
	{
		if (const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial"))
		{
			PicMat = UMaterial::CreateInstance(Base);
			PicMat->BaseColor = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
			PicMat->BlendMode = EMaterialBlendMode::Opaque;
			PicMat->ShadingModel = EMaterialShadingModel::Unlit;
			PicMat->SamplerState = ESamplerState::LinearClamp;
			PicMat->bTwoSided = false;
			PicMat->SyncLegacyStates();
			PictureMaterial = PicMat;
		}
	}
	if (PicMat)
	{
		UTexture2D* CapturedTex = CapturedSceneTexture.Get();
		UTexture2D* ActiveTex = (bAutoCaptureScene && CapturedTex) ? CapturedTex : LoadedTexture.Get();
		PicMat->SetBaseColorTexture(ActiveTex);
		PicMat->bInverseToneMap = (bAutoCaptureScene && CapturedTex != nullptr);
		PicMat->SyncLegacyStates();
	}

	UMaterial* WoodMat = WoodMaterial.Get();
	if (!WoodMat)
	{
		if (const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial"))
		{
			WoodMat = UMaterial::CreateInstance(Base);
			WoodMat->BlendMode = EMaterialBlendMode::Opaque;
			WoodMat->ShadingModel = EMaterialShadingModel::DefaultLit;
			WoodMaterial = WoodMat;
		}
	}
	if (WoodMat)
	{
		WoodMat->BaseColor = WoodColor;
		WoodMat->SyncLegacyStates();
	}
}

void APerspectivePhotoActor::RebuildFragments()
{
	bFragmentsDirty = false;
	ClearFragments();
	if (!ViewpointRoot || HasAnyFlags(EObjectFlags::RF_ClassDefaultObject))
		return;

	RefreshMaterials();

	UMaterial* PicMat = PictureMaterial.Get();
	UMaterial* WoodMat = WoodMaterial.Get();

	TArray<UMaterial*> PicMaterials;
	PicMaterials.Add(PicMat);
	PicMaterials.Add(WoodMat);

	TArray<UMaterial*> FrameMaterials;
	FrameMaterials.Add(WoodMat);

	PerspectivePhotoMath::FFrameParams FrameParams;
	FrameParams.FrameDistance = FrameDistance;
	FrameParams.FrameWidth = FrameWidth;
	FrameParams.FrameHeight = FrameHeight;
	FrameParams.FrameBorder = FrameBorder;
	FrameParams.BoardThickness = BoardThickness;
	FrameParams.PostFloorLocalZ = PostFloorLocalZ;

	const bool bRegisterNow = ViewpointRoot->IsRegistered();
	const bool bShowPicture = !bMaterialized;
	const bool bShowFrame = !bMaterialized || bKeepFrameOnMaterialize;

	for (const FPerspectiveFragmentDesc& Desc : Fragments)
	{
		PerspectivePhotoMath::FFragmentGeometryParams Geom;
		Geom.UMin = Desc.UMin;
		Geom.VMin = Desc.VMin;
		Geom.UMax = Desc.UMax;
		Geom.VMax = Desc.VMax;
		Geom.Depth = Desc.Depth;
		Geom.bGeneratePost = Desc.bGeneratePost;

		PerspectivePhotoMath::FFragmentMeshPair Pair = PerspectivePhotoMath::BuildFragmentMeshPair(Geom, FrameParams);

		if (UStaticMesh* PicMesh = CreateRuntimeStaticMesh(this, std::move(Pair.PictureMesh), PicMaterials))
		{
			if (auto* Comp = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None, false)))
			{
				Comp->SetupAttachment(ViewpointRoot);
				Comp->SetCollisionProfileName(FName("NoCollision"));
				Comp->bCastShadow = false;
				Comp->SetStaticMesh(PicMesh);
				if (PicMat)
					Comp->SetMaterial(0, PicMat);
				if (WoodMat)
					Comp->SetMaterial(1, WoodMat);
				Comp->SetVisibility(bShowPicture);
				Comp->SetHiddenInGame(!bShowPicture);
				if (bRegisterNow)
					Comp->RegisterComponent();
				FragmentMeshes.Add(PicMesh);
				FragmentPictureComponents.Add(Comp);
			}
			else
			{
				delete PicMesh;
			}
		}

		if (UStaticMesh* FrmMesh = CreateRuntimeStaticMesh(this, std::move(Pair.FrameMesh), FrameMaterials))
		{
			if (auto* Comp = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None, false)))
			{
				Comp->SetupAttachment(ViewpointRoot);
				Comp->SetCollisionProfileName(FName("NoCollision"));
				Comp->bCastShadow = false;
				Comp->SetStaticMesh(FrmMesh);
				if (WoodMat)
					Comp->SetMaterial(0, WoodMat);
				Comp->SetVisibility(bShowFrame);
				Comp->SetHiddenInGame(!bShowFrame);
				if (bRegisterNow)
					Comp->RegisterComponent();
				FragmentMeshes.Add(FrmMesh);
				FragmentFrameComponents.Add(Comp);
			}
			else
			{
				delete FrmMesh;
			}
		}
	}
}

void APerspectivePhotoActor::BeginPlay()
{
	bMaterialized = false;
	AlignElapsed = 0.0f;
	ClearCapturedTexture();
	Super::BeginPlay();
	if (bFragmentsDirty || FragmentPictureComponents.IsEmpty())
		RebuildFragments();
	CacheAndHideTargetActors();
	PendingCaptureFrames = bAutoCaptureScene ? 2 : 0;
	if (bAutoCaptureScene)
		CaptureSceneFromViewpoint();
}

void APerspectivePhotoActor::EndPlay()
{
	if (bTargetsCached && !bMaterialized)
		ApplyTargetsVisible(true);
	TargetBackups.Reset();
	bTargetsCached = false;
	bMaterialized = false;
	PendingCaptureFrames = 0;
	AlignElapsed = 0.0f;
	ClearFragments();
	ClearCapturedTexture();
	LoadedTexture.Reset();
	Super::EndPlay();
}

void APerspectivePhotoActor::ApplyTargetsVisualOnly(bool bVisible)
{
	UWorld* CurrentWorld = GetWorld();
	for (const FTargetActorBackup& Backup : TargetBackups)
	{
		AActor* Actor = Backup.Actor.Get();
		if (!Actor || (CurrentWorld && CurrentWorld->IsPendingDestroy(Actor)))
			continue;

		for (const FTargetPrimitiveBackup& Prim : Backup.Primitives)
		{
			if (!Prim.Primitive)
				continue;
			if (bVisible)
			{
				Prim.Primitive->SetVisibility(Prim.bVisible);
				Prim.Primitive->SetHiddenInGame(Prim.bHiddenInGame);
			}
			else
			{
				Prim.Primitive->SetHiddenInGame(true);
			}
		}
	}
}

bool APerspectivePhotoActor::CaptureSceneFromViewpoint()
{
	if (!bAutoCaptureScene || !ViewpointRoot || FrameWidth <= KINDA_SMALL_NUMBER || FrameHeight <= KINDA_SMALL_NUMBER)
		return false;

	UWorld* CurrentWorld = GetWorld();
	if (!CurrentWorld || !GEngine)
		return false;

	FRenderer* Renderer = GEngine->GetEngineLoop().GetRenderer();
	if (!Renderer)
		return false;

	const float Aspect = FrameWidth / FrameHeight;
	const uint32 CapW = static_cast<uint32>(std::clamp(CaptureWidth, 256, 2048));
	const uint32 CapH = static_cast<uint32>(std::clamp(static_cast<int32>(std::lround(static_cast<float>(CapW) / Aspect)), 64, 2048));
	const float ExactAspect = static_cast<float>(CapW) / static_cast<float>(CapH);

	// 판넬·프레임은 모두 임시 숨기고, 실체화될 대상 3D 액터들만 보이게 한 뒤 목표 시점에서 1장 렌더링한다
	ApplyFragmentsVisible(false, false);
	if (bTargetsCached && !bMaterialized)
		ApplyTargetsVisualOnly(true);
	CurrentWorld->GetScene().UpdateAllTransforms();

	FMinimalViewInfo POV;
	POV.Location = ViewpointRoot->GetWorldLocation();
	POV.Rotation = ViewpointRoot->GetWorldRotation();
	POV.FOV = PerspectivePhotoMath::ComputeVerticalFovDeg(FrameDistance, FrameHeight);
	POV.AspectRatio = ExactAspect;
	POV.NearClip = 10.0f;
	POV.FarClip = 100000.0f;
	POV.bIsOrthogonal = false;

	FSceneView SceneView;
	SceneView.ViewIndex = 0;
	SceneView.bGameView = true;
	SceneView.ViewRect = FRect{0.0f, 0.0f, static_cast<float>(CapW), static_cast<float>(CapH)};
	SceneView.ViewLocation = POV.Location;
	SceneView.ViewRotation = POV.Rotation;
	SceneView.ViewForward = POV.Rotation.Quaternion().GetForwardVector();
	SceneView.ViewMatrix = POV.CalculateViewMatrix();
	SceneView.ProjectionMatrix = POV.CalculateProjectionMatrix();
	SceneView.ViewProjectionMatrix = SceneView.ViewMatrix * SceneView.ProjectionMatrix;
	SceneView.FieldOfView = POV.FOV;
	SceneView.AspectRatio = ExactAspect;
	SceneView.NearClip = POV.NearClip;
	SceneView.FarClip = POV.FarClip;
	SceneView.bIsPerspective = true;
	SceneView.bIsWireframe = false;
	SceneView.Frustum = ExtractFrustumPlanes(SceneView.ViewProjectionMatrix);
	SceneView.FrustumCorners = GenerateFrustumCorners(SceneView.ViewProjectionMatrix.Inverse());

	FSceneRenderOptions Options{};
	if (FWorldContext* Context = GEngine->GetWorldContextFromWorld(CurrentWorld); Context && Context->GameViewport)
		Options = Context->GameViewport->EngineShowFlags;
	// UberLit.hlsl(pow 2.2 -> InverseACES)이 HDR을 1:1 복원하고 메인 카메라 ToneMap이 최종 노출·감마를 적용하도록
	// 캡처 시에는 중립 노출(1.0)과 표준 2.2 감마로 찍고, 비네트·오버레이·DoF·에디터 선을 끈다
	Options.ExposureCompensation = 0.0f;
	Options.bGammaCorrection = true;
	Options.DisplayGamma = 2.2f;
	Options.ShowFlags.EyeAdaptation = false;
	Options.ShowFlags.Vignette = false;
	Options.ShowFlags.CameraOverlay = false;
	Options.ShowFlags.DepthOfField = false;
	Options.ShowFlags.LensFlares = false;
	Options.ShowFlags.Grid = false;
	Options.ShowFlags.Bounds = false;
	Options.ShowFlags.PhysicsBodies = false;

	FSceneViewTargets TempTargets;
	FSceneRenderData TempRenderData;
	bool bCaptured = false;
	if (TempTargets.Resize(CapW, CapH))
	{
		FSceneRenderer SceneRenderer(CurrentWorld, SceneView, TempRenderData);
		SceneRenderer.InitViews(Renderer, Options);
		if (SceneRenderer.Render(Renderer, TempTargets, Options))
		{
			if (FTexture2D* RenderedColor = TempTargets.GetFrontSceneColor())
			{
				FPhotoCapture Capturer;
				UTexture2D* NewTex = nullptr;
				Capturer.Request(1.0f, ExactAspect, [&](UTexture2D* Tex, const FSceneView&, const FPhotoFrame&) {
					NewTex = Tex;
				});
				Capturer.ExecutePending(RenderedColor, SceneView);
				if (NewTex)
				{
					ClearCapturedTexture();
					CapturedSceneTexture = NewTex;
					RefreshMaterials();
					bCaptured = true;
				}
			}
		}
	}

	// 원래 상태(대상 숨김, 판넬·프레임 표시)로 즉시 복원
	if (bTargetsCached && !bMaterialized)
		ApplyTargetsVisualOnly(false);
	ApplyFragmentsVisible(!bMaterialized, !bMaterialized || bKeepFrameOnMaterialize);
	CurrentWorld->GetScene().UpdateAllTransforms();
	return bCaptured;
}

void APerspectivePhotoActor::TickPendingCapture()
{
	if (PendingCaptureFrames > 0 && bAutoCaptureScene && !bMaterialized)
	{
		--PendingCaptureFrames;
		if (PendingCaptureFrames == 0)
			CaptureSceneFromViewpoint();
	}
}

void APerspectivePhotoActor::CacheAndHideTargetActors()
{
	TargetBackups.Reset();
	bTargetsCached = true;

	UWorld* CurrentWorld = GetWorld();
	if (!CurrentWorld || TargetActorNames.IsEmpty())
		return;

	for (ULevel* CurrentLevel : CurrentWorld->GetLevels())
	{
		for (AActor* Actor : CurrentLevel->GetActors())
		{
			if (!Actor || Actor == this || CurrentWorld->IsPendingDestroy(Actor))
				continue;

			const FString ActorName = Actor->GetName();
			bool bMatched = false;
			for (const FString& TargetName : TargetActorNames)
			{
				if (!TargetName.empty() && ActorName == TargetName)
				{
					bMatched = true;
					break;
				}
			}
			if (!bMatched)
				continue;

			FTargetActorBackup& Backup = TargetBackups.Emplace_GetRef();
			Backup.Actor = Actor;
			Backup.bActorEnableCollision = Actor->GetActorEnableCollision();

			for (UActorComponent* Comp : Actor->GetComponents())
			{
				auto* Primitive = Cast<UPrimitiveComponent>(Comp);
				if (!Primitive)
					continue;
				FTargetPrimitiveBackup PrimBackup;
				PrimBackup.Primitive = Primitive;
				PrimBackup.bVisible = Primitive->IsVisible();
				PrimBackup.bHiddenInGame = Primitive->IsHiddenInGame();
				PrimBackup.CollisionEnabled = Primitive->GetCollisionEnabled();
				PrimBackup.bSimulatePhysics = Primitive->IsSimulatingPhysics() || Primitive->GetBodyInstance().bSimulatePhysics;
				Backup.Primitives.Add(PrimBackup);
			}
		}
	}

	ApplyTargetsVisible(false);
}

void APerspectivePhotoActor::ApplyTargetsVisible(bool bVisible)
{
	UWorld* CurrentWorld = GetWorld();
	for (const FTargetActorBackup& Backup : TargetBackups)
	{
		AActor* Actor = Backup.Actor.Get();
		if (!Actor || (CurrentWorld && CurrentWorld->IsPendingDestroy(Actor)))
			continue;

		Actor->SetActorEnableCollision(bVisible ? Backup.bActorEnableCollision : false);
		for (const FTargetPrimitiveBackup& Prim : Backup.Primitives)
		{
			if (!Prim.Primitive)
				continue;

			if (bVisible)
			{
				Prim.Primitive->SetVisibility(Prim.bVisible);
				Prim.Primitive->SetHiddenInGame(Prim.bHiddenInGame);
				Prim.Primitive->SetCollisionEnabled(Prim.CollisionEnabled);
				if (Prim.bSimulatePhysics)
				{
					Prim.Primitive->SetSimulatePhysics(true);
					Prim.Primitive->SetPhysicsLinearVelocity(FVector::ZeroVector);
					Prim.Primitive->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
					Prim.Primitive->WakeRigidBody();
				}
			}
			else
			{
				if (Prim.Primitive->IsSimulatingPhysics() || Prim.Primitive->GetBodyInstance().bSimulatePhysics)
					Prim.Primitive->SetSimulatePhysics(false);
				Prim.Primitive->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				Prim.Primitive->SetHiddenInGame(true);
			}
		}
	}
}

void APerspectivePhotoActor::ApplyFragmentsVisible(bool bPictureVisible, bool bFrameVisible)
{
	for (UStaticMeshComponent* Comp : FragmentPictureComponents)
	{
		if (!Comp)
			continue;
		Comp->SetVisibility(bPictureVisible);
		Comp->SetHiddenInGame(!bPictureVisible);
	}
	for (UStaticMeshComponent* Comp : FragmentFrameComponents)
	{
		if (!Comp)
			continue;
		Comp->SetVisibility(bFrameVisible);
		Comp->SetHiddenInGame(!bFrameVisible);
	}
}

FTransform APerspectivePhotoActor::GetTargetViewTransform() const
{
	if (!ViewpointRoot)
		return FTransform();
	return FTransform(
		ViewpointRoot->GetWorldRotation().Quaternion(),
		ViewpointRoot->GetWorldLocation(),
		FVector(1.0f, 1.0f, 1.0f));
}

bool APerspectivePhotoActor::IsWithinEntryTolerance(const FMinimalViewInfo& View) const
{
	if (bMaterialized || !ViewpointRoot)
		return false;
	const FVector EyeForward = View.Rotation.Quaternion().GetForwardVector();
	return PerspectivePhotoMath::IsViewAligned(View.Location, EyeForward, GetTargetViewTransform(),
		PositionTolerance, HeightTolerance, AngleToleranceDeg);
}

bool APerspectivePhotoActor::IsExactlyAligned(const FMinimalViewInfo& View) const
{
	if (bMaterialized || !ViewpointRoot)
		return false;
	const FVector EyeForward = View.Rotation.Quaternion().GetForwardVector();
	return PerspectivePhotoMath::IsViewAligned(View.Location, EyeForward, GetTargetViewTransform(),
		ExactPositionToleranceCm, ExactPositionToleranceCm, ExactAngleToleranceDeg);
}

bool APerspectivePhotoActor::AdvanceAlignmentHold(float DeltaTime)
{
	if (bMaterialized)
		return false;
	AlignElapsed += std::max(DeltaTime, 0.0f);
	if (AlignElapsed >= AlignHoldDuration)
	{
		AlignElapsed = AlignHoldDuration;
		return true;
	}
	return false;
}

void APerspectivePhotoActor::SetMaterialized(bool bInMaterialized)
{
	if (bMaterialized == bInMaterialized)
		return;

	bMaterialized = bInMaterialized;
	AlignElapsed = 0.0f;
	ApplyFragmentsVisible(!bMaterialized, !bMaterialized || bKeepFrameOnMaterialize);
	ApplyTargetsVisible(bMaterialized);
}

bool APerspectivePhotoActor::IsTargetActor(const AActor* Actor) const
{
	if (!Actor)
		return false;
	for (const FTargetActorBackup& Backup : TargetBackups)
		if (Backup.Actor.Get() == Actor)
			return true;
	return false;
}

float APerspectivePhotoActor::GetAlignmentProgress() const
{
	if (bMaterialized)
		return 1.0f;
	if (AlignHoldDuration <= KINDA_SMALL_NUMBER)
		return 0.0f;
	return std::clamp(AlignElapsed / AlignHoldDuration, 0.0f, 1.0f);
}

FFrustumPlanes APerspectivePhotoActor::BuildWorldCutVolume() const
{
	const FFrustumPlanes Local = PerspectivePhotoMath::BuildLocalCutVolume(
		FrameDistance, FrameWidth, FrameHeight, CutNearDepth, CutFarDepth);
	if (!ViewpointRoot)
		return Local;

	const FTransform WorldTransform = GetTargetViewTransform();
	const FMatrix WorldToLocal = WorldTransform.GetLocalMatrix().Inverse();
	FFrustumPlanes WorldVolume{};
	for (int32 i = 0; i < 6; ++i)
		WorldVolume.Planes[i] = TransformPlaneByWorldMatrix(Local.Planes[i], WorldToLocal);
	return WorldVolume;
}
