#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoPuzzle.h"
#include "Gameplay/PhotoPuzzle/PhotoProtection.h"

#include "Asset/AssetManager.h"
#include "Camera/CameraComponent.h"
#include "Camera/CameraModifier_Photo.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/CharacterMovementComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "Render/Material.h"
#include "Render/RenderCommand.h"
#include "Render/SceneView.h"
#include "Render/StaticMeshClipping.h"
#include "Render/Texture2D.h"
#include "Script/LuaScriptInstance.h"
#include "UI/TextBlock.h"
#include "UI/UserWidget.h"

#include <cmath>
#include <cstdio>

namespace
{
constexpr float PlacementGrid = 50.0f;
constexpr float CaptureClipTolerance = 0.001f;
constexpr float RewindSampleInterval = 0.05f;
constexpr int32 MaxRewindSamples = 2400;

// 사진으로 덮어쓴 액터는 파괴하지 않고 숨기고 충돌을 끈다. 되감기 때 그대로 되살리기 위해서다
void SetOverwritten(AActor& Actor, bool bOverwritten)
{
	if (USceneComponent* Root = Actor.GetRootComponent())
		Root->SetHiddenInGame(bOverwritten, true);
	Actor.SetActorEnableCollision(!bOverwritten);
}

// 조각 하나가 겹친 액터를 어떻게 덮어쓰는지. 메시 슬라이싱의 EMeshSubtractResult와 같은 구분이다
enum class EPhotoOverwrite : uint8
{
	Removed,   // 조각 안에 완전히 들어감 → 통째로 지운다
	Partial,   // 일부만 겹침 (바닥 등) → 슬라이싱 전까지는 남기고 조각과 겹친다
};

// Box(조각 변환) + Extent(반크기) 안에 액터의 충돌 형상이 완전히 들어가는지 본다.
// 메시 슬라이싱이 들어오면 Partial 대신 SubtractVolumeFromClosedConvexMesh 결과로 바꾼다
EPhotoOverwrite ClassifyOverwrite(const AActor& Actor, const FTransform& Box, const FVector& Extent)
{
	constexpr float Tolerance = 0.5f;
	const FVector Half = Extent * Box.Scale.GetAbs() + FVector(Tolerance, Tolerance, Tolerance);
	const FQuat ToBox = Box.Rotation.Inverse();
	bool bAnyShape = false;
	for (UActorComponent* Component : Actor.GetComponents())
	{
		const auto* Primitive = Cast<UPrimitiveComponent>(Component);
		if (!Primitive || !Primitive->IsQueryCollisionEnabled())
			continue;
		bAnyShape = true;
		const FBox Local = Primitive->CalcLocalBounds();
		const FMatrix ToWorld = Primitive->GetWorldMatrix();
		for (int32 Corner = 0; Corner < 8; ++Corner)
		{
			const FVector Point((Corner & 1) ? Local.Max.X : Local.Min.X, (Corner & 2) ? Local.Max.Y : Local.Min.Y,
				(Corner & 4) ? Local.Max.Z : Local.Min.Z);
			const FVector InBox = ToBox.RotateVector(ToWorld.TransformPosition(Point) - Box.Location);
			if (std::fabs(InBox.X) > Half.X || std::fabs(InBox.Y) > Half.Y || std::fabs(InBox.Z) > Half.Z)
				return EPhotoOverwrite::Partial;
		}
	}
	return bAnyShape ? EPhotoOverwrite::Removed : EPhotoOverwrite::Partial;
}

float LerpAngle(float A, float B, float Alpha)
{
	float Delta = std::fmod(B - A, 360.0f);
	if (Delta > 180.0f) Delta -= 360.0f;
	else if (Delta < -180.0f) Delta += 360.0f;
	return A + Delta * Alpha;
}

struct FPhotoDefinition
{
	const char* ImagePath;
	const char* MeshPath;
	FTransform PlatformInPhoto;
};

const FPhotoDefinition& GetBridgePhoto()
{
	// Built-in Cube and PlatformBox are both 100 cm on each side before scaling.
	static const FPhotoDefinition Photo{
		"Content/PhotoPuzzle/BridgePhoto.png", "Cube",
		FTransform(FRotator(0, 0, 0), FVector(0, 0, -14), FVector(8.9f, 2.0f, 0.3f))};
	return Photo;
}

float Snap(float Value, float Grid)
{
	return std::round(Value / Grid) * Grid;
}

// AngleSnap <= 0 이면 각도를 끊지 않는다
float SnapAngle(float Degrees, float AngleSnap)
{
	return AngleSnap > 0.0f ? Snap(Degrees, AngleSnap) : Degrees;
}

// 사진 조각의 기준 좌표계. 찍을 때와 놓을 때 반드시 같은 함수로 만들어야
// "놓을 월드 행렬 = 조각의 앵커 상대 행렬 x 지금 앵커" 가 찍은 모양 그대로 재현된다
FTransform GetPhotoAnchor(const FVector& Eye, const FRotator& ViewRotation, bool bCaptured, float AngleSnap)
{
	if (!bCaptured)
	{
		// 준비된 사진(다리)은 레벨 설계에 맞춰 눈앞 바닥에 수평으로, 15도·격자 단위로 놓는다
		const float Yaw = ViewRotation.Yaw;
		const FVector Origin = Eye + FRotator(0, Yaw, 0).Quaternion().GetForwardVector() * 575.0f;
		return FTransform(FRotator(0, Snap(Yaw, 15.0f), 0).Quaternion(),
			FVector(Snap(Origin.X, PlacementGrid), Snap(Origin.Y, PlacementGrid), 0.0f));
	}

	// 찍은 사진은 카메라 시점(위치, pitch, yaw, roll) 그대로 따라간다.
	// 위치는 끊지 않는다. 끊으면 같은 시점에서도 사진 전체가 격자만큼 밀린다
	const FRotator Rotation(SnapAngle(ViewRotation.Pitch, AngleSnap), SnapAngle(ViewRotation.Yaw, AngleSnap),
		SnapAngle(ViewRotation.Roll, AngleSnap));
	return FTransform(Rotation.Quaternion(), Eye);
}

FTransform PlaceBox(const FTransform& Piece, const FTransform& Anchor)
{
	return FTransform(Anchor.Rotation * Piece.Rotation,
		Anchor.Location + Anchor.Rotation.RotateVector(Piece.Location), Piece.Scale);
}

FMatrix GetCroppedViewProjection(const FSceneView& View, const FPhotoFrame& Frame)
{
	const float CenterX = Frame.X + 0.5f * Frame.Width - View.ViewRect.X;
	const float CenterY = Frame.Y + 0.5f * Frame.Height - View.ViewRect.Y;
	FMatrix Crop = FMatrix::Identity;
	Crop.M[0][0] = View.ViewRect.Width / Frame.Width;
	Crop.M[1][1] = View.ViewRect.Height / Frame.Height;
	Crop.M[3][0] = (View.ViewRect.Width - 2.0f * CenterX) / Frame.Width;
	Crop.M[3][1] = (2.0f * CenterY - View.ViewRect.Height) / Frame.Height;
	return View.ViewProjectionMatrix * Crop;
}

FPlane ToLocalPlane(const FPlane& Plane, const FMatrix& LocalToWorld)
{
	// Keep signed distances in world units even when the mesh has nonuniform scale.
	const FVector& N = Plane.Normal;
	return {{FVector::Dot(N, LocalToWorld.TransformVector(XAxisVector)),
		FVector::Dot(N, LocalToWorld.TransformVector(YAxisVector)),
		FVector::Dot(N, LocalToWorld.TransformVector(ZAxisVector))},
		FVector::Dot(N, LocalToWorld.TransformPosition(ZeroVector)) + Plane.Distance};
}

FFrustumPlanes ToLocalVolume(const FFrustumPlanes& Volume, const FMatrix& LocalToWorld)
{
	FFrustumPlanes Local;
	for (int32 Index = 0; Index < 6; ++Index)
		Local.Planes[Index] = ToLocalPlane(Volume.Planes[Index], LocalToWorld);
	return Local;
}

bool VolumeMayIntersectBounds(const FFrustumPlanes& Volume, const UPrimitiveComponent& Component)
{
	uint32 PlaneMask = FrustumAllPlanesMask;
	return ClassifyBoxInFrustum(Component.CalcBounds(), Volume, PlaneMask) != EFrustumTest::Outside;
}

TUniquePtr<UStaticMesh> MakePhotoMesh(UObject* Owner, FStaticMeshData Data,
	const TArray<UMaterial*>& Materials, int32 CutSlot)
{
	auto Vertices = RenderCommand::CreateStaticVertexBuffer(Data.Vertices.GetData(),
		sizeof(FVertex) * static_cast<uint32>(Data.Vertices.Num()), sizeof(FVertex));
	auto Indices = RenderCommand::CreateStaticIndexBuffer(Data.Indices.GetData(), Data.Indices.Num());
	if (!Vertices || !Indices)
		return nullptr;

	TUniquePtr<UStaticMesh> Mesh(NewObject<UStaticMesh>(Owner));
	Mesh->MeshData = std::move(Data);
	Mesh->VertexBuffer = std::move(Vertices);
	Mesh->IndexBuffer = std::move(Indices);
	Mesh->Materials = Materials;
	Mesh->Materials.SetNum(Mesh->MeshData.MaterialSlots.Num());
	if (CutSlot != INDEX_NONE && !Materials.IsEmpty())
		Mesh->Materials[CutSlot] = Materials[0];
	Mesh->RebuildRenderData();
	return Mesh;
}

UMaterial* MakePhotoMaterial(const FVector4& Color, EMaterialBlendMode BlendMode)
{
	const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial");
	if (!Base)
		return nullptr;

	UMaterial* Material = UMaterial::CreateInstance(Base);
	Material->BaseColor = Color;
	Material->BlendMode = BlendMode;
	Material->ShadingModel = EMaterialShadingModel::Unlit;
	Material->SyncLegacyStates();
	return Material;
}

struct FPreparedPhotoChange
{
	APhotoPuzzlePlatform* Target = nullptr;
	TUniquePtr<AActor> NewActor;
	TUniquePtr<UStaticMesh> Mesh;
	UStaticMeshComponent* Replacement = nullptr;
	FTransform RelativeTransform;
	std::shared_ptr<const FMeshCutSolid> Solid;
	std::shared_ptr<const FBodyInstance> PhysicsSettings;
	bool bUseBoxPhysics = false;
};

class FPhotoWorldChanges
{
public:
	~FPhotoWorldChanges()
	{
		for (FPreparedPhotoChange& Change : Changes)
			if (Change.Replacement)
				Change.Target->DestroyComponent(Change.Replacement);
	}

