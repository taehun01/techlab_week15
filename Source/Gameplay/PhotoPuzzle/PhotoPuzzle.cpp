#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoPuzzle.h"

#include "Asset/AssetManager.h"
#include "Camera/CameraComponent.h"
#include "Camera/CameraModifier_Photo.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/CharacterMovementComponent.h"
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

namespace
{
constexpr float PlacementGrid = 50.0f;
constexpr float CaptureClipTolerance = 0.001f;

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

FTransform GetPhotoAnchor(const FVector& Eye, float Yaw, bool bCaptured)
{
	const FQuat Rotation = FRotator(0, Snap(Yaw, 15.0f), 0).Quaternion();
	// Captured pieces retain their offsets around the camera on an upright placement grid.
	const FVector Origin = bCaptured ? Eye : Eye + FRotator(0, Yaw, 0).Quaternion().GetForwardVector() * 575.0f;
	return FTransform(Rotation, FVector(Snap(Origin.X, PlacementGrid), Snap(Origin.Y, PlacementGrid),
		bCaptured ? Snap(Origin.Z, 10.0f) : 0.0f));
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
	FFrustumPlanes CutPlanes{};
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
		const auto Status = SubtractVolumeFromClosedConvexMesh(Source.GetStaticMesh()->GetMeshData(),
			Local.Planes, CaptureClipTolerance, Result, CutSlot);
		if (Status == EMeshSubtractResult::Unchanged)
			return true;
		if (Status != EMeshSubtractResult::Subtracted && Status != EMeshSubtractResult::Removed)
			return false;

		FPreparedPhotoChange& Cut = Changes.Emplace_GetRef();
		Cut.Target = &Target;
		Cut.CutPlanes = Local;
		Cut.RelativeTransform = Source.GetTransform();
		if (Status == EMeshSubtractResult::Removed)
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
		Change.RelativeTransform = Piece.MeshInBox;
		Change.Mesh = MakePhotoMesh(Change.Target, Piece.CapturedMesh, Piece.Materials, Piece.CutMaterialSlot);
		return Change.Mesh != nullptr;
	}