	bool PrepareCut(APhotoPuzzlePlatform& Target, const FFrustumPlanes& WorldVolume)
	{
		const UStaticMeshComponent& Source = Target.GetMesh();
		const FFrustumPlanes Local = ToLocalVolume(WorldVolume, Source.GetWorldMatrix());
		FStaticMeshData Result;
		int32 CutSlot = INDEX_NONE;
		std::shared_ptr<const FMeshCutSolid> Solid;
		const auto Status = SubtractVolumeFromMeshCutSolid(Source.GetStaticMesh()->GetMeshData(),
			Target.GetPhotoCutSolid(), Local.Planes, CaptureClipTolerance, Solid, Result, CutSlot);
		if (Status == EMeshSubtractResult::Unchanged)
			return true;
		if (Status != EMeshSubtractResult::Subtracted && Status != EMeshSubtractResult::Removed)
			return false;

		return PrepareCutResult(Target, std::move(Solid), std::move(Result), CutSlot);
	}

	bool PrepareCutResult(APhotoPuzzlePlatform& Target, std::shared_ptr<const FMeshCutSolid> Solid,
		FStaticMeshData Result, int32 CutSlot)
	{
		const UStaticMeshComponent& Source = Target.GetMesh();
		FPreparedPhotoChange& Cut = Changes.Emplace_GetRef();
		Cut.Target = &Target;
		Cut.Solid = std::move(Solid);
		Cut.RelativeTransform = Source.GetTransform();
		if (Result.Indices.IsEmpty())
			return true;

		TArray<UMaterial*> Materials;
		for (int32 Slot = 0; Slot < Source.GetNumMaterials(); ++Slot)
			Materials.Add(Source.GetMaterial(Slot));
		Cut.Mesh = MakePhotoMesh(&Target, std::move(Result), Materials, CutSlot);
		return Cut.Mesh != nullptr;
	}

	bool PreparePiece(UWorld& World, const FPhotoPuzzlePiece& Piece, const FTransform& Box)
	{
		FPreparedPhotoChange& Change = Changes.Emplace_GetRef();
		Change.NewActor = World.CreateDeferredActor(APhotoPuzzlePlatform::StaticClass(), NAME_None, &Box);
		Change.Target = Cast<APhotoPuzzlePlatform>(Change.NewActor.get());
		if (!Change.Target)
			return false;
		Change.Target->SetPhotoPieceCaptureMetadata(Piece);
		Change.PhysicsSettings = Piece.PhysicsSettings;
		Change.bUseBoxPhysics = Piece.Mobility == EComponentMobility::Movable && Piece.PhysicsSettings;
		if (Change.bUseBoxPhysics && !Piece.CapturedSolid)
			return false;
		Change.Solid = Piece.CapturedSolid;
		Change.RelativeTransform = Piece.MeshInBox;
		Change.Mesh = MakePhotoMesh(Change.Target, Piece.CapturedMesh, Piece.Materials, Piece.CutMaterialSlot);
		return Change.Mesh != nullptr;
	}

	bool Apply(UWorld& World, TArray<TWeakObjectPtr<APhotoPuzzlePlatform>>& CutTargets,
		TArray<TWeakObjectPtr<AActor>>& Spawned)
	{
		for (FPreparedPhotoChange& Change : Changes)
			if (Change.Mesh)
			{
				Change.Replacement = Change.Target->StagePhotoMesh(*Change.Mesh, Change.RelativeTransform,
					Change.PhysicsSettings.get(), Change.bUseBoxPhysics ? Change.Solid.get() : nullptr);
				if (!Change.Replacement)
					return false;
			}
		for (FPreparedPhotoChange& Change : Changes)
		{
			if (!Change.Replacement)
				continue;
			FBodyInstance& Body = Change.bUseBoxPhysics
				? Change.Target->GetBox().GetBodyInstance()
				: Change.Replacement->GetBodyInstance();
			if (Body.IsValidBodyInstance() && !Body.AddToScene())
				return false;
		}

		for (FPreparedPhotoChange& Change : Changes)
		{
			Change.Target->CommitPhotoMesh(Change.Replacement, std::move(Change.Mesh), std::move(Change.Solid),
				!Change.NewActor, Change.bUseBoxPhysics);
			Change.Replacement = nullptr;
			if (Change.NewActor)
			{
				Spawned.Add(Change.Target);
				World.FinishSpawningActor(std::move(Change.NewActor));
			}
			else
				CutTargets.Add(Change.Target);
		}
		return true;
	}

	int32 Num() const { return Changes.Num(); }

private:
	TArray<FPreparedPhotoChange> Changes;
};
}

struct APhotoPuzzlePlayerController::FPendingCapture
{
	struct FTarget
	{
		TWeakObjectPtr<APhotoPuzzlePlatform> Platform;
		TWeakObjectPtr<UStaticMesh> Source;
		FMatrix MeshToWorld;
		std::shared_ptr<const FMeshCutSolid> RemainingSolid;
		FStaticMeshData RemainingMesh;
		int32 CutMaterialSlot = INDEX_NONE;
	};

	TSharedPtr<UTexture2D> Texture;
	TArray<FPhotoPuzzlePiece> Pieces;
	TArray<FTarget> Targets;
	FFrustumPlanes PhotoVolume;
	FMatrix PhotoToClip;
	uint32 Width = 0;
	uint32 Height = 0;
};

UPhotoPuzzleFrame::UPhotoPuzzleFrame()
	: FilmAspect(FPhotoCameraState::FilmAspect)
{
}

void UPhotoPuzzleFrame::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	if (!IsVisible())
		return;

	const auto Frame = FPhotoFrame::Centered(static_cast<uint32>(CachedRect.W), static_cast<uint32>(CachedRect.H),
		FPhotoCameraState::FrameHeightOnScreen, FilmAspect);
	const float Left = CachedRect.X + Frame.X;
	const float Top = CachedRect.Y + Frame.Y;
	const float Right = Left + Frame.Width;
	const float Bottom = Top + Frame.Height;
	const FLinearColor Color(1.0f, 1.0f, 1.0f, 0.65f * ParentOpacity);
	DrawList.AddLine(FVector2(Left, Top), FVector2(Right, Top), 2.0f, Color);
	DrawList.AddLine(FVector2(Right, Top), FVector2(Right, Bottom), 2.0f, Color);
	DrawList.AddLine(FVector2(Right, Bottom), FVector2(Left, Bottom), 2.0f, Color);
	DrawList.AddLine(FVector2(Left, Bottom), FVector2(Left, Top), 2.0f, Color);
}

void UPhotoPuzzleImage::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	Super::Paint(DrawList, ParentOpacity);
	if (!IsVisible() || !bShowMeshOverlay)
		return;

	const auto ToImage = [this](const FVector2& Point) {
		return FVector2(CachedRect.X + Point.X * CachedRect.W, CachedRect.Y + Point.Y * CachedRect.H);
	};
	const float Opacity = ParentOpacity * RenderOpacity;
	for (const FOverlayTriangle& Triangle : OverlayTriangles)
	{
		const FLinearColor Color = Triangle.bCut ? FLinearColor(1.0f, 0.55f, 0.1f, Opacity) :
			FLinearColor(0.1f, 0.9f, 1.0f, Opacity * 0.8f);
		const float Width = Triangle.bCut ? 2.0f : 1.0f;
		const FVector2 A = ToImage(Triangle.Points[0]);
		const FVector2 B = ToImage(Triangle.Points[1]);
		const FVector2 C = ToImage(Triangle.Points[2]);
		DrawList.AddLine(A, B, Width, Color);
		DrawList.AddLine(B, C, Width, Color);
		DrawList.AddLine(C, A, Width, Color);
	}
}

APhotoPuzzleCharacter::APhotoPuzzleCharacter()
{
	PrimaryActorTick.bCanEverTick = true;
	SkeletalMeshComponent->SetCollisionProfileName(FName("NoCollision"));
	SkeletalMeshComponent->SetHiddenInGame(true);

	auto* Camera = CreateDefaultSubobject<UCameraComponent>("EyeCamera");
	Camera->SetupAttachment(CapsuleComponent);
	Camera->SetRelativeLocation(FVector(0.0f, 0.0f, 65.0f));
	Camera->SetExternalInputManaged(true);
	// Pitch belongs to the camera so the movement capsule stays upright.
	Camera->bUsePawnControlRotation = true;
}

void APhotoPuzzleCharacter::BeginPlay()
{
	Super::BeginPlay();
	StartLocation = GetActorLocation();
}

void APhotoPuzzleCharacter::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	auto* PC = Cast<APhotoPuzzlePlayerController>(GetWorld()->GetPlayerController());
	if (PC && PC->IsRewinding())
		return;
	if (GetActorLocation().Z < StartLocation.Z - 1000.0f)
	{
		if (PC && PC->StartAutoRewind())
			return;
		CharacterMovementComponent->StopMovementImmediately();
		CapsuleComponent->SetWorldLocation(StartLocation, false);
	}
}

APhotoPuzzlePlayerController::APhotoPuzzlePlayerController()
{
	SetShowMouseCursor(false);
	SetRootComponent(CreateDefaultSubobject<USceneComponent>("PhotoPlacementRoot"));
}

APhotoPuzzlePlayerController::~APhotoPuzzlePlayerController()
{
	ClearPreviews();
}

void APhotoPuzzlePlayerController::BeginPlay()
{
	Super::BeginPlay();
	PhotoPolicy = std::make_unique<FLuaScriptInstance>();
	PhotoPolicy->Load(this, "Content/Scripts/PhotoPuzzlePolicy.lua");
	ValidPreviewMaterial = MakePhotoMaterial(FVector4(0.04f, 0.9f, 0.7f, 0.57f), EMaterialBlendMode::Translucent);
	BlockedPreviewMaterial = MakePhotoMaterial(FVector4(1.0f, 0.12f, 0.08f, 0.57f), EMaterialBlendMode::Translucent);
	FPhotoPuzzlePiece& Bridge = PhotoPieces.Emplace_GetRef();
	Bridge.Mesh = UAssetManager::GetAssetByPath<UStaticMesh>(GetBridgePhoto().MeshPath);
	Bridge.Materials.Add(MakePhotoMaterial(FVector4(0.12f, 0.55f, 0.5f, 1), EMaterialBlendMode::Opaque));
	Bridge.BoxInPhoto = GetBridgePhoto().PlatformInPhoto;
	RebuildPreviews();

	PhotoHUD = NewObject<UUserWidget>();
	auto* Canvas = NewObject<UCanvasPanel>(PhotoHUD);
	PhotoFrame = NewObject<UPhotoPuzzleFrame>(Canvas);
	PhotoFrame->Anchors = FVector4(0, 0, 1, 1);
	PhotoFrame->Offsets = FVector4(0, 0, 0, 0);
	PhotoFrame->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	Canvas->AddChild(PhotoFrame);

	PhotoImage = NewObject<UPhotoPuzzleImage>(Canvas);
	PhotoImage->TexturePath = GetBridgePhoto().ImagePath;
	PhotoImage->OnLoaded();
	PhotoImage->Anchors = FVector4(1, 1, 1, 1);
	PhotoImage->Offsets = FVector4(-28, -74, 300, 188);
	PhotoImage->AlignmentX = 1;
	PhotoImage->AlignmentY = 1;
	PhotoImage->Visibility = static_cast<int32>(EUIVisibility::Hidden);
	Canvas->AddChild(PhotoImage);

	PhotoPrompt = NewObject<UTextBlock>(Canvas);
	PhotoPrompt->Anchors = FVector4(0.5f, 1, 0.5f, 1);
	PhotoPrompt->Offsets = FVector4(0, -28, 0, 0);
	PhotoPrompt->AlignmentX = 0.5f;
	PhotoPrompt->AlignmentY = 1;
	PhotoPrompt->FontSize = 24;
	Canvas->AddChild(PhotoPrompt);

	PhotoHUD->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	PhotoHUD->SetRootWidget(Canvas);
	PhotoHUD->SetOwningWorld(GetWorld());
	PhotoHUD->OnDestroyed = [this]() {
		PhotoHUD = nullptr;
		PhotoFrame = nullptr;
		PhotoImage = nullptr;
		PhotoPrompt = nullptr;
	};
	PhotoHUD->AddToViewport();
	if (!PhotoHUD->IsInViewport())
		PhotoHUD->Destroy();
}

void APhotoPuzzlePlayerController::EndPlay()
{
	if (bRewinding)
		StopRewind();
	if (PhotoModifier.IsValid())
		PhotoModifier->CancelCapture();
	PendingCapture.reset();
	bCapturePending = false;
	ClearPreviews();
	PhotoPolicy.reset();
	if (PhotoHUD)
		PhotoHUD->Destroy();
	RewindSamples.Reset();
	DiscardPhotoEvents(RewindEvents.Num());
	CapturedTexture.reset();
	Super::EndPlay();
}

void APhotoPuzzlePlayerController::OnPhotoCaptured(UTexture2D* Texture, const FSceneView& View, const FPhotoFrame& Frame)
{
	bCapturePending = false;
	TSharedPtr<UTexture2D> NewTexture(Texture);
	if (!NewTexture)
	{
		CaptureStatus = "Capture failed";
		return;
	}

	const float FarDepth = std::min(CaptureMaxDepth, View.FarClip);
	if (Frame.Width == 0 || Frame.Height == 0 || View.ViewRect.Width <= 0.0f || View.ViewRect.Height <= 0.0f ||
		!std::isfinite(FarDepth) || FarDepth <= View.NearClip)
	{
		CaptureStatus = "Invalid photo volume";
		return;
	}

	UWorld& World = *GetWorld();
	auto Capture = std::make_unique<FPendingCapture>();
	const FTransform Anchor = GetPhotoAnchor(View.ViewLocation, View.ViewRotation, true, PlacementAngleSnap);
	const FMatrix AnchorMatrix = Anchor.GetLocalMatrix();
	const FMatrix WorldToAnchor = AnchorMatrix.Inverse();
	const FMatrix CroppedViewProjection = GetCroppedViewProjection(View, Frame);
	FFrustumPlanes Volume = ExtractFrustumPlanes(CroppedViewProjection);
	const float EyeDepth = FVector::Dot(View.ViewForward, View.ViewLocation);
	Volume.Planes[4] = {View.ViewForward, -EyeDepth - View.NearClip};
	Volume.Planes[5] = {-View.ViewForward, EyeDepth + FarDepth};

	for (ULevel* Level : World.GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			auto* Platform = Cast<APhotoPuzzlePlatform>(Actor);
			if (!Platform || World.IsPendingDestroy(Platform) || !PhotoProtection::CanCapture(Platform) ||
				!PhotoPolicy->QueryBool("CanCapture", Platform->GetName(), Platform->bPhotoCaptureTarget,
					Platform->IsPlacedPhotoPiece()))
				continue;

			const UStaticMeshComponent& Mesh = Platform->GetMesh();
			const UBoxComponent& Box = Platform->GetBox();
			UStaticMesh* Source = Mesh.GetStaticMesh();
			if (!Source || !Mesh.IsShown(true))
				continue;

			const FMatrix MeshToWorld = Mesh.GetWorldMatrix();
			const float Determinant = MeshToWorld.Determinant();
			if (Determinant == 0.0f || !std::isfinite(Determinant))
				continue;
			uint32 PlaneMask = FrustumAllPlanesMask;
			if (ClassifyBoxInFrustum(Mesh.CalcLocalBounds().GetWorldAABB(MeshToWorld), Volume, PlaneMask) == EFrustumTest::Outside)
				continue;

			if (Platform->HasDebugPhotoCut())
			{
				if (Platform->IntersectsPhotoVolume(Volume))
				{
					CaptureStatus = "Capture blocked - target already cut";
					return;
				}
				continue;
			}

			const FFrustumPlanes Local = ToLocalVolume(Volume, MeshToWorld);

			FPendingCapture::FTarget Target;
			FMeshCutIntersection Intersection;
			const auto Result = SubtractVolumeFromMeshCutSolid(Source->GetMeshData(), Platform->GetPhotoCutSolid(),
				Local.Planes, CaptureClipTolerance, Target.RemainingSolid, Target.RemainingMesh,
				Target.CutMaterialSlot, &Intersection);
			if (Result == EMeshSubtractResult::Unchanged)
				continue;
			if (Result != EMeshSubtractResult::Subtracted && Result != EMeshSubtractResult::Removed)
			{
				CaptureStatus = "Capture failed - unsupported geometry";
				return;
			}

			FPhotoPuzzlePiece Piece;
			Piece.CapturedMesh = std::move(Intersection.Mesh);
			Piece.CapturedSolid = std::move(Intersection.Solid);
			Piece.CutMaterialSlot = Intersection.CutMaterialSlot;

			Piece.CapturedMeshInPhoto = MeshToWorld * WorldToAnchor;
			const FTransform BoxToWorld(Box.GetWorldRotation(), Box.GetWorldLocation(), Box.GetWorldScale3D());
			Piece.BoxInPhoto = BoxToWorld.GetRelativeTransform(Anchor);
			Piece.MeshInBox = Mesh.GetTransform();
			Piece.BoxExtent = Box.BoxExtent;
			const UPrimitiveComponent& BodyComponent = Box.GetBodyInstance().IsValidBodyInstance() ||
				!Mesh.GetBodyInstance().IsValidBodyInstance()
				? static_cast<const UPrimitiveComponent&>(Box) : static_cast<const UPrimitiveComponent&>(Mesh);
			Piece.Mobility = BodyComponent.GetMobility();
			auto Settings = std::make_shared<FBodyInstance>();
			const FBodyInstance& Body = BodyComponent.GetBodyInstance();
			Settings->CopyBodyInstancePropertiesFrom(Body);
			if (Body.IsValidBodyInstance() && Piece.Mobility == EComponentMobility::Movable)
				Settings->bSimulatePhysics = Body.GetBodyType() == EPhysicsBodyType::Simulated;
			Piece.PhysicsSettings = std::move(Settings);
			Piece.bPhotoCaptureTarget = Platform->bPhotoCaptureTarget;
			for (int32 Slot = 0; Slot < Mesh.GetNumMaterials(); ++Slot)
				Piece.Materials.Add(Mesh.GetMaterial(Slot));
			Capture->Pieces.Add(std::move(Piece));
			Target.Platform = TWeakObjectPtr<APhotoPuzzlePlatform>(Platform);
			Target.Source = TWeakObjectPtr<UStaticMesh>(Source);
			Target.MeshToWorld = MeshToWorld;
			Capture->Targets.Add(std::move(Target));
		}

	// The render callback snapshots the intact scene. Apply changes on the next world tick.
	Capture->Texture = std::move(NewTexture);
	Capture->PhotoVolume = ToLocalVolume(Volume, AnchorMatrix);
	Capture->PhotoToClip = AnchorMatrix * CroppedViewProjection;
	Capture->Width = Frame.Width;
	Capture->Height = Frame.Height;
	PendingCapture = std::move(Capture);
	bCapturePending = true;
}