	bool Apply(UWorld& World)
	{
		for (FPreparedPhotoChange& Change : Changes)
			if (Change.Mesh)
			{
				Change.Replacement = Change.Target->StagePhotoMesh(*Change.Mesh, Change.RelativeTransform);
				if (!Change.Replacement)
					return false;
			}
		for (const FPreparedPhotoChange& Change : Changes)
			if (Change.Replacement && !Change.Replacement->GetBodyInstance().AddToScene())
				return false;

		for (FPreparedPhotoChange& Change : Changes)
		{
			Change.Target->CommitPhotoMesh(Change.Replacement, std::move(Change.Mesh),
				Change.NewActor ? nullptr : &Change.CutPlanes);
			Change.Replacement = nullptr;
			if (Change.NewActor)
				World.FinishSpawningActor(std::move(Change.NewActor));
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
	};

	TUniquePtr<UTexture2D> Texture;
	TArray<FPhotoPuzzlePiece> Pieces;
	TArray<FTarget> Targets;
	FFrustumPlanes WorldVolume;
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
	if (GetActorLocation().Z < StartLocation.Z - 1000.0f)
	{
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
	if (PhotoModifier.IsValid())
		PhotoModifier->CancelCapture();
	PendingCapture.reset();
	bCapturePending = false;
	ClearPreviews();
	PhotoPolicy.reset();
	if (PhotoHUD)
		PhotoHUD->Destroy();
	delete CapturedTexture;
	CapturedTexture = nullptr;
	Super::EndPlay();
}

void APhotoPuzzlePlayerController::OnPhotoCaptured(UTexture2D* Texture, const FSceneView& View, const FPhotoFrame& Frame)
{
	bCapturePending = false;
	TUniquePtr<UTexture2D> NewTexture(Texture);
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
	const FTransform Anchor = GetPhotoAnchor(View.ViewLocation, View.ViewRotation.Yaw, true);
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
			if (!Platform || World.IsPendingDestroy(Platform) ||
				!PhotoPolicy->QueryBool("CanCapture", Platform->GetName(), Platform->bPhotoCaptureTarget))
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

			if (Platform->HasPhotoCut())
			{
				if (Platform->IntersectsPhotoVolume(Volume))
				{
					CaptureStatus = "Capture blocked - target already cut";
					return;
				}
				continue;
			}

			const FFrustumPlanes Local = ToLocalVolume(Volume, MeshToWorld);

			FPhotoPuzzlePiece Piece;
			const EMeshClipResult Result = ClipClosedConvexMesh(Source->GetMeshData(), Local.Planes, CaptureClipTolerance,
				Piece.CapturedMesh, Piece.CutMaterialSlot);
			if (Result != EMeshClipResult::Captured)
			{
				if (Result == EMeshClipResult::UnsupportedMesh)
				{
					CaptureStatus = "Capture failed - unsupported geometry";
					return;
				}
				continue;
			}

			Piece.CapturedMeshInPhoto = MeshToWorld * WorldToAnchor;
			const FTransform BoxToWorld(Box.GetWorldRotation(), Box.GetWorldLocation(), Box.GetWorldScale3D());
			Piece.BoxInPhoto = BoxToWorld.GetRelativeTransform(Anchor);
			Piece.MeshInBox = Mesh.GetTransform();
			Piece.BoxExtent = Box.BoxExtent;
			for (int32 Slot = 0; Slot < Mesh.GetNumMaterials(); ++Slot)
				Piece.Materials.Add(Mesh.GetMaterial(Slot));
			Capture->Pieces.Add(std::move(Piece));
			Capture->Targets.Add({TWeakObjectPtr<APhotoPuzzlePlatform>(Platform), TWeakObjectPtr<UStaticMesh>(Source),
				MeshToWorld});
		}

	// The render callback snapshots the intact scene. Apply changes on the next world tick.
	Capture->Texture = std::move(NewTexture);
	Capture->WorldVolume = Volume;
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
	for (const FPendingCapture::FTarget& Target : Capture->Targets)
	{
		APhotoPuzzlePlatform* Platform = Target.Platform.Get();
		if (!Platform || !Target.Source.IsValid() || World.IsPendingDestroy(Platform) || Platform->HasPhotoCut() ||
			Platform->GetMesh().GetStaticMesh() != Target.Source.Get() ||
			!(Platform->GetMesh().GetWorldMatrix() == Target.MeshToWorld) ||
			!Changes.PrepareCut(*Platform, Capture->WorldVolume))
		{
			CaptureStatus = "Capture failed - original kept";
			return;
		}
	}
	if (!Changes.Apply(World))
	{
		CaptureStatus = "Capture failed - original kept";
		return;
	}

	if (PhotoImage)
	{
		PhotoImage->SetTexture(Capture->Texture.get());
		PhotoImage->Offsets.Z = 300.0f * std::min(1.0f, static_cast<float>(Capture->Width) / Capture->Height);
		PhotoImage->Offsets.W = PhotoImage->Offsets.Z * Capture->Height / Capture->Width;
	}
	delete CapturedTexture;
	CapturedTexture = Capture->Texture.release();
	VolumeInPhoto = Capture->PhotoVolume;
	PhotoPieces = std::move(Capture->Pieces);
	if (PhotoImage)
		PhotoImage->SetMeshOverlay(PhotoPieces, Capture->PhotoToClip);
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
	const FTransform Anchor = GetPhotoAnchor(View.Location, View.Rotation.Yaw, CapturedTexture != nullptr);
	if (CapturedTexture)
		PlacementVolume = ToLocalVolume(VolumeInPhoto, Anchor.GetLocalMatrix().Inverse());
	bCanPlace = !PhotoPieces.IsEmpty();
	for (int32 Index = 0; Index < PhotoPieces.Num(); ++Index)
	{
		const FPhotoPuzzlePiece& Piece = PhotoPieces[Index];
		const FTransform Box = PlaceBox(Piece.BoxInPhoto, Anchor);
		PlacementPreviews[Index]->GetAttachParent()->SetTransform(Box);

		if (CapturedTexture)
		{
			bCanPlace &= PlacementPreviews[Index]->GetStaticMesh() != nullptr;
			continue;
		}

		const FCollisionShape Shape = FCollisionShape::MakeBox(Piece.BoxExtent * Box.Scale.GetAbs());
		TArray<FOverlapResult> Overlaps;
		if (!Piece.Mesh || GetWorld()->OverlapMultiByChannel(Overlaps, Box.Location, Box.Rotation,
			ECC_WorldStatic, Shape, FCollisionQueryParams()))
			bCanPlace = false;
	}
	if (CapturedTexture && bCanPlace)
	{
		TArray<APhotoPuzzlePlatform*> Targets;
		bCanPlace = FindCutTargets(Targets);
	}

	UMaterial* Material = bCanPlace ? ValidPreviewMaterial : BlockedPreviewMaterial;
	for (UStaticMeshComponent* Preview : PlacementPreviews)
	{
		for (int32 Slot = 0; Slot < Preview->GetNumMaterials(); ++Slot)
			if (Preview->GetMaterial(Slot) != Material)
				Preview->SetMaterial(Slot, Material);
	}
}

bool APhotoPuzzlePlayerController::FindCutTargets(TArray<APhotoPuzzlePlatform*>& OutTargets) const
{
	for (ULevel* Level : GetWorld()->GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || GetWorld()->IsPendingDestroy(Actor))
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
			if ((bCut && Platform->HasPhotoCut()) || !PhotoPolicy->QueryBool("CanPlaceOver", Name, bCut))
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
			return Changes.Apply(*GetWorld());
		};

		if (!PrepareAndApply())
		{
			PlacementStatus = "Placement failed - photo kept";
			KRS_LOG(Warning, "[PhotoPuzzle] {}", PlacementStatus);
			return;
		}