void APhotoPuzzlePlayerController::FinishPhotoCapture()
{
	auto Capture = std::move(PendingCapture);
	bCapturePending = false;
	UWorld& World = *GetWorld();
	FPhotoWorldChanges Changes;
	for (FPendingCapture::FTarget& Target : Capture->Targets)
	{
		APhotoPuzzlePlatform* Platform = Target.Platform.Get();
		if (!Platform || !Target.Source.IsValid() || World.IsPendingDestroy(Platform) ||
			!PhotoProtection::CanCapture(Platform) || Platform->GetMesh().GetStaticMesh() != Target.Source.Get() ||
			!(Platform->GetMesh().GetWorldMatrix() == Target.MeshToWorld) ||
			!Changes.PrepareCutResult(*Platform, std::move(Target.RemainingSolid), std::move(Target.RemainingMesh),
				Target.CutMaterialSlot))
		{
			CaptureStatus = "Capture failed - original kept";
			return;
		}
	}
	TArray<TWeakObjectPtr<APhotoPuzzlePlatform>> CutTargets;
	TArray<TWeakObjectPtr<AActor>> Spawned;
	if (!Changes.Apply(World, CutTargets, Spawned))
	{
		CaptureStatus = "Capture failed - original kept";
		return;
	}

	PushPhotoEvent(std::move(Spawned), {}, std::move(CutTargets));

	if (PhotoImage)
	{
		PhotoImage->SetTexture(Capture->Texture.get());
		PhotoImage->Offsets.Z = 300.0f * std::min(1.0f, static_cast<float>(Capture->Width) / Capture->Height);
		PhotoImage->Offsets.W = PhotoImage->Offsets.Z * Capture->Height / Capture->Width;
	}
	CapturedTexture = std::move(Capture->Texture);
	VolumeInPhoto = Capture->PhotoVolume;
	PhotoToClip = Capture->PhotoToClip;
	PhotoPieces = std::move(Capture->Pieces);
	if (PhotoImage)
		PhotoImage->SetMeshOverlay(PhotoPieces, PhotoToClip);
	bPhotoUsed = false;
	bPhotoPreviewDirty = true;
	CaptureStatus = PhotoPieces.IsEmpty() ? "Photo captured (no geometry)" : "Photo captured";
	KRS_LOG(Info, "[PhotoPuzzle] Captured {} pieces and cut {} sources", PhotoPieces.Num(), Changes.Num());
}

void UPhotoPuzzleImage::SetMeshOverlay(const TArray<FPhotoPuzzlePiece>& Pieces, const FMatrix& PhotoToClip)
{
	OverlayTriangles.Reset();
	for (const FPhotoPuzzlePiece& Piece : Pieces)
	{
		const FStaticMeshData& Mesh = Piece.CapturedMesh;
		const FMatrix LocalToClip = Piece.CapturedMeshInPhoto * PhotoToClip;
		TArray<FVector2> Positions;
		Positions.Reserve(Mesh.Vertices.Num());
		for (const FVertex& Vertex : Mesh.Vertices)
		{
			const FVector4 Clip = LocalToClip.TransformFVector4(FVector4(Vertex.Position, 1.0f));
			const float U = std::clamp(0.5f + 0.5f * Clip.X / Clip.W, 0.0f, 1.0f);
			const float V = std::clamp(0.5f - 0.5f * Clip.Y / Clip.W, 0.0f, 1.0f);
			Positions.Add(FVector2(U, V));
		}
		for (const FStaticMeshSection& Section : Mesh.Sections)
		{
			const bool bCut = static_cast<int32>(Section.MaterialSlotIndex) == Piece.CutMaterialSlot;
			for (uint32 Index = Section.StartIndex; Index < Section.StartIndex + Section.IndexCount; Index += 3)
				OverlayTriangles.Add({{Positions[Mesh.Indices[Index]], Positions[Mesh.Indices[Index + 1]],
					Positions[Mesh.Indices[Index + 2]]}, bCut});
		}
	}
}

void APhotoPuzzlePlayerController::ClearPreviews()
{
	for (UStaticMeshComponent* Preview : PlacementPreviews)
	{
		auto* Anchor = Preview->GetAttachParent();
		DestroyComponent(Preview);
		DestroyComponent(Anchor);
	}
	PlacementPreviews.Reset();
	PreviewMeshes.Reset();
}

void APhotoPuzzlePlayerController::RebuildPreviews()
{
	ClearPreviews();
	for (const FPhotoPuzzlePiece& Piece : PhotoPieces)
	{
		auto* Anchor = Cast<USceneComponent>(AddComponent(USceneComponent::StaticClass(), NAME_None));
		auto* Preview = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None));
		Preview->SetupAttachment(Anchor);
		Preview->SetVisibility(false);
		Preview->SetCollisionProfileName(FName("NoCollision"));
		Preview->bCastShadow = false;
		Preview->SetTransform(Piece.MeshInBox);
		if (CapturedTexture)
		{
			auto& PreviewMesh = PreviewMeshes.Emplace_GetRef(
				MakePhotoMesh(this, Piece.CapturedMesh, Piece.Materials, Piece.CutMaterialSlot));
			Preview->SetStaticMesh(PreviewMesh.get());
		}
		else
			Preview->SetStaticMesh(Piece.Mesh);
		PlacementPreviews.Add(Preview);
	}
}

void APhotoPuzzlePlayerController::UpdatePlacement(APhotoPuzzleCharacter& Character)
{
	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);
	const FTransform Anchor = GetPhotoAnchor(View.Location, View.Rotation, CapturedTexture != nullptr, PlacementAngleSnap);
	if (CapturedTexture)
		PlacementVolume = ToLocalVolume(VolumeInPhoto, Anchor.GetLocalMatrix().Inverse());

	bCanPlace = !PhotoPieces.IsEmpty();
	for (int32 Index = 0; Index < PhotoPieces.Num(); ++Index)
	{
		const FPhotoPuzzlePiece& Piece = PhotoPieces[Index];
		const FTransform Box = PlaceBox(Piece.BoxInPhoto, Anchor);
		UStaticMeshComponent* Preview = PlacementPreviews[Index];
		Preview->GetAttachParent()->SetTransform(Box);
		if (!(CapturedTexture ? Preview->GetStaticMesh() : Piece.Mesh))
			bCanPlace = false;
	}
	if (CapturedTexture && bCanPlace)
	{
		TArray<APhotoPuzzlePlatform*> Targets;
		bCanPlace = FindCutTargets(Targets);
	}

	UMaterial* Material = bCanPlace ? ValidPreviewMaterial : BlockedPreviewMaterial;
	for (UStaticMeshComponent* Preview : PlacementPreviews)
		for (int32 Slot = 0; Slot < Preview->GetNumMaterials(); ++Slot)
			if (Preview->GetMaterial(Slot) != Material)
				Preview->SetMaterial(Slot, Material);
}

bool APhotoPuzzlePlayerController::FindCutTargets(TArray<APhotoPuzzlePlatform*>& OutTargets) const
{
	for (ULevel* Level : GetWorld()->GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || GetWorld()->IsPendingDestroy(Actor) || !PhotoProtection::CanOverwrite(Actor))
				continue;

			auto* Platform = Cast<APhotoPuzzlePlatform>(Actor);
			if (!Platform)
			{
				for (UActorComponent* Component : Actor->GetComponents())
				{
					const auto* Primitive = Cast<UPrimitiveComponent>(Component);
					if (!Primitive || !Primitive->IsQueryCollisionEnabled() ||
						Primitive->GetCollisionObjectType() != ECC_WorldStatic)
						continue;

					const auto* Mesh = Cast<UStaticMeshComponent>(Component);
					if (Mesh && Mesh->IsEditorIcon())
						continue;
					if (!VolumeMayIntersectBounds(PlacementVolume, *Primitive))
						continue;

					if (Mesh && Mesh->GetStaticMesh())
					{
						const FFrustumPlanes Local = ToLocalVolume(PlacementVolume, Mesh->GetWorldMatrix());
						if (TestClosedConvexMeshVolume(Mesh->GetStaticMesh()->GetMeshData(), Local.Planes,
							CaptureClipTolerance) == EMeshClipResult::Empty)
							continue;
					}
					if (!PhotoPolicy->QueryBool("CanPlaceOver", Actor->GetName(), false))
						return false;
				}
				continue;
			}
			if (!Platform->IntersectsPhotoVolume(PlacementVolume))
				continue;

			const FString Name = Platform->GetName();
			const bool bCut = PhotoPolicy->QueryBool("CanCut", Name, false);
			if ((bCut && Platform->HasDebugPhotoCut()) ||
				!PhotoPolicy->QueryBool("CanPlaceOver", Name, bCut))
				return false;
			if (bCut)
				OutTargets.Add(Platform);
		}
	return true;
}

void APhotoPuzzlePlayerController::PlacePhoto()
{
	if (CapturedTexture)
	{
		FPhotoWorldChanges Changes;
		TArray<APhotoPuzzlePlatform*> Targets;
		TArray<TWeakObjectPtr<APhotoPuzzlePlatform>> CutTargets;
		TArray<TWeakObjectPtr<AActor>> Spawned;
		const auto PrepareAndApply = [&]()
		{
			if (!FindCutTargets(Targets))
				return false;
			for (APhotoPuzzlePlatform* Target : Targets)
				if (!Changes.PrepareCut(*Target, PlacementVolume))
					return false;
			for (int32 Index = 0; Index < PhotoPieces.Num(); ++Index)
			{
				const FTransform& Box = PlacementPreviews[Index]->GetAttachParent()->GetTransform();
				if (!Changes.PreparePiece(*GetWorld(), PhotoPieces[Index], Box))
					return false;
			}
			return Changes.Apply(*GetWorld(), CutTargets, Spawned);
		};

		if (!PrepareAndApply())
		{
			PlacementStatus = "Placement failed - photo kept";
			KRS_LOG(Warning, "[PhotoPuzzle] {}", PlacementStatus);
			return;
		}

		PushPhotoEvent(std::move(Spawned), {}, std::move(CutTargets));
		bPhotoUsed = true;
		bPhotoHeld = false;
		KRS_LOG(Info, "[PhotoPuzzle] Placed {} pieces and cut {} targets", PhotoPieces.Num(),
			Changes.Num() - PhotoPieces.Num());
		return;
	}

	UWorld& World = *GetWorld();
	TArray<AActor*> Overwritten;
	for (int32 Index = 0; Index < PhotoPieces.Num(); ++Index)
	{
		const FTransform& Box = PlacementPreviews[Index]->GetAttachParent()->GetTransform();
		const FCollisionShape Shape = FCollisionShape::MakeBox(PhotoPieces[Index].BoxExtent * Box.Scale.GetAbs());
		TArray<FOverlapResult> Overlaps;
		World.OverlapMultiByChannel(Overlaps, Box.Location, Box.Rotation, ECC_WorldStatic, Shape, FCollisionQueryParams());
		for (const FOverlapResult& Overlap : Overlaps)
		{
			AActor* Actor = Overlap.GetActor();
			const USceneComponent* Root = Actor ? Actor->GetRootComponent() : nullptr;
			if (!Overlap.bBlockingHit || !Root || !Root->IsShown(true) || Cast<APawn>(Actor) ||
				World.IsPendingDestroy(Actor) || !PhotoProtection::CanOverwrite(Actor))
				continue;
			if (ClassifyOverwrite(*Actor, Box, PhotoPieces[Index].BoxExtent) == EPhotoOverwrite::Removed)
				Overwritten.AddUnique(Actor);
		}
	}

	// 스폰이 실패하면 아래에서 되돌린다
	for (AActor* Actor : Overwritten)
		SetOverwritten(*Actor, true);

	TArray<TWeakObjectPtr<AActor>> Placed;
	for (int32 Index = 0; Index < PhotoPieces.Num(); ++Index)
	{
		const FTransform& Box = PlacementPreviews[Index]->GetAttachParent()->GetTransform();
		auto* Platform = World.SpawnActor<APhotoPuzzlePlatform>(NAME_None, &Box);
		if (!Platform)
		{
			for (const auto& Partial : Placed)
				if (Partial.IsValid())
					World.DestroyActor(Partial.Get());
			for (AActor* Actor : Overwritten)
				SetOverwritten(*Actor, false);
			return;
		}
		Platform->ApplyPhotoPiece(PhotoPieces[Index]);
		Placed.Add(Platform);
	}

	TArray<TWeakObjectPtr<AActor>> OverwrittenPtrs;
	for (AActor* Actor : Overwritten)
		OverwrittenPtrs.Add(Actor);
	PushPhotoEvent(std::move(Placed), std::move(OverwrittenPtrs));
	KRS_LOG(Info, "[PhotoPuzzle] Overwrote {} actors", Overwritten.Num());
	bPhotoUsed = true;
	bPhotoHeld = false;
	KRS_LOG(Info, "[PhotoPuzzle] Placed {} pieces", RewindEvents[RewindEvents.Num() - 1].Spawned.Num());
}

bool APhotoPuzzlePlayerController::StartAutoRewind()
{
	if (!bRewindEnabled || RewindSamples.Num() < 2)
		return false;
	const float MinTime = RewindSamples[0].Time;
	const float Base = bHasGroundedSample ? LastGroundedTime : std::max(MinTime, RecordTime - 1.5f);
	return StartRewind(true, std::clamp(Base - 0.25f, MinTime, RecordTime));
}

void APhotoPuzzlePlayerController::SetRewindEnabled(bool bInEnabled)
{
	bRewindEnabled = bInEnabled;
	if (!bRewindEnabled && bRewinding)
		StopRewind();
}

void APhotoPuzzlePlayerController::PushPhotoEvent(TArray<TWeakObjectPtr<AActor>> Spawned, TArray<TWeakObjectPtr<AActor>> Overwritten,
	TArray<TWeakObjectPtr<APhotoPuzzlePlatform>> CutTargets)
{
	FRewindPhotoEvent& Ev = RewindEvents.Emplace_GetRef();
	Ev.Time = RecordTime;
	Ev.Spawned = std::move(Spawned);
	Ev.Overwritten = std::move(Overwritten);
	Ev.CutTargets = std::move(CutTargets);
	Ev.Pieces = PhotoPieces;
	Ev.Volume = VolumeInPhoto;
	Ev.PhotoToClip = PhotoToClip;
	Ev.Texture = CapturedTexture;
	if (PhotoImage)
		Ev.ImageSize = FVector2(PhotoImage->Offsets.Z, PhotoImage->Offsets.W);
	Ev.Status = CaptureStatus;
	Ev.bHeld = bPhotoHeld;
	Ev.bUsed = bPhotoUsed;
}

void APhotoPuzzlePlayerController::ApplyPhotoEvent(const FRewindPhotoEvent& Ev)
{
	for (const auto& ActorPtr : Ev.Spawned)
		if (AActor* Actor = ActorPtr.Get(); Actor && !GetWorld()->IsPendingDestroy(Actor))
			GetWorld()->DestroyActor(Actor);
	for (const auto& ActorPtr : Ev.Overwritten)
		if (AActor* Actor = ActorPtr.Get(); Actor && !GetWorld()->IsPendingDestroy(Actor))
			SetOverwritten(*Actor, false);

	for (const auto& TargetPtr : Ev.CutTargets)
		if (APhotoPuzzlePlatform* Target = TargetPtr.Get(); Target && !GetWorld()->IsPendingDestroy(Target))
			Target->UndoPhotoCut();

	VolumeInPhoto = Ev.Volume;
	PhotoToClip = Ev.PhotoToClip;
	PlacementStatus.clear();
	PhotoPieces = Ev.Pieces;
	CapturedTexture = Ev.Texture;
	CaptureStatus = Ev.Status;
	bPhotoHeld = Ev.bHeld;
	bPhotoUsed = Ev.bUsed;
	bPhotoPreviewDirty = true;

	if (PhotoImage)
	{
		if (CapturedTexture)
		{
			PhotoImage->SetTexture(CapturedTexture.get());
			PhotoImage->Offsets.Z = Ev.ImageSize.X;
			PhotoImage->Offsets.W = Ev.ImageSize.Y;
			PhotoImage->SetMeshOverlay(PhotoPieces, PhotoToClip);
		}
		else
		{
			PhotoImage->TexturePath = GetBridgePhoto().ImagePath;
			PhotoImage->OnLoaded();
			PhotoImage->Offsets.Z = 300.0f;
			PhotoImage->Offsets.W = 188.0f;
			PhotoImage->SetMeshOverlay({}, FMatrix());
		}
	}
}

void APhotoPuzzlePlayerController::RecordRewindSample(APhotoPuzzleCharacter& Character, float DeltaTime)
{
	const bool bGrounded = Character.CharacterMovementComponent->IsMovingOnGround();
	if (RewindSamples.IsEmpty())
	{
		RewindSamples.Add({0.0f, Character.GetActorLocation(), ControlRotation, bGrounded});
		if (bGrounded) { LastGroundedTime = 0.0f; bHasGroundedSample = true; }
		return;
	}

	RecordTime += DeltaTime;
	SampleAccum += DeltaTime;
	if (bGrounded) { LastGroundedTime = RecordTime; bHasGroundedSample = true; }

	if (SampleAccum < RewindSampleInterval)
		return;
	SampleAccum = std::fmod(SampleAccum, RewindSampleInterval);
	RewindSamples.Add({RecordTime, Character.GetActorLocation(), ControlRotation, bGrounded});

	if (RewindSamples.Num() > MaxRewindSamples)
	{
		RewindSamples.RemoveAt(0, RewindSamples.Num() - MaxRewindSamples);
		int32 Drop = 0;
		while (Drop < RewindEvents.Num() && RewindEvents[Drop].Time < RewindSamples[0].Time)
			++Drop;
		if (Drop > 0)
			DiscardPhotoEvents(Drop);
	}
}