		bPhotoUsed = true;
		bPhotoHeld = false;
		KRS_LOG(Info, "[PhotoPuzzle] Placed {} pieces and cut {} targets", PhotoPieces.Num(),
			Changes.Num() - PhotoPieces.Num());
		return;
	}

	TArray<APhotoPuzzlePlatform*> Placed;
	for (int32 Index = 0; Index < PhotoPieces.Num(); ++Index)
	{
		const FTransform& Box = PlacementPreviews[Index]->GetAttachParent()->GetTransform();
		auto* Platform = GetWorld()->SpawnActor<APhotoPuzzlePlatform>(NAME_None, &Box);
		if (!Platform)
		{
			for (APhotoPuzzlePlatform* Partial : Placed)
				GetWorld()->DestroyActor(Partial);
			return;
		}
		Platform->ApplyPhotoPiece(PhotoPieces[Index]);
		Placed.Add(Platform);
	}
	bPhotoUsed = true;
	bPhotoHeld = false;
	KRS_LOG(Info, "[PhotoPuzzle] Placed {} pieces", Placed.Num());
}

void APhotoPuzzlePlayerController::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (PendingCapture)
		FinishPhotoCapture();
	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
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
		PhotoPrompt->SetText("Cross to the exit     F  Take another photo");
	else if (bPhotoHeld && PhotoPieces.IsEmpty())
		PhotoPrompt->SetText("No captured geometry     E  Put photo away");
	else if (bPhotoHeld && !PlacementStatus.empty())
		PhotoPrompt->SetText(PlacementStatus + "     E  Put photo away");
	else if (bPhotoHeld && bCanPlace)
		PhotoPrompt->SetText("Left click  Place photo     G  Show capture mesh     E  Put photo away");
	else if (bPhotoHeld)
		PhotoPrompt->SetText("Placement blocked     G  Show capture mesh     E  Put photo away");
	else if (!CaptureStatus.empty())
		PhotoPrompt->SetText(CaptureStatus + "     F  Take photo     E  Hold photo     H  Change aspect");
	else
		PhotoPrompt->SetText("Turn around to see the photo platform     F  Take photo     E  Hold photo     H  Change aspect");
}

void APhotoPuzzlePlayerController::InputKey(int32 Key, bool bDown, const FVector2* ViewportPosition)
{
	const bool bPressed = bDown && !IsKeyDown(Key);
	Super::InputKey(Key, bDown, ViewportPosition);
	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (!bPressed || !Character || GetWorld()->IsPaused())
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
	if (bPhotoCut && !PhotoResultComponent)
		return false;
	if (!Mesh->GetStaticMesh() || (!bPhotoCut && !GetMesh().IsShown(true) && !Box->IsQueryCollisionEnabled()))
		return false;

	const UStaticMeshComponent& Source = bPhotoCut ? *Mesh : GetMesh();
	if (!VolumeMayIntersectBounds(WorldVolume, Source))
		return false;

	const FFrustumPlanes Local = ToLocalVolume(WorldVolume, Source.GetWorldMatrix());
	const FStaticMeshData& Data = Source.GetStaticMesh()->GetMeshData();
	if (!bPhotoCut)
		return TestClosedConvexMeshVolume(Data, Local.Planes, CaptureClipTolerance) != EMeshClipResult::Empty;

	// The remaining solid is the source intersected with the outside of at least one old plane.
	FPlane TestPlanes[7];
	std::copy_n(Local.Planes, 6, TestPlanes);
	for (const FPlane& Previous : PreviousCutPlanes.Planes)
	{
		TestPlanes[6] = {-Previous.Normal, -Previous.Distance};
		if (TestClosedConvexMeshVolume(Data, TestPlanes, CaptureClipTolerance) != EMeshClipResult::Empty)
			return true;
	}
	return false;
}

UStaticMeshComponent* APhotoPuzzlePlatform::StagePhotoMesh(UStaticMesh& Result, const FTransform& RelativeTransform)
{
	auto* Replacement = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None, false));
	if (!Replacement)
		return nullptr;

	Replacement->SetVisibility(false);
	Replacement->SetMobility(EComponentMobility::Static);
	Replacement->SetTransform(RelativeTransform);
	Result.UseRuntimeTriangleMeshCollision();
	if (!Replacement->PrepareStaticMeshCollision(Result, FName("BlockAll")))
	{
		DestroyComponent(Replacement);
		return nullptr;
	}
	return Replacement;
}

void APhotoPuzzlePlatform::CommitPhotoMesh(UStaticMeshComponent* Replacement, TUniquePtr<UStaticMesh> Result,
	const FFrustumPlanes* CutPlanes)
{
	PhotoResultMesh = std::move(Result);
	PhotoResultComponent = Replacement;
	bPhotoCut = CutPlanes != nullptr;
	if (CutPlanes)
		PreviousCutPlanes = *CutPlanes;

	Mesh->SetVisibility(false);
	Mesh->SetCollisionProfileName(FName("NoCollision"));
	Box->SetCollisionProfileName(FName("NoCollision"));
	if (Replacement)
	{
		Replacement->SetVisibility(true);
		if (CutPlanes)
			Replacement->RegisterComponent();
	}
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