void APhotoPuzzlePlayerController::DiscardPhotoEvents(int32 Count)
{
	if (Count == 0)
		return;

	for (int32 Index = 0; Index < Count; ++Index)
		for (const auto& TargetPtr : RewindEvents[Index].CutTargets)
			if (APhotoPuzzlePlatform* Target = TargetPtr.Get(); Target && !GetWorld()->IsPendingDestroy(Target))
				Target->DiscardOldestPhotoCut();
	RewindEvents.RemoveAt(0, Count);
}

bool APhotoPuzzlePlayerController::StartRewind(bool bAuto, float TargetTime)
{
	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (!bRewindEnabled || !Character || RewindSamples.IsEmpty())
		return false;

	if (bRewinding)
	{
		if (!bAuto) bAutoRewind = false;
		return true;
	}

	if (RecordTime - RewindSamples[RewindSamples.Num() - 1].Time > 0.001f)
		RewindSamples.Add({RecordTime, Character->GetActorLocation(), ControlRotation,
			Character->CharacterMovementComponent->IsMovingOnGround()});
	if (RewindSamples.Num() < 2)
		return false;

	if (bCapturePending)
	{
		if (PhotoModifier.IsValid())
			PhotoModifier->CancelCapture();
		PendingCapture.reset();
		bCapturePending = false;
	}

	bRewinding = true;
	bAutoRewind = bAuto;
	RewindTime = RecordTime;
	RewindTargetTime = std::clamp(TargetTime, RewindSamples[0].Time, RecordTime);
	RewindHoldTime = 0.0f;

	SetIgnoreMoveInput(true);
	SetIgnoreLookInput(true);
	Character->CharacterMovementComponent->StopMovementImmediately();
	Character->CharacterMovementComponent->SetComponentTickEnabled(false);
	return true;
}

void APhotoPuzzlePlayerController::TickRewind(APhotoPuzzleCharacter& Character, float DeltaTime)
{
	const float Dt = std::clamp(DeltaTime, 0.0f, 0.1f);
	RewindHoldTime += Dt;
	const float Speed = bAutoRewind ? 2.2f : std::min(5.0f, 1.5f + RewindHoldTime * 1.4f);
	const float MinTime = RewindSamples[0].Time;
	const float StopLimit = bAutoRewind ? std::max(MinTime, RewindTargetTime) : MinTime;

	RewindTime = std::max(StopLimit, RewindTime - Dt * Speed);
	const bool bAtStart = RewindTime <= MinTime + 1e-4f;

	while (!RewindEvents.IsEmpty() &&
		(bAtStart ? RewindEvents[RewindEvents.Num() - 1].Time >= RewindTime
		          : RewindEvents[RewindEvents.Num() - 1].Time > RewindTime))
	{
		FRewindPhotoEvent Ev = std::move(RewindEvents[RewindEvents.Num() - 1]);
		RewindEvents.Pop();
		ApplyPhotoEvent(Ev);
	}

	int32 Hi = RewindSamples.Num() - 1;
	while (Hi > 0 && RewindSamples[Hi - 1].Time >= RewindTime)
		--Hi;
	const int32 Lo = std::max(0, Hi - 1);
	const FRewindSample& A = RewindSamples[Lo];
	const FRewindSample& B = RewindSamples[Hi];
	const float Span = B.Time - A.Time;
	const float Alpha = (Lo != Hi && Span > 1e-5f) ? std::clamp((RewindTime - A.Time) / Span, 0.0f, 1.0f) : 0.0f;

	const FVector Loc = A.Location + (B.Location - A.Location) * Alpha;
	ControlRotation = FRotator(
		LerpAngle(A.ControlRotation.Pitch, B.ControlRotation.Pitch, Alpha),
		LerpAngle(A.ControlRotation.Yaw, B.ControlRotation.Yaw, Alpha), 0.0f);
	Character.CapsuleComponent->SetWorldLocationAndRotation(Loc, FRotator(0.0f, ControlRotation.Yaw, 0.0f), false);

	if (auto* PCM = GetCameraManager())
		PCM->VignetteIntensity += (0.55f - PCM->VignetteIntensity) * std::min(1.0f, Dt * 10.0f);

	if (PhotoHUD)
	{
		PhotoFrame->Visibility = static_cast<int32>(EUIVisibility::Hidden);
		PhotoImage->Visibility = static_cast<int32>(EUIVisibility::Hidden);
		char Buf[64];
		if (bAutoRewind)
			std::snprintf(Buf, sizeof(Buf), "<< AUTO REWIND");
		else
			std::snprintf(Buf, sizeof(Buf), "<< REWIND  %.1fx     Release R to resume", Speed);
		PhotoPrompt->SetText(Buf);
	}

	if (bAutoRewind && RewindTime <= StopLimit)
		StopRewind();
}

void APhotoPuzzlePlayerController::StopRewind()
{
	if (!bRewinding)
		return;

	int32 Keep = RewindSamples.Num();
	while (Keep > 1 && RewindSamples[Keep - 1].Time > RewindTime)
		--Keep;
	RewindSamples.SetNum(Keep);

	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	const bool bGrounded = !RewindSamples.IsEmpty() && RewindSamples[RewindSamples.Num() - 1].bGrounded;
	if (Character && (RewindSamples.IsEmpty() || std::fabs(RewindSamples[RewindSamples.Num() - 1].Time - RewindTime) > 0.001f))
		RewindSamples.Add({RewindTime, Character->GetActorLocation(), ControlRotation, bGrounded});

	RecordTime = RewindTime;
	SampleAccum = 0.0f;
	bHasGroundedSample = false;
	for (int32 i = RewindSamples.Num() - 1; i >= 0; --i)
	{
		if (RewindSamples[i].bGrounded) { LastGroundedTime = RewindSamples[i].Time; bHasGroundedSample = true; break; }
	}

	bRewinding = false;
	bAutoRewind = false;
	SetIgnoreMoveInput(false);
	SetIgnoreLookInput(false);
	if (Character)
	{
		Character->CharacterMovementComponent->StopMovementImmediately();
		Character->CharacterMovementComponent->SetMovementMode(bGrounded ? ECharacterMovementMode::Walking : ECharacterMovementMode::Falling);
		Character->CharacterMovementComponent->SetComponentTickEnabled(true);
	}
	if (auto* PCM = GetCameraManager())
		PCM->VignetteIntensity = 0.0f;
	if (bPhotoPreviewDirty)
	{
		RebuildPreviews();
		bPhotoPreviewDirty = false;
	}
}

void APhotoPuzzlePlayerController::ResetFrameInput()
{
	Super::ResetFrameInput();
	if (bRewinding && !bAutoRewind && !IsKeyDown(static_cast<int32>(EKeyCode::R)))
		StopRewind();
}

void APhotoPuzzlePlayerController::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (PendingCapture)
		FinishPhotoCapture();
	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (bRewinding && Character)
	{
		for (UStaticMeshComponent* Preview : PlacementPreviews)
			Preview->SetVisibility(false);
		TickRewind(*Character, DeltaTime);
		return;
	}
	if (Character)
		RecordRewindSample(*Character, DeltaTime);

	const bool bPreviewVisible = bPhotoHeld && Character;
	if (bPreviewVisible)
		UpdatePlacement(*Character);
	for (UStaticMeshComponent* Preview : PlacementPreviews)
		Preview->SetVisibility(bPreviewVisible);
	if (!PhotoHUD)
		return;

	PhotoFrame->Visibility = static_cast<int32>(bPhotoHeld ? EUIVisibility::Hidden : EUIVisibility::HitTestInvisible);
	PhotoImage->Visibility = static_cast<int32>(bPhotoHeld ? EUIVisibility::HitTestInvisible : EUIVisibility::Hidden);
	if (bCapturePending)
		PhotoPrompt->SetText("Taking photo...");
	else if (bPhotoUsed)
		PhotoPrompt->SetText("Cross to the exit     F  Take another photo     Hold R  Rewind");
	else if (bPhotoHeld && PhotoPieces.IsEmpty())
		PhotoPrompt->SetText("No captured geometry     E  Put photo away");
	else if (bPhotoHeld && !PlacementStatus.empty())
		PhotoPrompt->SetText(PlacementStatus + "     E  Put photo away");
	else if (bPhotoHeld && bCanPlace)
		PhotoPrompt->SetText("Left click  Place photo     G  Show capture mesh     E  Put photo away");
	else if (bPhotoHeld)
		PhotoPrompt->SetText("Placement blocked     G  Show capture mesh     E  Put photo away");
	else if (!CaptureStatus.empty())
		PhotoPrompt->SetText(CaptureStatus + "     F  Take photo     E  Hold photo     H  Change aspect     Hold R  Rewind");
	else
		PhotoPrompt->SetText("Turn around to see the photo platform     F  Take photo     E  Hold photo     H  Change aspect     Hold R  Rewind");
}

void APhotoPuzzlePlayerController::InputKey(int32 Key, bool bDown, const FVector2* ViewportPosition)
{
	const bool bPressed = bDown && !IsKeyDown(Key);
	const bool bReleased = !bDown && IsKeyDown(Key);
	Super::InputKey(Key, bDown, ViewportPosition);

	if (Key == static_cast<int32>(EKeyCode::R))
	{
		if (bPressed && !GetWorld()->IsPaused() && !RewindSamples.IsEmpty())
			StartRewind(false, RewindSamples[0].Time);
		else if (bReleased && !bAutoRewind)
			StopRewind();
		return;
	}

	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (!bPressed || !Character || GetWorld()->IsPaused() || bRewinding)
		return;

	if (Key == static_cast<int32>(EKeyCode::Space))
		Character->Jump();
	else if (Key == static_cast<int32>(EKeyCode::G) && bPhotoHeld && CapturedTexture && PhotoImage)
		PhotoImage->ToggleMeshOverlay();
	else if (Key == static_cast<int32>(EKeyCode::H) && !bPhotoHeld && !bCapturePending && PhotoFrame)
		PhotoFrame->FilmAspect = PhotoFrame->FilmAspect == FPhotoCameraState::FilmAspect ?
			FPhotoCameraState::HalfFrameAspect : FPhotoCameraState::FilmAspect;
	else if (Key == static_cast<int32>(EKeyCode::F) && !bPhotoHeld && !bCapturePending)
	{
		auto* CameraManager = GetCameraManager();
		if (!CameraManager || CameraManager->GetViewTarget().Target.Get() != Character || CameraManager->IsBlending())
			return;
		if (!PhotoModifier.IsValid())
		{
			auto* Modifier = NewObject<UCameraModifier_Photo>(CameraManager);
			CameraManager->AddCameraModifier(Modifier);
			PhotoModifier = Modifier;
		}
		bCapturePending = true;
		const float Aspect = PhotoFrame ? PhotoFrame->FilmAspect : FPhotoCameraState::FilmAspect;
		PhotoModifier->RequestPuzzleCapture(Aspect, [this](UTexture2D* Texture, const FSceneView& View, const FPhotoFrame& Frame) {
			OnPhotoCaptured(Texture, View, Frame);
		});
	}
	else if (Key == static_cast<int32>(EKeyCode::E) && !bPhotoUsed && !bCapturePending)
	{
		PlacementStatus.clear();
		bPhotoHeld = !bPhotoHeld;
		if (bPhotoHeld && bPhotoPreviewDirty)
		{
			RebuildPreviews();
			bPhotoPreviewDirty = false;
		}
	}
	else if (Key == static_cast<int32>(EKeyCode::LButton) && bPhotoHeld)
	{
		PlacementStatus.clear();
		UpdatePlacement(*Character);
		if (bCanPlace)
			PlacePhoto();
	}
}

APhotoPuzzleGameMode::APhotoPuzzleGameMode()
{
	DefaultPawnClass = APhotoPuzzleCharacter::StaticClass();
	PlayerControllerClass = APhotoPuzzlePlayerController::StaticClass();
}

APhotoPuzzlePlatform::APhotoPuzzlePlatform()
{
	Box = CreateDefaultSubobject<UBoxComponent>("PlatformBox");
	SetRootComponent(Box);
	Box->SetMobility(EComponentMobility::Static);
	Box->SetCollisionProfileName(FName("BlockAll"));
	Box->bGenerateOverlapEvents = false;

	Mesh = CreateDefaultSubobject<UStaticMeshComponent>("PlatformMesh");
	Mesh->SetupAttachment(Box);
	Mesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cube"));
	Mesh->SetCollisionProfileName(FName("NoCollision"));
}

APhotoPuzzlePlatform::~APhotoPuzzlePlatform() = default;

const UStaticMeshComponent& APhotoPuzzlePlatform::GetMesh() const
{
	return PhotoResultComponent ? *PhotoResultComponent : *Mesh;
}

bool APhotoPuzzlePlatform::IntersectsPhotoVolume(const FFrustumPlanes& WorldVolume) const
{
	if (PhotoCutSolid && !PhotoResultComponent)
		return false;
	const UStaticMeshComponent& Source = GetMesh();
	if (!Source.GetStaticMesh() || (!Source.IsShown(true) && !Box->IsQueryCollisionEnabled()))
		return false;

	if (!VolumeMayIntersectBounds(WorldVolume, Source))
		return false;

	const FFrustumPlanes Local = ToLocalVolume(WorldVolume, Source.GetWorldMatrix());
	if (PhotoCutSolid)
		return MeshCutSolidIntersectsVolume(*PhotoCutSolid, Local.Planes, CaptureClipTolerance);
	return TestClosedConvexMeshVolume(Source.GetStaticMesh()->GetMeshData(), Local.Planes, CaptureClipTolerance) !=
		EMeshClipResult::Empty;
}

UStaticMeshComponent* APhotoPuzzlePlatform::StagePhotoMesh(UStaticMesh& Result, const FTransform& RelativeTransform,
	const FBodyInstance* Settings, const FMeshCutSolid* MovableSolid)
{
	auto* Replacement = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None, false));
	if (!Replacement)
		return nullptr;

	Replacement->SetVisibility(false);
	Replacement->SetMobility(MovableSolid ? EComponentMobility::Movable : EComponentMobility::Static);
	Replacement->SetTransform(RelativeTransform);
	if (MovableSolid)
	{
		Box->SetMobility(EComponentMobility::Movable);
		auto Hulls = GetMeshCutSolidConvexHulls(*MovableSolid);
		const FMatrix MeshToBox = Replacement->GetWorldMatrix() * Box->GetWorldMatrix().Inverse();
		for (auto& Hull : Hulls)
			for (FVector& Point : Hull)
				Point = MeshToBox.TransformPosition(Point);
		if (!Box->PrepareConvexCollision(std::move(Hulls), *Settings))
		{
			DestroyComponent(Replacement);
			return nullptr;
		}
		Replacement->SetCollisionProfileName(FName("NoCollision"));
		Replacement->SetStaticMesh(&Result);
		return Replacement;
	}
	Result.UseRuntimeTriangleMeshCollision();
	const bool bPrepared = Settings ? Replacement->PrepareStaticMeshCollision(Result, *Settings)
		: Replacement->PrepareStaticMeshCollision(Result, FName("BlockAll"));
	if (!bPrepared)
	{
		DestroyComponent(Replacement);
		return nullptr;
	}
	return Replacement;
}

void APhotoPuzzlePlatform::CommitPhotoMesh(UStaticMeshComponent* Replacement, TUniquePtr<UStaticMesh> Result,
	std::shared_ptr<const FMeshCutSolid> Solid, bool bCut, bool bUseBoxPhysics)
{
	UStaticMeshComponent* Source = PhotoResultComponent ? PhotoResultComponent : Mesh;
	if (bCut)
	{
		auto Previous = std::make_unique<FPhotoCutState>();
		Previous->PreviousSolid = std::move(PhotoCutSolid);
		Previous->PreviousComponent = PhotoResultComponent;
		Previous->PreviousMesh = std::move(PhotoResultMesh);
		Previous->SourceCollision.CopyBodyInstancePropertiesFrom(Source->GetBodyInstance());
		Previous->BoxCollision.CopyBodyInstancePropertiesFrom(Box->GetBodyInstance());
		Previous->bSourceUsedDefaultCollision = Source->UsesDefaultCollision();
		Previous->bBoxUsedDefaultCollision = Box->UsesDefaultCollision();
		Previous->bSourceVisible = Source->IsVisible();
		PhotoCutHistory.Add(std::move(Previous));
	}
	PhotoResultMesh = std::move(Result);
	PhotoResultComponent = Replacement;
	PhotoCutSolid = std::move(Solid);

	Source->SetVisibility(false);
	Source->SetCollisionProfileName(FName("NoCollision"));
	if (!bUseBoxPhysics)
		Box->SetCollisionProfileName(FName("NoCollision"));
	if (Replacement)
	{
		Replacement->SetVisibility(true);
		if (bCut)
			Replacement->RegisterComponent();
	}
}

void APhotoPuzzlePlatform::UndoPhotoCut()
{
	if (PhotoCutHistory.IsEmpty())
		return;

	auto Previous = std::move(PhotoCutHistory.Last());
	PhotoCutHistory.Pop();
	if (PhotoResultComponent)
		DestroyComponent(PhotoResultComponent);
	PhotoResultComponent = Previous->PreviousComponent;
	PhotoResultMesh = std::move(Previous->PreviousMesh);
	PhotoCutSolid = std::move(Previous->PreviousSolid);

	UStaticMeshComponent* Source = PhotoResultComponent ? PhotoResultComponent : Mesh;
	Source->SetVisibility(Previous->bSourceVisible);
	Source->GetBodyInstance().CopyBodyInstancePropertiesFrom(Previous->SourceCollision);
	Source->SetUseDefaultCollision(Previous->bSourceUsedDefaultCollision);
	Source->RecreatePhysicsState();
	Box->GetBodyInstance().CopyBodyInstancePropertiesFrom(Previous->BoxCollision);
	Box->SetUseDefaultCollision(Previous->bBoxUsedDefaultCollision);
	Box->RecreatePhysicsState();
}

void APhotoPuzzlePlatform::DiscardOldestPhotoCut()
{
	if (PhotoCutHistory.IsEmpty())
		return;

	if (UStaticMeshComponent* Previous = PhotoCutHistory[0]->PreviousComponent)
		DestroyComponent(Previous);
	PhotoCutHistory.RemoveAt(0);
}

void APhotoPuzzlePlatform::ApplyPhotoPiece(const FPhotoPuzzlePiece& Piece)
{
	if (Box->BoxExtent != Piece.BoxExtent)
	{
		Box->BoxExtent = Piece.BoxExtent;
		Box->RecreatePhysicsState();
	}
	Mesh->SetTransform(Piece.MeshInBox);
	Mesh->SetStaticMesh(Piece.Mesh);
	for (int32 Slot = 0; Slot < Piece.Materials.Num(); ++Slot)
		Mesh->SetMaterial(Slot, Piece.Materials[Slot]);
	SetPhotoPieceCaptureMetadata(Piece);
}

void APhotoPuzzlePlatform::BeginPlay()
{
	Super::BeginPlay();
	UStaticMesh* Source = Mesh->GetStaticMesh();
	const FVector Extent = DebugCutHalfExtent;
	if (DebugSourceMesh || !Source || Extent.X <= 0.0f || Extent.Y <= 0.0f || Extent.Z <= 0.0f)
		return;

	// This PIE fixture uses a box centered at the mesh origin in mesh-local units.
	const FPlane Planes[] = {{XAxisVector, Extent.X}, {-XAxisVector, Extent.X},
		{YAxisVector, Extent.Y}, {-YAxisVector, Extent.Y}, {ZAxisVector, Extent.Z}, {-ZAxisVector, Extent.Z}};
	FStaticMeshData Result;
	int32 CutSlot = INDEX_NONE;
	const auto Status = SubtractVolumeFromClosedConvexMesh(Source->GetMeshData(), Planes, CaptureClipTolerance,
		Result, CutSlot);
	DebugSourceBoxSettings.CopyBodyInstancePropertiesFrom(Box->GetBodyInstance());
	bDebugBoxUsedDefaultCollision = Box->UsesDefaultCollision();
	DebugSourceMeshMobility = Mesh->GetMobility();
	if (Status == EMeshSubtractResult::Removed)
	{
		DebugSourceMesh = Source;
		Mesh->SetStaticMesh(nullptr);
		Box->SetCollisionProfileName(FName("NoCollision"));
		return;
	}
	if (Status != EMeshSubtractResult::Subtracted)
	{
		if (Status != EMeshSubtractResult::Unchanged)
			KRS_LOG(Warning, "[PhotoPuzzle] Debug volume subtraction failed ({})", static_cast<int32>(Status));
		return;
	}

	auto VertexBuffer = RenderCommand::CreateStaticVertexBuffer(Result.Vertices.GetData(),
		sizeof(FVertex) * static_cast<uint32>(Result.Vertices.Num()), sizeof(FVertex));
	auto IndexBuffer = RenderCommand::CreateStaticIndexBuffer(Result.Indices.GetData(), Result.Indices.Num());
	if (!VertexBuffer || !IndexBuffer)
	{
		KRS_LOG(Warning, "[PhotoPuzzle] Could not upload the debug volume subtraction mesh");
		return;
	}
	DebugResultMesh.reset(NewObject<UStaticMesh>(Mesh));
	UStaticMesh* CutMesh = DebugResultMesh.get();
	CutMesh->MeshData = std::move(Result);
	CutMesh->VertexBuffer = std::move(VertexBuffer);
	CutMesh->IndexBuffer = std::move(IndexBuffer);
	CutMesh->Materials = Source->Materials;
	CutMesh->Materials.SetNum(CutMesh->MeshData.MaterialSlots.Num());
	if (bDebugShowCavity)
	{
		DebugShellMaterial.reset(MakePhotoMaterial(FVector4(0.2f, 0.65f, 0.9f, 0.23f), EMaterialBlendMode::Translucent));
		for (int32 Slot = 0; Slot < CutMesh->Materials.Num(); ++Slot)
			CutMesh->Materials[Slot] = DebugShellMaterial.get();
	}
	if (CutSlot != INDEX_NONE)
	{
		DebugCutMaterial.reset(MakePhotoMaterial(FVector4(1.0f, 0.43f, 0.08f, 1.0f), EMaterialBlendMode::Opaque));
		CutMesh->Materials[CutSlot] = DebugCutMaterial.get();
	}
	CutMesh->RebuildRenderData();
	CutMesh->UseRuntimeTriangleMeshCollision();

	Mesh->SetMobility(EComponentMobility::Static);
	if (!Mesh->TrySetStaticMeshWithCollision(CutMesh, FName("BlockAll")))
	{
		Mesh->SetMobility(DebugSourceMeshMobility);
		DebugResultMesh.reset();
		DebugCutMaterial.reset();
		DebugShellMaterial.reset();
		KRS_LOG(Warning, "[PhotoPuzzle] Could not register the debug volume subtraction collision");
		return;
	}
	DebugSourceMesh = Source;
	// Keep the original box live until the replacement body is registered.
	Box->SetCollisionProfileName(FName("NoCollision"));
}

void APhotoPuzzlePlatform::EndPlay()
{
	if (PhotoResultComponent)
	{
		DestroyComponent(PhotoResultComponent);
		PhotoResultComponent = nullptr;
		PhotoResultMesh.reset();
	}
	for (const auto& Previous : PhotoCutHistory)
		if (Previous->PreviousComponent)
			DestroyComponent(Previous->PreviousComponent);
	PhotoCutHistory.Empty();
	PhotoCutSolid.reset();
	if (DebugSourceMesh)
	{
		Mesh->SetCollisionProfileName(FName("NoCollision"));
		Mesh->SetStaticMesh(DebugSourceMesh);
		Mesh->SetMobility(DebugSourceMeshMobility);
		Box->GetBodyInstance().CopyBodyInstancePropertiesFrom(DebugSourceBoxSettings);
		Box->SetUseDefaultCollision(bDebugBoxUsedDefaultCollision);
		DebugSourceMesh = nullptr;
		DebugResultMesh.reset();
		DebugCutMaterial.reset();
		DebugShellMaterial.reset();
	}
	Super::EndPlay();
}

APhotoPuzzleExit::APhotoPuzzleExit()
{
	auto* Box = CreateDefaultSubobject<UBoxComponent>("ExitBox");
	SetRootComponent(Box);
	Box->BoxExtent = FVector(65.0f, 120.0f, 120.0f);
	Box->SetCollisionProfileName(FName("Trigger"));
	Box->SetCollisionResponseToAllChannels(ECR_Ignore);
	Box->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);

	UStaticMesh* Cube = UAssetManager::GetAssetByPath<UStaticMesh>("Cube");
	UMaterial* MarkerMaterial = nullptr;
	if (const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial"))
	{
		MarkerMaterial = UMaterial::CreateInstance(Base);
		MarkerMaterial->BaseColor = FVector4(0.1f, 0.85f, 0.65f, 1.0f);
		MarkerMaterial->ShadingModel = EMaterialShadingModel::Unlit;
	}
	const auto AddMarker = [&](const char* Name, const FVector& Location, const FVector& Scale)
	{
		auto* Mesh = CreateDefaultSubobject<UStaticMeshComponent>(Name);
		Mesh->SetupAttachment(Box);
		Mesh->SetRelativeLocation(Location);
		Mesh->SetRelativeScale3D(Scale);
		Mesh->SetStaticMesh(Cube);
		Mesh->SetMaterial(0, MarkerMaterial);
		Mesh->SetCollisionProfileName(FName("NoCollision"));
	};
	AddMarker("LeftPost", FVector(0, -130, 5), FVector(0.3f, 0.2f, 2.5f));
	AddMarker("RightPost", FVector(0, 130, 5), FVector(0.3f, 0.2f, 2.5f));
	AddMarker("Lintel", FVector(0, 0, 140), FVector(0.3f, 2.8f, 0.2f));

	// 텔레포터(출구)는 찍히지도, 사진으로 덮여 지워지지도 않는다 (#5). 이미 눈에 띄는 색이라 보호 색은 입히지 않는다
	auto* Protection = CreateDefaultSubobject<UPhotoProtectionComponent>("PhotoProtection");
	Protection->bShowProtectedLook = false;
}

void APhotoPuzzleExit::BeginPlay()
{
	Super::BeginPlay();
	bReached = false;
	Cast<UBoxComponent>(GetRootComponent())->OnComponentBeginOverlap.AddDynamic(this, &APhotoPuzzleExit::HandleBeginOverlap);
}

void APhotoPuzzleExit::EndPlay()
{
	Cast<UBoxComponent>(GetRootComponent())->OnComponentBeginOverlap.RemoveAll(this);
	Super::EndPlay();
}

void APhotoPuzzleExit::HandleBeginOverlap(UPrimitiveComponent*, AActor* OtherActor, UPrimitiveComponent* OtherComponent)
{
	UWorld* World = GetWorld();
	APawn* Player = World->GetPlayerPawn();
	if (bReached || !Player || OtherActor != Player || OtherComponent != Player->GetRootComponent())
		return;
	bReached = true;
	if (auto* PC = Cast<APhotoPuzzlePlayerController>(World->GetPlayerController()))
		PC->SetRewindEnabled(false);
	KRS_LOG(Info, "[PhotoPuzzle] Exit reached");

	auto* Notice = NewObject<UUserWidget>();
	auto* Canvas = NewObject<UCanvasPanel>(Notice);
	auto* Message = NewObject<UTextBlock>(Canvas);
	Message->SetText("Exit reached");
	Message->Anchors = FVector4(0.5f, 0.0f, 0.5f, 0.0f);
	Message->Offsets = FVector4(0.0f, 60.0f, 0.0f, 0.0f);
	Message->AlignmentX = 0.5f;
	Notice->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	Canvas->AddChild(Message);
	Notice->SetRootWidget(Canvas);
	Notice->SetOwningWorld(World);
	Notice->AddToViewport();
	if (!Notice->IsInViewport())
		Notice->Destroy();
}
