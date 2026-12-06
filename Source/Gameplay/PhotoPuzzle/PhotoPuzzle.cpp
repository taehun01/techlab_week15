#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoPuzzle.h"
#include "Gameplay/PhotoPuzzle/PerspectivePhoto.h"
#include "Gameplay/PhotoPuzzle/PhotoAudio.h"
#include "Gameplay/PhotoPuzzle/PhotoBackdropCapture.h"
#include "Gameplay/PhotoPuzzle/PhotoCaptureCameraMath.h"
#include "Gameplay/PhotoPuzzle/PhotoCuttableComponent.h"
#include "Gameplay/PhotoPuzzle/PhotoGimmicks.h"
#include "Gameplay/PhotoPuzzle/PhotoInteraction.h"
#include "Gameplay/PhotoPuzzle/PhotoPlacementSafety.h"
#include "Gameplay/PhotoPuzzle/PhotoProtection.h"
#include "Gameplay/MainMenu/MainMenu.h"

#include "Asset/AssetManager.h"
#include "Camera/CameraComponent.h"
#include "Camera/CameraModifier_Photo.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/CharacterMovementComponent.h"
#include "Components/ParticleSystemComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Particles/ParticleSystem.h"
#include "Core/SlicingStats.h"
#include "Core/Windows/WindowsPlatformTime.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Level.h"
#include "Engine/PhotoCapture.h"
#include "Engine/World.h"
#include "GameFramework/Actor/PortalActor.h"
#include "GameFramework/Actor/StaticMeshActor.h"
#include "Launch/LaunchEngineLoop.h"
#include "Physics/BodyInstance.h"
#include "Physics/BodySetup.h"
#include "Render/Material.h"
#include "Render/RenderCommand.h"
#include "Render/Renderer.h"
#include "Render/SceneRenderer.h"
#include "Render/SceneView.h"
#include "Render/SceneViewTargets.h"
#include "Render/StaticMeshClipping.h"
#include "Render/Texture2D.h"
#include "Text/Font.h"
#include "UI/TextBlock.h"
#include "UI/UserWidget.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <sstream>

namespace
{
constexpr float CaptureClipTolerance = 0.001f;
constexpr float RewindSampleInterval = 0.05f;
constexpr double RewindVisualFadeSeconds = 0.24;
constexpr float RewindVisualStrength = 0.68f;
constexpr float QuickRewindVisualStrength = 0.94f;
constexpr float RewindBandBaseSpeed = 0.35f;
constexpr float QuickRewindBandSpeedMultiplier = 1.75f;
constexpr int32 MaxRewindSamples = 2400;
constexpr double RewindDoubleTapSeconds = 0.25;
constexpr double RewindHoldThresholdSeconds = 0.12;
constexpr float MinQuickRewindSeconds = 0.2f;
constexpr float MaxQuickRewindSeconds = 0.8f;
constexpr float QuickRewindReferenceSpeed = 12.0f;
constexpr float InteractTraceDistance = 350.0f;
constexpr float HeldItemDropDistance = 105.0f;
constexpr float HeldItemLerpSpeed = 18.0f;

// 텔레포터로 맵을 넘어왔는지. 새로 시작한 게임(PIE 포함)이면 false라서 도움말 기록을 지운다
bool GArrivedByTeleporter = false;
// 익힌 조작 도움말 (EKeyHint 비트). 텔레포터로 넘어가도 남아서 다시 띄우지 않는다
uint32 GLearnedKeyHints = 0;

enum EKeyHint : int32
{
	KeyHint_Move,
	KeyHint_Jump,
	KeyHint_Interact,
	KeyHint_HoldPhoto,
	KeyHint_AimPhoto,
	KeyHint_PlacePhoto,
	KeyHint_RotatePhoto,
	KeyHint_Rewind,
	KeyHint_RaiseCamera,
	KeyHint_AimCamera,
	KeyHint_TakePhoto,
	KeyHint_Count
};

// 조작 도움말을 이미 익혔는지 확인한다.
bool IsKeyHintLearned(int32 Hint) { return (GLearnedKeyHints & (1u << Hint)) != 0; }

// 키 이름은 APhotoPuzzlePlayerController::InputKey / APlayerController::ProcessPlayerInput의 실제 바인딩
void GetKeyHintContent(int32 Hint, TArray<FKeyHintCap>& OutCaps, FString& OutText)
{
	OutCaps.Reset();
	auto Key = [&OutCaps](const char* Label) { OutCaps.Add({EKeyHintIcon::Key, Label}); };
	auto Mouse = [&OutCaps](EKeyHintIcon Icon) { OutCaps.Add({Icon, ""}); };
	switch (Hint)
	{
	case KeyHint_Move: Key("W"); Key("A"); Key("S"); Key("D"); OutText = "이동"; break;
	case KeyHint_Jump: Key("Space"); OutText = "점프"; break;
	case KeyHint_Interact: Key("E"); OutText = "줍기 / 사용하기"; break;
	case KeyHint_HoldPhoto: Key("Q"); Mouse(EKeyHintIcon::MouseRight); OutText = "사진 꺼내기"; break;
	case KeyHint_AimPhoto: Mouse(EKeyHintIcon::MouseLeft); OutText = "사진 조준"; break;
	case KeyHint_PlacePhoto: Mouse(EKeyHintIcon::MouseLeft); OutText = "길게 눌러 사진 배치"; break;
	case KeyHint_RotatePhoto: Mouse(EKeyHintIcon::MouseWheel); OutText = "사진 회전"; break;
	case KeyHint_Rewind: Key("R"); OutText = "길게 눌러 되감기"; break;
	case KeyHint_RaiseCamera: Key("F"); OutText = "카메라 들기"; break;
	case KeyHint_AimCamera: Mouse(EKeyHintIcon::MouseRight); OutText = "뷰파인더 보기"; break;
	case KeyHint_TakePhoto: Mouse(EKeyHintIcon::MouseLeft); OutText = "사진 촬영"; break;
	default: OutText.clear(); break;
	}
}

int32 CountCodepoints(const FString& Text)
{
	int32 Count = 0;
	for (const unsigned char C : Text)
		if ((C & 0xC0) != 0x80)
			++Count;
	return Count;
}

// 한 줄이 짧으면 금방, 길면 오래 보여 준다
float GetSubtitleLineDuration(const FString& Line)
{
	return std::clamp(1.6f + 0.085f * static_cast<float>(CountCodepoints(Line)), 2.6f, 6.0f);
}

// 색상의 기존 알파에 위젯 투명도를 곱한다.
FLinearColor WithAlpha(FLinearColor Color, float Alpha)
{
	Color.A *= Alpha;
	return Color;
}

// 모서리가 둥근 채운 사각형. 둥근 부분은 가로 띠를 겹치지 않게 쌓아서 반투명이어도 얼룩이 없다
void AddRoundedRect(FUIDrawList& DrawList, const FUIRect& Rect, float Radius, const FLinearColor& Color)
{
	Radius = std::min(Radius, std::min(Rect.W, Rect.H) * 0.5f);
	if (Radius <= 0.5f)
	{
		DrawList.AddRect(Rect, Color);
		return;
	}
	DrawList.AddRect({Rect.X, Rect.Y + Radius, Rect.W, Rect.H - 2.0f * Radius}, Color);
	const int32 Steps = std::max(2, static_cast<int32>(std::ceil(Radius)));
	const float StepH = Radius / static_cast<float>(Steps);
	for (int32 i = 0; i < Steps; ++i)
	{
		const float Dy = Radius - (static_cast<float>(i) + 0.5f) * StepH;
		const float Inset = Radius - std::sqrt(std::max(0.0f, Radius * Radius - Dy * Dy));
		DrawList.AddRect({Rect.X + Inset, Rect.Y + i * StepH, Rect.W - 2.0f * Inset, StepH}, Color);
		DrawList.AddRect({Rect.X + Inset, Rect.Y + Rect.H - (i + 1) * StepH, Rect.W - 2.0f * Inset, StepH}, Color);
	}
}

// MSDF 폰트가 하나뿐이라 살짝 옮겨 두 번 그려 굵게 보이게 한다
void AddBoldText(FUIDrawList& DrawList, const FUIRect& Rect, const FString& Text, const UFont& Font, float Size,
	const FLinearColor& Color, int32 Justify, float Scale)
{
	DrawList.AddText(Rect, Text, Font, Size, Color, Justify);
	DrawList.AddText({Rect.X + 0.9f * Scale, Rect.Y, Rect.W, Rect.H}, Text, Font, Size, Color, Justify);
}

// 공백 기준으로 MaxWidth 안에 들어가게 줄을 나눈다
TArray<FString> WrapSubtitleText(const FString& Text, const UFont& Font, float Size, float MaxWidth)
{
	TArray<FString> Lines;
	FString Current;
	size_t Pos = 0;
	while (Pos <= Text.size())
	{
		size_t Space = Text.find(' ', Pos);
		if (Space == FString::npos)
			Space = Text.size();
		const FString Word = Text.substr(Pos, Space - Pos);
		const FString Candidate = Current.empty() ? Word : (Current + " " + Word);
		if (!Current.empty() && FUIDrawList::MeasureText(Candidate, Font, Size).X > MaxWidth)
		{
			Lines.Add(Current);
			Current = Word;
		}
		else
		{
			Current = Candidate;
		}
		Pos = Space + 1;
	}
	if (!Current.empty())
		Lines.Add(Current);
	return Lines;
}

// CreatePlane(100)은 XY 평면(UV: +X=오른쪽, +Y=위)이므로 카메라 정면(+X 앞, +Y 오른쪽, +Z 위)을 향하게 세운다
FQuat MakePlaneFacingCameraQuat()
{
	return FQuat::MakeFromAxisAngle(FVector(0.0f, 1.0f, 0.0f), PI * 0.5f) *
		FQuat::MakeFromAxisAngle(FVector(0.0f, 0.0f, 1.0f), PI * 0.5f);
}

FVector GetActorHalfExtent(const AActor& Actor)
{
	if (const auto* Box = Cast<UBoxComponent>(Actor.GetRootComponent()))
		return Box->GetScaledBoxExtent();
	FBox Bounds;
	if (Actor.TryGetActorBounds(Bounds))
	{
		const FVector Half = (Bounds.Max - Bounds.Min) * 0.5f;
		if (Half.X > 1.0f && Half.Y > 1.0f && Half.Z > 1.0f)
			return Half;
	}
	return FVector(22.0f, 22.0f, 22.0f);
}

float LerpAngle(float A, float B, float Alpha)
{
	float Delta = std::fmod(B - A, 360.0f);
	if (Delta > 180.0f) Delta -= 360.0f;
	else if (Delta < -180.0f) Delta += 360.0f;
	return A + Delta * Alpha;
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
FTransform GetPhotoAnchor(const FVector& Eye, const FRotator& ViewRotation, float AngleSnap, float RollOffsetDeg = 0.0f)
{
	// 2D 화면(Y-down)의 시계 방향(+) 회전과 맞추기 위해 3D Roll은 반대 부호로 적용한다
	const FQuat RollQuat = std::abs(RollOffsetDeg) > KINDA_SMALL_NUMBER
		? FRotator(0.0f, 0.0f, -RollOffsetDeg).Quaternion()
		: FQuat::Identity();

	// 카메라 시점(위치, pitch, yaw, roll) 그대로 따라간다.
	// 위치는 끊지 않는다. 끊으면 같은 시점에서도 사진 전체가 격자만큼 밀린다
	const FRotator Rotation(SnapAngle(ViewRotation.Pitch, AngleSnap), SnapAngle(ViewRotation.Yaw, AngleSnap),
		SnapAngle(ViewRotation.Roll, AngleSnap));
	return FTransform(Rotation.Quaternion() * RollQuat, Eye);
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

// Moved shared plane/frustum/backdrop helpers to PhotoAsset.h/.cpp
TSharedPtr<UTexture2D> MakeNonOwningTexturePtr(UTexture2D* Texture)
{
	return Texture ? TSharedPtr<UTexture2D>(Texture, [](UTexture2D*) {}) : TSharedPtr<UTexture2D>{};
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
	UMaterial* FallbackMat = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial");
	for (int32 Slot = 0; Slot < Mesh->Materials.Num(); ++Slot)
	{
		if (!Mesh->Materials[Slot])
			Mesh->Materials[Slot] = FallbackMat;
	}
	if (CutSlot != INDEX_NONE && !Mesh->Materials.IsEmpty())
		Mesh->Materials[CutSlot] = Mesh->Materials[0];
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

bool CanCutPortal(const APortalActor& Portal)
{
	return Portal.bPhotoCutTarget && PhotoProtection::CanOverwrite(&Portal);
}

EMeshSubtractResult CutPortalSurface(const UStaticMeshComponent& Source, const FFrustumPlanes& Volume, FStaticMeshData& Result)
{
	if (!Source.GetStaticMesh() || !Source.IsShown(true) || !VolumeMayIntersectBounds(Volume, Source))
		return EMeshSubtractResult::Unchanged;

	const FMatrix MeshToWorld = Source.GetWorldMatrix();
	const float Determinant = MeshToWorld.Determinant();
	if (Determinant == 0.0f || !std::isfinite(Determinant))
		return EMeshSubtractResult::Failed;

	const FFrustumPlanes Local = PhotoAsset::ToLocalVolume(Volume, MeshToWorld);
	return SubtractVolumeFromMeshSurface(Source.GetStaticMesh()->GetMeshData(),
		Local.Planes, CaptureClipTolerance, Result);
}

// 새 사진 시야를 가로막는 기존 배경판을 뚫기 위해 원평면을 확장한 절두체를 만든다.
FFrustumPlanes BuildBackdropCutVolume(const FFrustumPlanes& PlacementVolume, const FTransform& PlacementAnchor,
	const FStaticMeshData& NewBackdropMesh)
{
	FFrustumPlanes CutVolume = PlacementVolume;
	const FVector Forward = PlacementAnchor.GetForward().GetSafeNormal();
	if (Forward.SizeSquared() <= SMALL_NUMBER)
		return CutVolume;
	float BackdropFarDepth = 10000.0f;
	if (!NewBackdropMesh.Vertices.IsEmpty())
		BackdropFarDepth = std::max(BackdropFarDepth, NewBackdropMesh.AABB.Max.X + 200.0f);
	const float EyeDepth = FVector::Dot(Forward, PlacementAnchor.Location);
	CutVolume.Planes[5] = {-Forward, EyeDepth + BackdropFarDepth};
	return CutVolume;
}

FString GetStaticMeshLabel(const UStaticMesh* Mesh)
{
	if (!Mesh)
		return "None";
	if (!Mesh->GetPath().empty())
		return Mesh->GetPath();
	if (!Mesh->SourceObjPath.empty())
		return Mesh->SourceObjPath;
	return Mesh->GetName();
}

FString GetSolidInitFailureReason(const FMeshCutSolidInitResult& Init)
{
	if (!Init.ErrorMessage.empty())
		return Init.ErrorMessage;
	switch (Init.Error)
	{
	case EMeshCutSolidInitError::InvalidMeshData:
		return "Invalid mesh data";
	case EMeshCutSolidInitError::NonFiniteVertex:
		return "Mesh contains non-finite vertices";
	case EMeshCutSolidInitError::DegenerateTriangle:
		return "Mesh contains degenerate triangles";
	case EMeshCutSolidInitError::OpenOrNonManifold:
		return "Mesh is open or non-manifold";
	case EMeshCutSolidInitError::NonPositiveVolume:
		return "Mesh has non-positive volume";
	case EMeshCutSolidInitError::DecompositionFailed:
		return "Convex cell decomposition failed";
	default:
		return "Unsupported geometry";
	}
}

const FMeshCutSolid* ResolveCurrentCutSolid(const UStaticMesh& Source, const FMeshCutSolid* ExistingSolid,
	EMeshSubtractResult* OutErrorStatus = nullptr, FString* OutFailureReason = nullptr,
	ESlicingTargetMode* OutMode = nullptr, double* OutDecomposeMs = nullptr)
{
	if (OutDecomposeMs)
		*OutDecomposeMs = 0.0;
	if (ExistingSolid)
	{
		if (OutMode)
			*OutMode = ESlicingTargetMode::RemnantRecut;
		return ExistingSolid;
	}
	const bool bHadCache = Source.HasInitialCutSolidCache();
	const uint64 StartCycles = FPlatformTime::GetCycles64();
	const FMeshCutSolidInitResult& Init = Source.GetOrCreateInitialCutSolid();
	const double ElapsedMs = FPlatformTime::ToMilliseconds64(FPlatformTime::GetCycles64() - StartCycles);
	if (OutMode)
		*OutMode = bHadCache ? ESlicingTargetMode::InitialCacheReuse : ESlicingTargetMode::FirstDecompose;
	if (OutDecomposeMs)
		*OutDecomposeMs = bHadCache ? 0.0 : ElapsedMs;
	if (!Init.IsValid())
	{
		if (OutErrorStatus)
			*OutErrorStatus = GetMeshCutSolidInitSubtractResult(Init.Error);
		if (OutFailureReason)
			*OutFailureReason = GetSolidInitFailureReason(Init);
		return nullptr;
	}
	return Init.Solid.get();
}

struct FPreparedPhotoChange
{
	UPhotoCuttableComponent* Target = nullptr;
	APortalActor* Portal = nullptr;
	TUniquePtr<AActor> NewActor;
	TUniquePtr<UStaticMesh> Mesh;
	TSharedPtr<UTexture2D> FrozenShadowMap;
	EMaterialRenderStyle PhotoRenderStyle = EMaterialRenderStyle::Default;
	UStaticMeshComponent* Replacement = nullptr;
	FTransform RelativeTransform;
	FFrustumPlanes PortalWindowCut{};
	std::shared_ptr<const FMeshCutSolid> Solid;
	std::shared_ptr<const FBodyInstance> PhysicsSettings;
	bool bUseMovablePhysics = false;
	bool bSurfaceCut = false;
	int32 StatTargetIndex = INDEX_NONE;
};

class FPhotoWorldChanges
{
public:
	FString FailedAsset;
	FString FailureReason;

	~FPhotoWorldChanges()
	{
		for (FPreparedPhotoChange& Change : Changes)
		{
			if (!Change.Replacement)
				continue;
			if (Change.Target)
				Change.Target->CancelStagedPhotoMesh(Change.Replacement);
			else if (AActor* Owner = Change.Replacement->GetOwner())
				Owner->DestroyComponent(Change.Replacement);
			Change.Replacement = nullptr;
		}
	}

	bool SetFailure(const FString& Asset, const FString& Reason)
	{
		FailedAsset = Asset;
		FailureReason = Reason;
		return false;
	}

	bool PrepareCut(UPhotoCuttableComponent& Target, const FFrustumPlanes& WorldVolume,
		FSlicingEventRecord* StatsEvent = nullptr)
	{
		const UStaticMeshComponent* Source = Target.GetMesh();
		const UStaticMesh* StaticMesh = Source ? Source->GetStaticMesh() : nullptr;
		if (!StaticMesh)
			return true;

		FPhotoCutSubtractionResult CutResult;
		if (!Target.SubtractPhotoVolume(WorldVolume, CutResult))
		{
			return SetFailure(Target.GetAssetLabel(),
				CutResult.FailureReason.empty() ? FString("Volume subtraction failed") : CutResult.FailureReason);
		}
		if (CutResult.Status == EMeshSubtractResult::Unchanged)
			return true;

		int32 StatIndex = INDEX_NONE;
		if (StatsEvent)
		{
			StatIndex = StatsEvent->Targets.Num();
			FSlicingTargetRecord& Record = StatsEvent->Targets.Emplace_GetRef();
			Record.TargetName = Target.GetAssetLabel();
			if (CutResult.bUsedSurfaceCut)
				Record.Mode = ESlicingTargetMode::InitialCacheReuse;
			else if (CutResult.bUsedRemnantRecut)
				Record.Mode = ESlicingTargetMode::RemnantRecut;
			else if (CutResult.bHadInitialSolidCache)
				Record.Mode = ESlicingTargetMode::InitialCacheReuse;
			else
				Record.Mode = ESlicingTargetMode::FirstDecompose;
			Record.InputTriangles = StaticMesh->GetMeshData().Indices.Num() / 3;
			Record.CellsBefore = CutResult.CellsBefore;
			Record.CellsAfter = CutResult.CellsAfter;
			Record.DecomposeMs = CutResult.DecomposeMs;
			Record.CellCutMs = CutResult.CellCutMs;
			Record.BoundaryBuildMs = CutResult.BoundaryBuildMs;
		}

		return PrepareCutResult(Target, std::move(CutResult.RemainingSolid), std::move(CutResult.RemainingMesh),
			CutResult.CutMaterialSlot, CutResult.bUsedSurfaceCut, StatsEvent, StatIndex);
	}

	bool PrepareCutResult(UPhotoCuttableComponent& Target, std::shared_ptr<const FMeshCutSolid> Solid,
		FStaticMeshData Result, int32 CutSlot, bool bSurfaceCut, FSlicingEventRecord* StatsEvent = nullptr,
		int32 StatTargetIndex = INDEX_NONE)
	{
		const UStaticMeshComponent* Source = Target.GetMesh();
		if (!Source)
			return SetFailure(Target.GetAssetLabel(), "Missing target static mesh component");
		FPreparedPhotoChange& Cut = Changes.Emplace_GetRef();
		Cut.Target = &Target;
		Cut.FrozenShadowMap = Source->FrozenPhotoShadowMap;
		Cut.PhotoRenderStyle = Source->PhotoRenderStyle;
		Cut.Solid = std::move(Solid);
		Cut.RelativeTransform = Source->GetTransform();
		Cut.bSurfaceCut = bSurfaceCut;
		Cut.StatTargetIndex = StatTargetIndex;
		if (Result.Indices.IsEmpty())
			return true;

		TArray<UMaterial*> Materials;
		for (int32 Slot = 0; Slot < Source->GetNumMaterials(); ++Slot)
			Materials.Add(Source->GetMaterial(Slot));
		const uint64 PrepStart = FPlatformTime::GetCycles64();
		Cut.Mesh = PhotoCuttable::CreatePhotoMesh(Target.GetOwner(), std::move(Result), Materials, CutSlot);
		const double PrepMs = FPlatformTime::ToMilliseconds64(FPlatformTime::GetCycles64() - PrepStart);
		if (StatsEvent && StatTargetIndex >= 0 && StatTargetIndex < StatsEvent->Targets.Num())
			StatsEvent->Targets[StatTargetIndex].BufferPrepMs += PrepMs;
		if (Cut.Mesh)
			return true;
		// 메시 없는 항목이 남으면 Apply가 통째로 지운 것(Removed)으로 처리하므로 빼낸다
		Changes.Pop();
		return SetFailure(Target.GetAssetLabel(), "Failed to prepare render buffers");
	}

	bool PreparePortalCut(APortalActor& Portal, FStaticMeshData Result, const FFrustumPlanes& Volume)
	{
		TUniquePtr<UStaticMesh> Mesh;
		if (!Result.Indices.IsEmpty())
		{
			const UStaticMeshComponent& Source = *Portal.GetPhotoCutSource();
			TArray<UMaterial*> Materials;
			for (int32 Slot = 0; Slot < Source.GetNumMaterials(); ++Slot)
				Materials.Add(Source.GetMaterial(Slot));
			Mesh = MakePhotoMesh(&Portal, std::move(Result), Materials, INDEX_NONE);
			if (!Mesh)
				return SetFailure(Portal.GetName(), "Failed to prepare portal render buffers");
		}
		FPreparedPhotoChange& Cut = Changes.Emplace_GetRef();
		Cut.Portal = &Portal;
		Cut.Mesh = std::move(Mesh);
		Cut.PortalWindowCut = PhotoAsset::ToLocalVolume(Volume, Portal.GetWindowWorldMatrix());
		return true;
	}

	// 사진에 저장된 조명과 그림자 투영을 현재 배치 좌표계에 적용한다.
	static void ApplyFrozenLightToMaterial(UMaterial& Material, const FFrozenPhotoLightData& FrozenLight,
		const FMatrix& Placement, bool bUseShadow)
	{
		Material.bUseFrozenPhotoLight = true;
		Material.FrozenDirectionalDirection = Placement.TransformVector(FrozenLight.LocalDirectionalDirection).GetSafeNormal();
		Material.FrozenDirectionalColor = FrozenLight.DirectionalColor;
		Material.FrozenDirectionalIntensity = FrozenLight.DirectionalIntensity;
		Material.FrozenAmbientColorIntensity = FrozenLight.AmbientColorIntensity;
		Material.FrozenPhotoShadowMap = bUseShadow ? FrozenLight.ShadowMap : nullptr;
		if (bUseShadow && FrozenLight.ShadowMap)
			Material.FrozenPhotoWorldToShadowClip = Placement.Inverse() * FrozenLight.PhotoToShadowClip;
	}

	static TArray<UMaterial*> BuildFrozenLightMaterials(const TArray<UMaterial*>& SourceMaterials,
		const FFrozenPhotoLightData& FrozenLight, const FTransform& PlacementAnchor, bool bUseShadow)
	{
		if (!FrozenLight.bEnabled)
			return SourceMaterials;

		const FMatrix Placement = PlacementAnchor.GetLocalMatrix();

		TArray<UMaterial*> Result;
		Result.Reserve(SourceMaterials.Num());
		for (UMaterial* Src : SourceMaterials)
		{
			if (!Src)
			{
				Result.Add(nullptr);
				continue;
			}
			UMaterial* Inst = UMaterial::CreateInstance(Src);
			if (Inst && !Inst->IsUnlit())
				ApplyFrozenLightToMaterial(*Inst, FrozenLight, Placement, bUseShadow);
			Result.Add(Inst ? Inst : Src);
		}
		return Result;
	}

	static void ApplyFrozenLightToActor(AActor& Actor, const FFrozenPhotoLightData& FrozenLight, const FTransform& PlacementAnchor)
	{
		if (!FrozenLight.bEnabled)
			return;
		const FMatrix Placement = PlacementAnchor.GetLocalMatrix();

		for (UActorComponent* Comp : Actor.GetComponents())
		{
			auto* Mesh = Cast<UStaticMeshComponent>(Comp);
			if (!Mesh || Mesh->IsEditorIcon())
				continue;
			const bool bUseShadow = Mesh->GetMobility() == EComponentMobility::Static;
			if (bUseShadow)
				Mesh->FrozenPhotoShadowMap = FrozenLight.ShadowMap;
			for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
			{
				const UMaterial* Src = Mesh->GetMaterial(Slot);
				if (!Src || Src->IsUnlit())
					continue;
				UMaterial* Inst = UMaterial::CreateInstance(Src);
				if (!Inst)
					continue;
				ApplyFrozenLightToMaterial(*Inst, FrozenLight, Placement, bUseShadow);
				Mesh->SetMaterial(Slot, Inst);
			}
		}
	}

	bool PreparePiece(UWorld& World, const FPhotoPuzzlePiece& Piece, const FTransform& PieceWorldTransform,
		FSlicingEventRecord* StatsEvent = nullptr, const FFrozenPhotoLightData* FrozenLight = nullptr,
		const FTransform* PlacementAnchor = nullptr)
	{
		FPreparedPhotoChange& Change = Changes.Emplace_GetRef();
		Change.NewActor = World.CreateDeferredActor(AStaticMeshActor::StaticClass(), NAME_None, &PieceWorldTransform);
		auto* StaticActor = Cast<AStaticMeshActor>(Change.NewActor.get());
		Change.Target = StaticActor
			? Cast<UPhotoCuttableComponent>(StaticActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, false))
			: nullptr;
		if (!StaticActor || !Change.Target)
		{
			Changes.Pop();
			return SetFailure("PhotoPiece", "Failed to create deferred piece actor");
		}
		Change.Target->SetPhotoPieceCaptureMetadata(Piece);
		Change.PhysicsSettings = Piece.PhysicsSettings;
		Change.bUseMovablePhysics = Piece.Mobility == EComponentMobility::Movable && Piece.PhysicsSettings;
		if (Change.bUseMovablePhysics && !Piece.CapturedSolid)
		{
			Changes.Pop();
			return SetFailure("PhotoPiece", "Movable photo piece is missing FMeshCutSolid");
		}
		Change.Solid = Piece.CapturedSolid;
		Change.RelativeTransform = FTransform::Identity;
		const uint64 PrepStart = FPlatformTime::GetCycles64();
		const bool bUseShadow = !Change.bUseMovablePhysics && FrozenLight && FrozenLight->bEnabled && PlacementAnchor;
		if (bUseShadow)
			Change.FrozenShadowMap = FrozenLight->ShadowMap;
		const TArray<UMaterial*> PieceMaterials = (FrozenLight && FrozenLight->bEnabled && PlacementAnchor)
			? BuildFrozenLightMaterials(Piece.Materials, *FrozenLight, *PlacementAnchor, bUseShadow)
			: Piece.Materials;
		Change.Mesh = PhotoCuttable::CreatePhotoMesh(StaticActor, Piece.CapturedMesh, PieceMaterials, Piece.CutMaterialSlot);
		const double PrepMs = FPlatformTime::ToMilliseconds64(FPlatformTime::GetCycles64() - PrepStart);
		if (StatsEvent)
			StatsEvent->SpawnedBufferPrepMs += PrepMs;
		if (!Change.Mesh)
		{
			Changes.Pop();
			return SetFailure("PhotoPiece", "Failed to prepare piece render buffers");
		}
		return true;
	}

	bool Stage(FSlicingEventRecord* StatsEvent = nullptr)
	{
		if (bStaged)
			return true;
		for (FPreparedPhotoChange& Change : Changes)
			if (Change.Mesh)
			{
				const uint64 StageStart = FPlatformTime::GetCycles64();
				Change.Replacement = Change.Portal ? Change.Portal->StagePhotoCut(*Change.Mesh)
					: Change.Target->StagePhotoMesh(*Change.Mesh, Change.RelativeTransform,
						Change.PhysicsSettings.get(), Change.bUseMovablePhysics ? Change.Solid.get() : nullptr);
				const double StageMs = FPlatformTime::ToMilliseconds64(FPlatformTime::GetCycles64() - StageStart);
				if (StatsEvent)
				{
					if (Change.StatTargetIndex >= 0 && Change.StatTargetIndex < StatsEvent->Targets.Num())
						StatsEvent->Targets[Change.StatTargetIndex].PhysicsCookRegMs += StageMs;
					else if (Change.NewActor)
						StatsEvent->SpawnedPhysicsCookRegMs += StageMs;
				}
				if (!Change.Replacement)
				{
					const FString Asset = Change.Portal ? Change.Portal->GetName()
						: (Change.Target ? Change.Target->GetAssetLabel() : FString("PhotoPiece"));
					return SetFailure(Asset, "Failed to stage mesh or cook physics collision");
				}
			}
		bStaged = true;
		return true;
	}

	void CollectPlacementSafetyBodies(
		TArray<const FBodyInstance*>& OutIncomingBodies,
		TArray<const FBodyInstance*>& OutWorldReplacementBodies,
		TArray<const UPrimitiveComponent*>& OutIgnoredWorldComponents) const
	{
		for (const FPreparedPhotoChange& Change : Changes)
		{
			if (Change.NewActor)
			{
				if (Change.Replacement)
					OutIncomingBodies.Add(&Change.Replacement->GetBodyInstance());
				continue;
			}
			if (Change.Portal)
			{
				if (const UStaticMeshComponent* Source = Change.Portal->GetPhotoCutSource())
					OutIgnoredWorldComponents.Add(Source);
				if (Change.Replacement)
					OutWorldReplacementBodies.Add(&Change.Replacement->GetBodyInstance());
				continue;
			}
			if (Change.Target)
			{
				if (const UStaticMeshComponent* Source = Change.Target->GetMesh())
					OutIgnoredWorldComponents.Add(Source);
				if (Change.Replacement)
					OutWorldReplacementBodies.Add(&Change.Replacement->GetBodyInstance());
			}
		}
	}

	bool Apply(UWorld& World, TArray<TWeakObjectPtr<UPhotoCuttableComponent>>& CutTargets,
		TArray<TWeakObjectPtr<AActor>>& Spawned, TArray<TWeakObjectPtr<APortalActor>>& CutPortals,
		FSlicingEventRecord* StatsEvent = nullptr)
	{
		if (!Stage(StatsEvent))
			return false;
		for (FPreparedPhotoChange& Change : Changes)
		{
			if (!Change.Replacement)
				continue;
			const uint64 RegStart = FPlatformTime::GetCycles64();
			FBodyInstance& Body = Change.Replacement->GetBodyInstance();
			const bool bAdded = !Body.IsValidBodyInstance() || Body.AddToScene();
			const double RegMs = FPlatformTime::ToMilliseconds64(FPlatformTime::GetCycles64() - RegStart);
			if (StatsEvent)
			{
				if (Change.StatTargetIndex >= 0 && Change.StatTargetIndex < StatsEvent->Targets.Num())
					StatsEvent->Targets[Change.StatTargetIndex].PhysicsCookRegMs += RegMs;
				else if (Change.NewActor)
					StatsEvent->SpawnedPhysicsCookRegMs += RegMs;
			}
			if (!bAdded)
			{
				const FString Asset = Change.Portal ? Change.Portal->GetName()
					: (Change.Target ? Change.Target->GetAssetLabel() : FString("PhotoPiece"));
				return SetFailure(Asset, "Failed to register physics body in scene");
			}
		}

		for (FPreparedPhotoChange& Change : Changes)
		{
			if (Change.Portal)
			{
				Change.Portal->CommitPhotoCut(Change.Replacement, std::move(Change.Mesh), Change.PortalWindowCut);
				Change.Replacement = nullptr;
				CutPortals.Add(Change.Portal);
				continue;
			}
			if (Change.Replacement)
			{
				Change.Replacement->FrozenPhotoShadowMap = std::move(Change.FrozenShadowMap);
				Change.Replacement->PhotoRenderStyle = Change.PhotoRenderStyle;
			}
			Change.Target->CommitPhotoMesh(Change.Replacement, std::move(Change.Mesh), std::move(Change.Solid),
				!Change.NewActor, Change.bSurfaceCut);
			Change.Replacement = nullptr;
			if (Change.NewActor)
			{
				Spawned.Add(Change.NewActor.get());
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
	bool bStaged = false;
};

// 복제된 기믹이 재질을 바꿔도 촬영 스타일을 계속 사용하도록 설정한다. (픽업 사진의 썸네일 표면은 제외)
void ApplyFilterStyleToActor(AActor& Actor, EMaterialRenderStyle Style)
{
	if (Style == EMaterialRenderStyle::Default)
		return;
	const UStaticMeshComponent* ProtectedPictureMesh = nullptr;
	if (const auto* Pickup = Cast<APhotoPickupActor>(&Actor))
		ProtectedPictureMesh = Pickup->GetPictureMesh();
	for (UActorComponent* Component : Actor.GetComponents())
	{
		if (auto* Mesh = Cast<UStaticMeshComponent>(Component);
			Mesh && !Mesh->IsEditorIcon() && Mesh != ProtectedPictureMesh)
			Mesh->PhotoRenderStyle = Style;
		else if (auto* Particle = Cast<UParticleSystemComponent>(Component))
			Particle->PhotoRenderStyle = Style;
	}
}

FTransform GetComponentWorldTransform(const USceneComponent& Comp)
{
	return FTransform(Comp.GetWorldRotation(), Comp.GetWorldLocation(), Comp.GetWorldScale3D());
}

PhotoPlacementSafety::FPlayerCapsuleParams MakePlayerCapsuleParams(
	const APhotoPuzzleCharacter& Character,
	const FTransform& Anchor)
{
	PhotoPlacementSafety::FPlayerCapsuleParams CapsuleParams;
	if (Character.CapsuleComponent)
	{
		CapsuleParams.Center = Character.CapsuleComponent->GetWorldLocation();
		CapsuleParams.Radius = Character.CapsuleComponent->GetScaledCapsuleRadius();
		CapsuleParams.HalfHeight = Character.CapsuleComponent->GetScaledCapsuleHalfHeight();
	}
	CapsuleParams.IgnoreActor = &Character;
	CapsuleParams.PreferredHorizontalForward = Anchor.GetForward();
	return CapsuleParams;
}

int32 AddCapturedActorSafetyCollider(
	PhotoPlacementSafety::FStagedPlacementColliders& Colliders,
	FPhysScene& PhysScene,
	const FPhotoCapturedActor& Cap,
	const FTransform& WorldPose)
{
	if (Cap.CollisionProfile == FName("NoCollision"))
		return INDEX_NONE;
	if (Cap.Kind == ECapturedActorKind::StaticMesh)
	{
		if (UStaticMesh* Mesh = UAssetManager::GetAssetByPath<UStaticMesh>(Cap.MeshPath))
		{
			UBodySetup* PrimarySetup = Cap.bUseTriangleMeshCollision
				? Mesh->GetTriangleMeshBodySetup()
				: Mesh->GetBodySetup();
			return Colliders.AddMeshCollider(
				PhysScene, WorldPose, PrimarySetup, Cap.CollisionProfile, nullptr, Mesh->GetBodySetup());
		}
		return INDEX_NONE;
	}
	if (Cap.Kind == ECapturedActorKind::PowerPad)
		return Colliders.AddBoxCollider(PhysScene, WorldPose, APhotoPowerPad::GetCollisionHalfExtent(), FName("BlockAll"));
	if (Cap.Kind == ECapturedActorKind::TV)
		return Colliders.AddBoxCollider(PhysScene, WorldPose, APhotoTVActor::GetCollisionHalfExtent(), FName("BlockAll"));
	return INDEX_NONE;
}
AActor* SpawnCapturedActorFromPhoto(UWorld& World, const FPhotoCapturedActor& Cap, const FTransform& Anchor,
	const TSharedPtr<const FPreCapturedPhoto>& ContainingPhoto, const FFrustumPlanes* ClipVolume = nullptr,
	bool* OutClippedEmpty = nullptr)
{
	if (OutClippedEmpty)
		*OutClippedEmpty = false;
	const FTransform WorldPose = PlaceBox(Cap.ActorInPhoto, Anchor);
	if (Cap.Kind == ECapturedActorKind::StaticMesh)
	{
		UStaticMesh* Mesh = UAssetManager::GetAssetByPath<UStaticMesh>(Cap.MeshPath);
		if (!Mesh)
			return nullptr;
		auto* NewActor = World.SpawnActor<AStaticMeshActor>();
		if (!NewActor)
			return nullptr;
		NewActor->bPhotoCaptureTarget = Cap.bPhotoCaptureTarget;
		if (UStaticMeshComponent* Comp = NewActor->GetStaticMeshComponent())
		{
			Comp->SetMobility(EComponentMobility::Static);
			Comp->SetWorldLocationAndRotation(WorldPose.Location, WorldPose.Rotation.ToFRotator(), false);
			Comp->SetRelativeScale3D(WorldPose.Scale);
			Comp->SetStaticMesh(Mesh);
			Comp->SetCollisionProfileName(Cap.CollisionProfile);
			Comp->SetUseTriangleMeshCollision(Cap.bUseTriangleMeshCollision);
			for (int32 Slot = 0; Slot < Cap.Materials.Num(); ++Slot)
				if (Cap.Materials[Slot])
					Comp->SetMaterial(Slot, Cap.Materials[Slot]);
			if (auto* Cuttable = Cast<UPhotoCuttableComponent>(
				NewActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, true)))
			{
				Cuttable->SetTargetMeshComponent(Comp);
				Cuttable->bCanBeCut = true;
				Cuttable->bCanBeCaptured = false;
				Cuttable->CutMode = EPhotoCutMode::SurfaceOnly;

				if (ClipVolume)
				{
					const FMatrix CompWorldMatrix = Comp->GetWorldMatrix();
					const FBox WorldBox = Comp->CalcLocalBounds().GetWorldAABB(CompWorldMatrix);
					uint32 FrustumMask = FrustumAllPlanesMask;
					const EFrustumTest Test = ClassifyBoxInFrustum(WorldBox, *ClipVolume, FrustumMask);
					if (Test == EFrustumTest::Outside)
					{
						if (OutClippedEmpty)
							*OutClippedEmpty = true;
						World.DestroyActor(NewActor);
						return nullptr;
					}
					if (Test == EFrustumTest::Intersect)
					{
						const FFrustumPlanes LocalVolume = PhotoAsset::ToLocalVolume(*ClipVolume, CompWorldMatrix);
						FStaticMeshData ClippedData;
						const EMeshClipResult ClipStatus = ClipMeshSurfaceToVolume(
							Mesh->GetMeshData(), LocalVolume.Planes, CaptureClipTolerance, ClippedData);
						if (ClipStatus == EMeshClipResult::Empty)
						{
							if (OutClippedEmpty)
								*OutClippedEmpty = true;
							World.DestroyActor(NewActor);
							return nullptr;
						}
						if (ClipStatus == EMeshClipResult::Captured)
						{
							TArray<UMaterial*> Materials;
							const int32 SlotCount = Comp->GetNumMaterials();
							Materials.Reserve(SlotCount);
							for (int32 Slot = 0; Slot < SlotCount; ++Slot)
								Materials.Add(Comp->GetMaterial(Slot));

							if (TUniquePtr<UStaticMesh> ClippedMesh = PhotoCuttable::CreatePhotoMesh(
								NewActor, std::move(ClippedData), Materials, INDEX_NONE))
							{
								if (UStaticMeshComponent* Staged = Cuttable->StagePhotoMesh(*ClippedMesh, Comp->GetTransform()))
								{
									Cuttable->CommitPhotoMesh(Staged, std::move(ClippedMesh), nullptr, false, true);
									if (!Staged->IsRegistered())
										Staged->RegisterComponent();
								}
							}
						}
					}
				}
			}
		}
		return NewActor;
	}
	if (Cap.Kind == ECapturedActorKind::Battery)
	{
		auto* NewBat = World.SpawnActor<APhotoPuzzleBattery>(NAME_None, &WorldPose);
		if (NewBat)
		{
			NewBat->bPhotoCaptureTarget = Cap.bPhotoCaptureTarget;
			if (Cap.bGrayscaleBattery)
				NewBat->SetGrayscale();
		}
		return NewBat;
	}
	if (Cap.Kind == ECapturedActorKind::PhotoPickup)
	{
		if (Cap.bRepeatContainingPhoto && !ContainingPhoto)
			return nullptr;
		auto* Pickup = World.SpawnActor<APhotoPickupActor>(NAME_None, &WorldPose);
		if (Pickup)
		{
			Pickup->PhotoTitle = Cap.PickupPhotoTitle;
			Pickup->bPhotoCaptureTarget = Cap.bPhotoCaptureTarget;
			if (Cap.bRepeatContainingPhoto)
				Pickup->SetPreCapturedPhoto(ContainingPhoto);
			else if (Cap.PickupPhotoAssetPath.empty())
				Pickup->SetPreCapturedPhoto(Cap.PickupPhoto);
			else
				Pickup->SetPhotoAssetPath(Cap.PickupPhotoAssetPath);
		}
		return Pickup;
	}
	if (Cap.Kind == ECapturedActorKind::PowerPad)
	{
		auto Deferred = World.CreateDeferredActor(APhotoPowerPad::StaticClass(), NAME_None, &WorldPose);
		auto* NewPad = Cast<APhotoPowerPad>(Deferred.get());
		if (!NewPad)
			return nullptr;
		NewPad->PoweredTargetNames = Cap.PoweredTargetNames;
		NewPad->RequiredBatteryCount = Cap.RequiredBatteryCount;
		NewPad->DetectionRadius = Cap.BatteryDetectionRadius;
		NewPad->DetectionHeight = Cap.BatteryDetectionHeight;
		NewPad->bPhotoCaptureTarget = Cap.bPhotoCaptureTarget;
		World.FinishSpawningActor(std::move(Deferred));
		return NewPad;
	}
	if (Cap.Kind == ECapturedActorKind::TV)
	{
		auto Deferred = World.CreateDeferredActor(APhotoTVActor::StaticClass(), NAME_None, &WorldPose);
		auto* NewTV = Cast<APhotoTVActor>(Deferred.get());
		if (!NewTV)
			return nullptr;
		NewTV->bUseModernTV = Cap.bUseModernTV;
		NewTV->bRequiresPower = Cap.bRequiresPower;
		NewTV->bPhotoCaptureTarget = Cap.bPhotoCaptureTarget;
		World.FinishSpawningActor(std::move(Deferred));
		return NewTV;
	}
	if (Cap.Kind == ECapturedActorKind::Portal)
	{
		auto* NewPortal = World.SpawnActor<APortalActor>(NAME_None, &WorldPose);
		if (NewPortal)
		{
			NewPortal->DestinationCameraName = Cap.DestinationCameraName;
			NewPortal->NextMapPath = Cap.NextMapPath;
			NewPortal->bRequiresPower = Cap.bRequiresPower;
			NewPortal->RequiredPowerSources = Cap.RequiredPowerSources;
			NewPortal->bGrayscaleFrame = Cap.bGrayscaleFrame;
			NewPortal->bShowLockScreen = Cap.bShowLockScreen;
			NewPortal->bPhotoCaptureTarget = Cap.bPhotoCaptureTarget;
			NewPortal->ApplyFrameStyle();
		}
		return NewPortal;
	}
	return nullptr;
}

bool RenderVerificationScreenshot(UWorld& World, const FVector& Loc, const FRotator& Rot, float FOV,
	const std::filesystem::path& OutPng)
{
	if (!GEngine)
		return false;
	FRenderer* Renderer = GEngine->GetEngineLoop().GetRenderer();
	if (!Renderer)
		return false;

	constexpr uint32 RenderW = 1280;
	constexpr uint32 RenderH = 720;
	constexpr float Aspect = static_cast<float>(RenderW) / static_cast<float>(RenderH);
	World.GetScene().UpdateAllTransforms();

	FMinimalViewInfo POV;
	POV.Location = Loc;
	POV.Rotation = Rot;
	POV.FOV = std::clamp(FOV, 20.0f, 120.0f);
	POV.AspectRatio = Aspect;
	POV.NearClip = 10.0f;
	POV.FarClip = 100000.0f;
	POV.bIsOrthogonal = false;

	FSceneView SceneView;
	SceneView.ViewIndex = 0;
	SceneView.bGameView = true;
	SceneView.ViewRect = FRect{0.0f, 0.0f, static_cast<float>(RenderW), static_cast<float>(RenderH)};
	SceneView.ViewLocation = POV.Location;
	SceneView.ViewRotation = POV.Rotation;
	SceneView.ViewForward = POV.Rotation.Quaternion().GetForwardVector();
	SceneView.ViewMatrix = POV.CalculateViewMatrix();
	SceneView.ProjectionMatrix = POV.CalculateProjectionMatrix();
	SceneView.ViewProjectionMatrix = SceneView.ViewMatrix * SceneView.ProjectionMatrix;
	SceneView.FieldOfView = POV.FOV;
	SceneView.AspectRatio = Aspect;
	SceneView.NearClip = POV.NearClip;
	SceneView.FarClip = POV.FarClip;
	SceneView.bIsPerspective = true;
	SceneView.Frustum = ExtractFrustumPlanes(SceneView.ViewProjectionMatrix);
	SceneView.FrustumCorners = GenerateFrustumCorners(SceneView.ViewProjectionMatrix.Inverse());

	FSceneRenderOptions Options{};
	if (FWorldContext* Context = GEngine->GetWorldContextFromWorld(&World); Context && Context->GameViewport)
		Options = Context->GameViewport->EngineShowFlags;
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
	if (!TempTargets.Resize(RenderW, RenderH))
		return false;
	FSceneRenderer SceneRenderer(&World, SceneView, TempRenderData);
	SceneRenderer.InitViews(Renderer, Options);
	if (!SceneRenderer.Render(Renderer, TempTargets, Options))
		return false;
	return FPhotoCapture::SaveTextureToPNG(TempTargets.GetFrontSceneColor(), OutPng);
}

struct FNonDestructivePlatformExtractionResult
{
	bool bSucceeded = true;
	FString Status;
	FString FailedAsset;
	FString FailureReason;
};

FNonDestructivePlatformExtractionResult ExtractCapturedCuttablePiecesInVolume(
	UWorld& World,
	const FFrustumPlanes& Volume,
	const FTransform& Anchor,
	const FMatrix& WorldToAnchor,
	EMaterialRenderStyle FilterStyle,
	TArray<FPhotoPuzzlePiece>& OutPieces,
	TArray<TWeakObjectPtr<AActor>>& OutForegroundActors,
	TArray<TWeakObjectPtr<AActor>>* OutBlockedActors = nullptr,
	TArray<FSlicingTargetRecord>* OutStatTargets = nullptr)
{
	OutPieces.Reset();
	OutForegroundActors.Reset();
	if (OutBlockedActors)
		OutBlockedActors->Reset();

	for (ULevel* Level : World.GetLevels())
	{
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || World.IsPendingDestroy(Actor))
				continue;

			// 촬영 면역 오브젝트가 촬영 볼륨 안에 있으면 셔터 완료 시 보호막 이펙트를 재생한다 (배경판 제외)
			if (!PhotoProtection::CanCapture(Actor) && !Cast<APhotoPuzzleBackdrop>(Actor))
			{
				if (OutBlockedActors && PhotoCaptureCameraMath::VolumeMayIntersectActorMeshes(Volume, *Actor, true))
					OutBlockedActors->Add(Actor);
				continue;
			}

			// 순간이동기(APortalActor)는 촬영 시 자르거나 복제하지 않고 무시한다 (사진 배치 시에만 절삭)
			const UPhotoCuttableComponent* Cuttable = PhotoCuttable::Find(Actor);
			if (!Cuttable || !Cuttable->CanBeCapturedAsPiece() || Cuttable->IsCompletelyRemoved())
				continue;

			const UStaticMeshComponent* Mesh = Cuttable->GetMesh();
			UStaticMesh* Source = Mesh ? Mesh->GetStaticMesh() : nullptr;
			if (!Source || !Mesh->IsShown(true))
				continue;

			const FMatrix MeshToWorld = Mesh->GetWorldMatrix();
			const float Determinant = MeshToWorld.Determinant();
			if (Determinant == 0.0f || !std::isfinite(Determinant))
				continue;
			uint32 PlaneMask = FrustumAllPlanesMask;
			const FBox LocalBounds = Mesh->CalcLocalBounds();
			if (ClassifyBoxInFrustum(LocalBounds.GetWorldAABB(MeshToWorld), Volume, PlaneMask) ==
				EFrustumTest::Outside)
				continue;

			if (Cuttable->HasDebugPhotoCut())
			{
				if (Cuttable->IntersectsPhotoVolume(Volume))
				{
					return {false, "이미 절삭된 대상은 촬영할 수 없습니다.", Cuttable->GetAssetLabel(),
						"Target already has debug photo cut"};
				}
				continue;
			}

			EMeshSubtractResult InitStatus = EMeshSubtractResult::UnsupportedMesh;
			FString InitReason;
			ESlicingTargetMode TargetMode = ESlicingTargetMode::InitialCacheReuse;
			double DecomposeMs = 0.0;
			const FMeshCutSolid* CurrentSolid = ResolveCurrentCutSolid(*Source, Cuttable->GetPhotoCutSolid(),
				&InitStatus, &InitReason, &TargetMode, &DecomposeMs);
			if (!CurrentSolid)
				return {false, "촬영할 수 없는 형상이 있습니다.", Cuttable->GetAssetLabel(), InitReason};

			PhotoCaptureCameraMath::FPhotoCaptureCandidate Candidate;
			Candidate.SourceMesh = &Source->GetMeshData();
			Candidate.ExistingSolid = CurrentSolid;
			Candidate.LocalBounds = LocalBounds;
			Candidate.MeshToWorld = MeshToWorld;
			Candidate.BoxToWorld = GetComponentWorldTransform(*Mesh);
			Candidate.MeshInBox = FTransform::Identity;
			Candidate.BoxExtent = (LocalBounds.Max.X >= LocalBounds.Min.X &&
				LocalBounds.Max.Y >= LocalBounds.Min.Y &&
				LocalBounds.Max.Z >= LocalBounds.Min.Z)
				? (LocalBounds.Max - LocalBounds.Min) * 0.5f
				: FVector(50.0f, 50.0f, 50.0f);
			Candidate.Mobility = Mesh->GetMobility();
			const FBodyInstance& Body = Mesh->GetBodyInstance();
			Candidate.Body = &Body;
			Candidate.bBodyValid = Body.IsValidBodyInstance();
			Candidate.bSimulatePhysics = Body.GetBodyType() == EPhysicsBodyType::Simulated;
			const EMaterialRenderStyle PieceStyle = FilterStyle == EMaterialRenderStyle::Default ? Mesh->PhotoRenderStyle : FilterStyle;
			for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
				Candidate.Materials.Add(PhotoCaptureShared::ApplyFilterStyleToMaterial(Mesh->GetMaterial(Slot), PieceStyle));
			Candidate.bPhotoCaptureTarget = Cuttable->bCanBeCaptured;
			Candidate.bEnforceCaptureTargetFlag = false;
			Candidate.bCanCapture = true;
			Candidate.bShownInGame = true;
			Candidate.bHasDebugCut = false;

			FPhotoPuzzlePiece Piece;
			FString ExtractError;
			PhotoCaptureCameraMath::FPhotoExtractMetrics ExtractMetrics;
			const auto Status = PhotoCaptureCameraMath::ExtractPieceNonDestructive(
				Candidate, Anchor, WorldToAnchor, Volume, Piece, &ExtractError, &ExtractMetrics);
			if (Status == PhotoCaptureCameraMath::EPhotoExtractStatus::Outside ||
				Status == PhotoCaptureCameraMath::EPhotoExtractStatus::Excluded)
				continue;
			if (Status != PhotoCaptureCameraMath::EPhotoExtractStatus::Extracted)
			{
				return {false, "촬영할 수 없는 형상이 있습니다.", Cuttable->GetAssetLabel(),
					ExtractError.empty() ? FString("Unsupported mesh geometry") : ExtractError};
			}

			if (OutStatTargets)
			{
				FSlicingTargetRecord& StatTarget = OutStatTargets->Emplace_GetRef();
				StatTarget.TargetName = Cuttable->GetAssetLabel();
				StatTarget.Mode = TargetMode;
				StatTarget.InputTriangles = Source->GetMeshData().Indices.Num() / 3;
				StatTarget.CellsBefore = ExtractMetrics.CellsBefore;
				StatTarget.CellsAfter = 0;
				StatTarget.IntersectionCells = ExtractMetrics.IntersectionCells;
				StatTarget.DecomposeMs = DecomposeMs;
				StatTarget.CellCutMs = ExtractMetrics.CellCutMs;
				StatTarget.BoundaryBuildMs = ExtractMetrics.BoundaryBuildMs;
			}

			OutPieces.Add(std::move(Piece));
			OutForegroundActors.Add(Actor);
		}
	}

	return {true};
}

bool CaptureOffscreenPhotoSlot(UWorld& World, const FVector& CamLoc, const FRotator& CamRot,
	float FOV, float MaxDepth, EMaterialRenderStyle FilterStyle, const FString& Title, FHeldPhotoSlot& OutSlot,
	TArray<TWeakObjectPtr<AActor>>* OutBlockedActors = nullptr,
	FString* OutFailureStatus = nullptr)
{
	if (!GEngine)
		return false;
	FRenderer* Renderer = GEngine->GetEngineLoop().GetRenderer();
	if (!Renderer)
		return false;

	constexpr uint32 RenderW = 1280;
	constexpr uint32 RenderH = 720;
	constexpr float ScreenAspect = static_cast<float>(RenderW) / static_cast<float>(RenderH);
	World.GetScene().UpdateAllTransforms();

	FMinimalViewInfo POV;
	POV.Location = CamLoc;
	POV.Rotation = CamRot;
	POV.FOV = std::clamp(FOV, 20.0f, 120.0f);
	POV.AspectRatio = ScreenAspect;
	POV.NearClip = 10.0f;
	POV.FarClip = 100000.0f;
	POV.bIsOrthogonal = false;

	FSceneView SceneView;
	SceneView.ViewIndex = 0;
	SceneView.bGameView = true;
	SceneView.ViewRect = FRect{0.0f, 0.0f, static_cast<float>(RenderW), static_cast<float>(RenderH)};
	SceneView.ViewLocation = POV.Location;
	SceneView.ViewRotation = POV.Rotation;
	SceneView.ViewForward = POV.Rotation.Quaternion().GetForwardVector().GetSafeNormal();
	SceneView.ViewMatrix = POV.CalculateViewMatrix();
	SceneView.ProjectionMatrix = POV.CalculateProjectionMatrix();
	SceneView.ViewProjectionMatrix = SceneView.ViewMatrix * SceneView.ProjectionMatrix;
	SceneView.FieldOfView = POV.FOV;
	SceneView.AspectRatio = ScreenAspect;
	SceneView.NearClip = POV.NearClip;
	SceneView.FarClip = POV.FarClip;
	SceneView.bIsPerspective = true;
	SceneView.Frustum = ExtractFrustumPlanes(SceneView.ViewProjectionMatrix);
	SceneView.FrustumCorners = GenerateFrustumCorners(SceneView.ViewProjectionMatrix.Inverse());

	const FPhotoFrame CaptureFrame = FPhotoFrame::Centered(RenderW, RenderH,
		FPhotoCameraState::FrameHeightOnScreen, FPhotoCameraState::FilmAspect);
	const float FarDepth = std::min(MaxDepth, SceneView.FarClip);
	const FTransform Anchor = GetPhotoAnchor(SceneView.ViewLocation, SceneView.ViewRotation, 0.0f);
	const FMatrix AnchorMatrix = Anchor.GetLocalMatrix();
	const FMatrix WorldToAnchor = AnchorMatrix.Inverse();
	const FMatrix CroppedViewProjection = GetCroppedViewProjection(SceneView, CaptureFrame);
	FFrustumPlanes Volume = ExtractFrustumPlanes(CroppedViewProjection);
	const float EyeDepth = FVector::Dot(SceneView.ViewForward, SceneView.ViewLocation);
	Volume.Planes[4] = {SceneView.ViewForward, -EyeDepth - SceneView.NearClip};
	Volume.Planes[5] = {-SceneView.ViewForward, EyeDepth + FarDepth};

	FHeldPhotoSlot StagedSlot;
	StagedSlot.Title = Title;
	TArray<TWeakObjectPtr<AActor>> ForegroundActors;
	const FNonDestructivePlatformExtractionResult ExtractResult = ExtractCapturedCuttablePiecesInVolume(
		World, Volume, Anchor, WorldToAnchor, FilterStyle,
		StagedSlot.Pieces, ForegroundActors, OutBlockedActors);
	if (!ExtractResult.bSucceeded)
	{
		if (OutFailureStatus)
			*OutFailureStatus = ExtractResult.Status;
		KRS_LOG(Warning, "[PhotoPuzzle] Offscreen capture aborted - asset '{}' failed: {}",
			ExtractResult.FailedAsset, ExtractResult.FailureReason);
		return false;
	}

	// Prepare nested pickup images before rendering the photograph that contains them.
	PhotoCaptureShared::CollectCapturedActorsInVolume(World, Volume, Anchor, FilterStyle, StagedSlot.CapturedActors, &ForegroundActors);
	World.GetScene().UpdateAllTransforms();

	FSceneRenderOptions Options{};
	if (FWorldContext* Context = GEngine->GetWorldContextFromWorld(&World); Context && Context->GameViewport)
		Options = Context->GameViewport->EngineShowFlags;
	Options.ExposureCompensation = 0.0f;
	Options.bGammaCorrection = true;
	Options.DisplayGamma = 2.2f;
	Options.bCacheShadows = false;
	Options.ShowFlags.EyeAdaptation = false;
	Options.ShowFlags.Vignette = false;
	Options.ShowFlags.CameraOverlay = false;
	Options.ShowFlags.DepthOfField = false;
	Options.ShowFlags.LensFlares = false;
	Options.ShowFlags.Grid = false;
	Options.ShowFlags.Bounds = false;
	Options.ShowFlags.PhysicsBodies = false;

	SceneView.PhotoFilterStyle = FilterStyle;
	SceneView.PhotoFilterRect = CaptureFrame.ToRect();
	{
		FSceneViewTargets TempTargets;
		FSceneRenderData TempRenderData;
		if (!TempTargets.Resize(RenderW, RenderH))
			return false;

		FSceneRenderer SceneRenderer(&World, SceneView, TempRenderData);
		SceneRenderer.InitViews(Renderer, Options);
		if (!SceneRenderer.Render(Renderer, TempTargets, Options))
			return false;
		UTexture2D* Texture = FPhotoCapture::CreateCroppedTexture(TempTargets.GetFrontSceneColor(), CaptureFrame);
		if (!Texture)
			return false;
		StagedSlot.Texture.reset(Texture);
	}

	StagedSlot.BackdropTexture = PhotoBackdropCapture::CaptureOffscreenBackdrop(
		World, SceneView, CaptureFrame, ForegroundActors, StagedSlot.Texture, &Options);
	StagedSlot.Volume = PhotoAsset::ToLocalVolume(Volume, AnchorMatrix);
	StagedSlot.PhotoToClip = AnchorMatrix * CroppedViewProjection;
	const FVector LocalForward = WorldToAnchor.TransformVector(SceneView.ViewForward).GetSafeNormal();
	const float BackdropDepth = std::min(std::max(FarDepth * 4.5f, 8000.0f), SceneView.FarClip * 0.5f);
	StagedSlot.BackdropMesh = PhotoAsset::BuildBackdropMeshData(StagedSlot.PhotoToClip, LocalForward, BackdropDepth);
	StagedSlot.FrozenLight = PhotoLightingCapture::Capture(World, AnchorMatrix, Volume);
	StagedSlot.Aspect = static_cast<float>(CaptureFrame.Width) / static_cast<float>(CaptureFrame.Height);
	const float ThumbW = 300.0f * std::min(1.0f, StagedSlot.Aspect);
	StagedSlot.ThumbnailSize = FVector2(ThumbW, ThumbW / StagedSlot.Aspect);
	OutSlot = std::move(StagedSlot);
	return true;
}
}

namespace PhotoCaptureShared
{
UMaterial* ApplyFilterStyleToMaterial(UMaterial* Src, EMaterialRenderStyle FilterStyle)
{
	if (!Src || Src->bInverseToneMap || FilterStyle == EMaterialRenderStyle::Default)
		return Src;
	UMaterial* Clone = UMaterial::CreateInstance(Src);
	Clone->RenderStyle = FilterStyle;
	Clone->bDrawOutline = (FilterStyle == EMaterialRenderStyle::Sketch ||
		FilterStyle == EMaterialRenderStyle::Painterly);
	Clone->SyncLegacyStates();
	return Clone;
}

void CollectCapturedActorsInVolume(UWorld& World, const FFrustumPlanes& Volume, const FTransform& Anchor,
	EMaterialRenderStyle FilterStyle, TArray<FPhotoCapturedActor>& OutActors,
	TArray<TWeakObjectPtr<AActor>>* OutSourceActors, bool bBakingAsset)
{
	OutActors.Reset();
	for (ULevel* Level : World.GetLevels())
	{
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || World.IsPendingDestroy(Actor) || !PhotoProtection::CanCapture(Actor))
				continue;
			if (bBakingAsset && OutSourceActors && OutSourceActors->Contains(TWeakObjectPtr<AActor>(Actor)))
				continue;

			// 촬영 필터와 배경판에서 숨길 원본 액터를 함께 기록한다.
			auto AddCapturedActor = [&](FPhotoCapturedActor&& Cap)
			{
				Cap.RenderStyle = FilterStyle;
				if (FilterStyle == EMaterialRenderStyle::Default)
				{
					for (UActorComponent* Component : Actor->GetComponents())
						if (const auto* Mesh = Cast<UStaticMeshComponent>(Component); Mesh && Mesh->PhotoRenderStyle != EMaterialRenderStyle::Default)
						{
							Cap.RenderStyle = Mesh->PhotoRenderStyle;
							break;
						}
				}
				OutActors.Add(std::move(Cap));
				if (OutSourceActors)
					OutSourceActors->Add(Actor);
			};

			if (auto* StaticActor = Cast<AStaticMeshActor>(Actor))
			{
				if (!PhotoCuttable::CanCloneActor(StaticActor))
					continue;
				UStaticMeshComponent* MeshComp = StaticActor->GetStaticMeshComponent();
				if (!MeshComp || !MeshComp->GetStaticMesh() || !MeshComp->IsShown(true))
					continue;
				const FMatrix CompWorldMatrix = MeshComp->GetWorldMatrix();
				const FBox WorldBox = MeshComp->CalcLocalBounds().GetWorldAABB(CompWorldMatrix);
				uint32 Mask = FrustumAllPlanesMask;
				const EFrustumTest FrustumTest = ClassifyBoxInFrustum(WorldBox, Volume, Mask);
				if (FrustumTest == EFrustumTest::Outside)
					continue;
				if (FrustumTest == EFrustumTest::Intersect)
				{
					const FFrustumPlanes LocalVolume = PhotoAsset::ToLocalVolume(Volume, CompWorldMatrix);
					if (!DoesMeshSurfaceIntersectVolume(
						MeshComp->GetStaticMesh()->GetMeshData(), LocalVolume.Planes, CaptureClipTolerance))
						continue;
				}

				FPhotoCapturedActor Cap;
				Cap.Kind = ECapturedActorKind::StaticMesh;
				Cap.ActorInPhoto = GetComponentWorldTransform(*MeshComp).GetRelativeTransform(Anchor);
				Cap.MeshPath = MeshComp->GetStaticMesh()->GetPath();
				if (bBakingAsset && Cap.MeshPath.empty())
					continue;
				Cap.bUseTriangleMeshCollision = MeshComp->UsesTriangleMeshCollision();
				const FName Profile = MeshComp->GetCollisionProfileName();
				if (MeshComp->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
					Cap.CollisionProfile = FName("NoCollision");
				else if (bBakingAsset && !Profile.IsNone() && Profile != FName("Custom"))
					Cap.CollisionProfile = Profile;
				Cap.bPhotoCaptureTarget = true;
				for (int32 Slot = 0; Slot < MeshComp->GetNumMaterials(); ++Slot)
					Cap.Materials.Add(MeshComp->GetMaterial(Slot));
				AddCapturedActor(std::move(Cap));
			}
			else if (auto* Battery = Cast<APhotoPuzzleBattery>(Actor))
			{
				if (!Battery->bPhotoCaptureTarget || !Battery->CanProvidePower())
					continue;
				if (const UInteractableComponent* Inter = Battery->GetInteractable(); Inter && Inter->IsHeld())
					continue;
				if (!PhotoCaptureCameraMath::IsPointInsideVolume(Volume, Battery->GetActorLocation(), 20.0f))
					continue;
				FPhotoCapturedActor Cap;
				Cap.Kind = ECapturedActorKind::Battery;
				Cap.ActorInPhoto = GetComponentWorldTransform(*Battery->GetRootComponent()).GetRelativeTransform(Anchor);
				Cap.bPhotoCaptureTarget = true;
				Cap.bGrayscaleBattery = Battery->IsGrayscale();
				AddCapturedActor(std::move(Cap));
			}
			else if (auto* Pickup = Cast<APhotoPickupActor>(Actor))
			{
				if (!Pickup->bPhotoCaptureTarget || Pickup->IsPickedUp() ||
					!PhotoCaptureCameraMath::IsPointInsideVolume(Volume, Pickup->GetActorLocation(), 20.0f))
					continue;
				if (!Pickup->bRepeatContainingPhoto && Pickup->PhotoAssetPath.empty() &&
					(bBakingAsset || (!Pickup->HasCapturedPhotoData() && !Pickup->CaptureFromWorld())))
					continue;

				FPhotoCapturedActor Cap;
				Cap.Kind = ECapturedActorKind::PhotoPickup;
				Cap.ActorInPhoto = GetComponentWorldTransform(*Pickup->GetRootComponent()).GetRelativeTransform(Anchor);
				Cap.bPhotoCaptureTarget = true;
				Cap.PickupPhotoTitle = Pickup->PhotoTitle;
				Cap.bRepeatContainingPhoto = Pickup->bRepeatContainingPhoto;
				if (!Cap.bRepeatContainingPhoto)
				{
					Cap.PickupPhotoAssetPath = Pickup->PhotoAssetPath;
					if (!bBakingAsset)
						Cap.PickupPhoto = Pickup->GetPreCapturedPhoto();
				}
				AddCapturedActor(std::move(Cap));
			}
			else if (auto* Pad = Cast<APhotoPowerPad>(Actor))
			{
				if (!Pad->bPhotoCaptureTarget)
					continue;
				if (!PhotoCaptureCameraMath::IsPointInsideVolume(Volume, Pad->GetActorLocation(), 30.0f))
					continue;
				FPhotoCapturedActor Cap;
				Cap.Kind = ECapturedActorKind::PowerPad;
				Cap.ActorInPhoto = GetComponentWorldTransform(*Pad->GetRootComponent()).GetRelativeTransform(Anchor);
				Cap.PoweredTargetNames = Pad->PoweredTargetNames;
				Cap.RequiredBatteryCount = Pad->RequiredBatteryCount;
				Cap.BatteryDetectionRadius = Pad->DetectionRadius;
				Cap.BatteryDetectionHeight = Pad->DetectionHeight;
				Cap.bPhotoCaptureTarget = true;
				AddCapturedActor(std::move(Cap));
			}
			else if (auto* TV = Cast<APhotoTVActor>(Actor))
			{
				if (!TV->bPhotoCaptureTarget)
					continue;
				if (!PhotoCaptureCameraMath::IsPointInsideVolume(Volume, TV->GetActorLocation(), 30.0f))
					continue;
				FPhotoCapturedActor Cap;
				Cap.Kind = ECapturedActorKind::TV;
				Cap.ActorInPhoto = GetComponentWorldTransform(*TV->GetRootComponent()).GetRelativeTransform(Anchor);
				Cap.bUseModernTV = TV->bUseModernTV;
				Cap.bRequiresPower = TV->bRequiresPower;
				Cap.SourcePowerTargetName = TV->GetName();
				Cap.bPhotoCaptureTarget = true;
				AddCapturedActor(std::move(Cap));
			}
			else if (auto* Portal = Cast<APortalActor>(Actor))
			{
				const bool bShouldHide = OutSourceActors && PhotoBackdropCapture::ShouldHidePortalInBackdrop(*Portal, Volume);
				if (!Portal->bPhotoCaptureTarget || !Portal->GetRootComponent() ||
					!PhotoCaptureCameraMath::IsPointInsideVolume(Volume, Portal->GetActorLocation(), 40.0f))
				{
					if (bShouldHide)
						OutSourceActors->Add(Actor);
					continue;
				}
				FPhotoCapturedActor Cap;
				Cap.Kind = ECapturedActorKind::Portal;
				Cap.ActorInPhoto = GetComponentWorldTransform(*Portal->GetRootComponent()).GetRelativeTransform(Anchor);
				Cap.DestinationCameraName = Portal->DestinationCameraName;
				Cap.NextMapPath = Portal->NextMapPath;
				Cap.bRequiresPower = Portal->bRequiresPower;
				Cap.RequiredPowerSources = Portal->RequiredPowerSources;
				Cap.SourcePowerTargetName = Portal->GetName();
				Cap.bGrayscaleFrame = Portal->bGrayscaleFrame || (FilterStyle == EMaterialRenderStyle::Grayscale);
				Cap.bShowLockScreen = Portal->bShowLockScreen;
				Cap.bPhotoCaptureTarget = true;
				AddCapturedActor(std::move(Cap));
			}
		}
	}
}
}

struct FPreCapturedPhoto
{
	FHeldPhotoSlot Slot;
};

// 격리된 베이크 프리뷰에 복제 액터 외형을 사진 로컬 좌표로 생성한다.
bool PhotoCaptureShared::SpawnBakedActorsForPreview(UWorld& World, const FPhotoAssetData& Asset, const FString& AssetPath,
	TArray<AActor*>& OutActors)
{
	for (const FPhotoCapturedActor& Source : Asset.CapturedActors)
	{
		FPhotoCapturedActor ActorData = Source;
		if (ActorData.Kind == ECapturedActorKind::PhotoPickup && ActorData.bRepeatContainingPhoto)
		{
			ActorData.bRepeatContainingPhoto = false;
			ActorData.PickupPhotoAssetPath = AssetPath;
		}
		bool bClippedEmpty = false;
		AActor* Actor = SpawnCapturedActorFromPhoto(
			World, ActorData, FTransform::Identity, nullptr, &Asset.VolumeInPhoto, &bClippedEmpty);
		if (!Actor)
		{
			if (bClippedEmpty)
				continue;
			return false;
		}
		Actor->SetActorEnableCollision(false);
		if (ActorData.Kind == ECapturedActorKind::PowerPad || ActorData.Kind == ECapturedActorKind::TV)
			Actor->BeginPlay(); // 프리뷰 월드는 게임 틱을 돌리지 않으므로 표시 메시를 여기서 준비한다.
		ApplyFilterStyleToActor(*Actor, ActorData.RenderStyle);
		OutActors.Add(Actor);
	}
	return true;
}

APhotoPickupActor::~APhotoPickupActor() = default;

void APhotoPickupActor::ResetPreCapturedPhoto()
{
	PreCaptured.reset();
	CapturedSceneTexture.reset();
}

void APhotoPickupActor::SetPreCapturedPhoto(TSharedPtr<const FPreCapturedPhoto> Data)
{
	PreCaptured = std::move(Data);
	CapturedSceneTexture = PreCaptured ? PreCaptured->Slot.Texture : nullptr;
	RefreshPhotoVisual();
}

void APhotoPickupActor::TickPendingCapture()
{
	if (PendingCaptureFrames > 0 && bCaptureFromScene)
	{
		--PendingCaptureFrames;
		if (PendingCaptureFrames == 0)
			CaptureFromWorld();
	}
}

bool APhotoPickupActor::CaptureFromWorld()
{
	if (!bCaptureFromScene || bCapturingFromScene)
		return false;

	UWorld* CurrentWorld = GetWorld();
	if (!CurrentWorld)
		return false;

	auto Data = std::make_shared<FPreCapturedPhoto>();
	const EMaterialRenderStyle Filter = bCaptureGrayscale ? EMaterialRenderStyle::Grayscale : EMaterialRenderStyle::Default;
	bCapturingFromScene = true;
	const bool bCaptured = CaptureOffscreenPhotoSlot(*CurrentWorld, CaptureLocation, CaptureRotation, CaptureFOV,
		CaptureMaxDepth, Filter, PhotoTitle, Data->Slot);
	bCapturingFromScene = false;
	if (!bCaptured)
		return false;

	if (bRequireUprightPlacement)
		Data->Slot.RequiredPlacementRoll = -CaptureRotation.Roll;
	PendingCaptureFrames = 0;
	SetPreCapturedPhoto(std::move(Data));
	KRS_LOG(Info, "[PhotoPuzzle] Studio-captured pickup '{}': {} pieces + {} actors",
		PhotoTitle, PreCaptured->Slot.Pieces.Num(), PreCaptured->Slot.CapturedActors.Num());
	return true;
}

struct APhotoPuzzlePlayerController::FPendingCapture
{
	TSharedPtr<UTexture2D> Texture;
	TArray<FPhotoPuzzlePiece> Pieces;
	TArray<FPhotoCapturedActor> CapturedActors;
	TArray<TWeakObjectPtr<AActor>> ForegroundActors;
	TArray<TWeakObjectPtr<AActor>> BlockedActors;
	FSceneView CaptureView{};
	FPhotoFrame CaptureFrame{};
	FFrustumPlanes PhotoVolume;
	FMatrix PhotoToClip;
	FStaticMeshData BackdropMesh;
	FFrozenPhotoLightData FrozenLight;
	uint32 Width = 0;
	uint32 Height = 0;
};

namespace
{
	constexpr float ShutterCloseDuration = 0.16f;
	constexpr float ShutterHoldDuration = 0.08f;
	constexpr float ShutterOpenDuration = 0.24f;
	constexpr float ShutterTotalDuration = ShutterCloseDuration + ShutterHoldDuration + ShutterOpenDuration;
	constexpr float PlacementSnapDuration = 0.22f;
	constexpr float PhotoAimHandoff = 0.32f;
	constexpr float PhotoAimFadeStart = 0.10f;
}

UPhotoPuzzleFrame::UPhotoPuzzleFrame()
	: FilmAspect(FPhotoCameraState::FilmAspect)
{
	Font = UAssetManager::GetAssetByPath<UFont>("Engine/Fonts/Pretendard.json");
}

void UPhotoPuzzleFrame::TriggerShutter()
{
	ShutterElapsed = 0.0f;
}

void UPhotoPuzzleFrame::UpdateShutter(float DeltaTime)
{
	if (ShutterElapsed < 0.0f)
		return;
	ShutterElapsed += DeltaTime;
	if (ShutterElapsed >= ShutterTotalDuration)
		ShutterElapsed = -1.0f;
}

bool UPhotoPuzzleFrame::IsShutterPlaying() const
{
	return ShutterElapsed >= 0.0f && ShutterElapsed < ShutterTotalDuration;
}

// 성공한 배치의 화면 프레임과 회전으로 스냅 연출을 시작한다.
void UPhotoPuzzleFrame::TriggerPlacementSnap(float Aspect, float RollDegrees, float FrameHeightOnScreen)
{
	PlacementSnapAspect = Aspect;
	PlacementSnapRoll = RollDegrees;
	PlacementSnapFrameHeightOnScreen = std::clamp(FrameHeightOnScreen, 0.1f, 1.0f);
	PlacementSnapRemaining = PlacementSnapDuration;
}

// 배치 스냅의 남은 시간을 줄인다.
void UPhotoPuzzleFrame::UpdatePlacementSnap(float DeltaTime)
{
	PlacementSnapRemaining = std::max(0.0f, PlacementSnapRemaining - DeltaTime);
}

// 일시정지나 리와인드에 들어갈 때 배치 스냅을 지운다.
void UPhotoPuzzleFrame::ClearPlacementSnap()
{
	PlacementSnapRemaining = 0.0f;
}

// 배치된 월드 위에서 사진 테두리가 짧게 퍼지며 사라지도록 그린다.
void UPhotoPuzzleFrame::PaintPlacementSnap(FUIDrawList& DrawList, float ParentOpacity) const
{
	if (PlacementSnapRemaining <= 0.0f)
		return;

	const FPhotoFrame Frame = FPhotoFrame::Centered(static_cast<uint32>(CachedRect.W), static_cast<uint32>(CachedRect.H),
		PlacementSnapFrameHeightOnScreen, PlacementSnapAspect);
	const float Fade = PlacementSnapRemaining / PlacementSnapDuration;
	const float Expansion = 1.0f + (1.0f - Fade * Fade) * 0.055f;
	const FVector2 Center(CachedRect.X + Frame.X + Frame.Width * 0.5f, CachedRect.Y + Frame.Y + Frame.Height * 0.5f);
	const float Radians = PlacementSnapRoll * (3.14159265f / 180.0f);
	const FVector2 Along(std::cos(Radians), std::sin(Radians));
	const FVector2 Down(-Along.Y, Along.X);
	const FVector2 HalfWidth = Along * (Frame.Width * 0.5f * Expansion);
	const FVector2 HalfHeight = Down * (Frame.Height * 0.5f * Expansion);
	const FVector2 Corners[] = {
		Center - HalfWidth - HalfHeight, Center + HalfWidth - HalfHeight,
		Center + HalfWidth + HalfHeight, Center - HalfWidth + HalfHeight
	};
	const float Opacity = Fade * Fade * ParentOpacity * RenderOpacity;
	DrawList.AddLine(Center - HalfWidth, Center + HalfWidth, Frame.Height * Expansion,
		FLinearColor(1.0f, 0.95f, 0.82f, 0.17f * Opacity));
	for (int32 Index = 0; Index < 4; ++Index)
		DrawList.AddLine(Corners[Index], Corners[(Index + 1) % 4], 4.0f * CachedScale,
			FLinearColor(1.0f, 0.95f, 0.82f, Opacity));
}

UPhotoSubtitleBar::UPhotoSubtitleBar()
{
	Visibility = static_cast<int32>(EUIVisibility::Hidden);
	Font = UAssetManager::GetAssetByPath<UFont>("Engine/Fonts/Pretendard.json");
}

void UPhotoSubtitleBar::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	if (!IsVisible() || !Font || Text.empty())
		return;
	const float Opacity = ParentOpacity * RenderOpacity;
	const FUIRect& R = CachedRect;
	const float S = CachedScale;

	const float FontSize = 30.0f * S;
	const float PadX = 30.0f * S;
	const float LineH = 42.0f * S;
	const float BarW = std::min(R.W - 40.0f * S, 1240.0f * S);
	const TArray<FString> Lines = WrapSubtitleText(Text, *Font, FontSize, BarW - PadX * 2.0f);
	const float BarH = LineH * static_cast<float>(Lines.Num()) + 22.0f * S;
	const float BarX = R.X + (R.W - BarW) * 0.5f;
	const float BarY = R.Y + R.H - 78.0f * S - BarH;

	DrawList.AddRect({BarX, BarY, BarW, BarH}, FLinearColor(0.0f, 0.0f, 0.0f, 0.55f * Opacity));
	const FLinearColor TextColor(1.0f, 1.0f, 1.0f, Opacity);
	for (int32 i = 0; i < Lines.Num(); ++i)
		AddBoldText(DrawList, {BarX + PadX, BarY + 11.0f * S + LineH * i, BarW - PadX * 2.0f, LineH},
			Lines[i], *Font, FontSize, TextColor, 0, S);
}

// 조작 도움말의 폰트와 입력 통과 여부를 설정한다.
UPhotoKeyHint::UPhotoKeyHint()
{
	Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	Font = UAssetManager::GetAssetByPath<UFont>("Engine/Fonts/Pretendard.json");
}

// 조작에 해당하는 키와 설명을 화면 왼쪽에 그린다.
void UPhotoKeyHint::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	const float Opacity = ParentOpacity * RenderOpacity * FadeAlpha;
	if (!IsVisible() || !Font || Caps.IsEmpty() || Opacity <= 0.01f)
		return;
	const FUIRect& R = CachedRect;
	const float S = CachedScale;

	const float CapH = 56.0f * S;
	const float Gap = 8.0f * S;
	const float Radius = 10.0f * S;
	const float KeyFont = 26.0f * S;
	const FLinearColor Rim = WithAlpha(FLinearColor(0.42f, 0.42f, 0.45f, 0.95f), Opacity);
	const FLinearColor Face = WithAlpha(FLinearColor(0.10f, 0.10f, 0.12f, 0.95f), Opacity);
	const FLinearColor Ink = WithAlpha(FLinearColor(1.0f, 1.0f, 1.0f, 1.0f), Opacity);
	const FLinearColor Shade = WithAlpha(FLinearColor(0.0f, 0.0f, 0.0f, 0.85f), Opacity);

	// 화면 왼쪽 아래쪽, 자막 띠와 안내 줄보다 위
	float X = R.X + 64.0f * S;
	const float Y = R.Y + R.H * 0.66f - CapH * 0.5f;
	for (const FKeyHintCap& Cap : Caps)
	{
		if (Cap.Icon == EKeyHintIcon::Key)
		{
			const float LabelW = FUIDrawList::MeasureText(Cap.Label, *Font, KeyFont).X;
			const float W = std::max(CapH, LabelW + 30.0f * S);
			AddRoundedRect(DrawList, {X, Y, W, CapH}, Radius, Rim);
			AddRoundedRect(DrawList, {X + 2.0f * S, Y + 2.0f * S, W - 4.0f * S, CapH - 6.0f * S}, Radius - 2.0f * S, Face);
			AddBoldText(DrawList, {X, Y, W, CapH - 4.0f * S}, Cap.Label, *Font, KeyFont, Ink, 1, S);
			X += W + Gap;
			continue;
		}

		// 마우스: 몸통을 키캡처럼 그리고 해당 버튼(또는 휠)만 흰색으로 칠한다
		const float W = 42.0f * S;
		const float MX = X, MY = Y - 4.0f * S, MH = CapH + 8.0f * S;
		const float MouseRadius = 18.0f * S;
		AddRoundedRect(DrawList, {MX, MY, W, MH}, MouseRadius, Rim);
		AddRoundedRect(DrawList, {MX + 2.0f * S, MY + 2.0f * S, W - 4.0f * S, MH - 4.0f * S}, MouseRadius - 2.0f * S, Face);
		const float SplitY = MY + MH * 0.44f;
		const float HalfW = (W - 4.0f * S) * 0.5f;
		if (Cap.Icon == EKeyHintIcon::MouseLeft)
			AddRoundedRect(DrawList, {MX + 4.0f * S, MY + 4.0f * S, HalfW - 3.0f * S, SplitY - MY - 6.0f * S}, 6.0f * S, Ink);
		else if (Cap.Icon == EKeyHintIcon::MouseRight)
			AddRoundedRect(DrawList, {MX + W * 0.5f + 1.0f * S, MY + 4.0f * S, HalfW - 3.0f * S, SplitY - MY - 6.0f * S}, 6.0f * S, Ink);
		DrawList.AddLine(FVector2(MX + 3.0f * S, SplitY), FVector2(MX + W - 3.0f * S, SplitY), 2.0f * S, Rim);
		DrawList.AddLine(FVector2(MX + W * 0.5f, MY + 3.0f * S), FVector2(MX + W * 0.5f, SplitY), 2.0f * S, Rim);
		const float WheelW = 8.0f * S, WheelH = 16.0f * S;
		AddRoundedRect(DrawList, {MX + (W - WheelW) * 0.5f, MY + 9.0f * S, WheelW, WheelH}, 4.0f * S,
			Cap.Icon == EKeyHintIcon::MouseWheel ? Ink : Rim);
		X += W + Gap;
	}

	// 설명: 흰 글씨에 어두운 외곽선
	const float TextFont = 32.0f * S;
	const FUIRect TextRect{X + 12.0f * S, Y, 900.0f * S, CapH};
	const float O = 2.0f * S;
	const float Offs[8][2] = {{-O, 0}, {O, 0}, {0, -O}, {0, O}, {-O, -O}, {O, -O}, {-O, O}, {O, O}};
	for (const auto& Off : Offs)
		AddBoldText(DrawList, {TextRect.X + Off[0], TextRect.Y + Off[1], TextRect.W, TextRect.H}, Text, *Font, TextFont, Shade, 0, S);
	AddBoldText(DrawList, TextRect, Text, *Font, TextFont, Ink, 0, S);
}

UPhotoRewindTimeline::UPhotoRewindTimeline()
{
	Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	Font = UAssetManager::GetAssetByPath<UFont>("Engine/Fonts/Pretendard.json");
}

void UPhotoRewindTimeline::Begin(float InOldestTime, float InStartTime, const TArray<FRewindPhotoEvent>& Events,
	EPhotoRewindMode Mode, float InTargetTime, uint64 InTargetSequence)
{
	OldestTime = InOldestTime;
	StartTime = InStartTime;
	CurrentTime = StartTime;
	TargetTime = InTargetTime;
	TargetSequence = InTargetSequence;
	bHasTarget = Mode == EPhotoRewindMode::Quick || Mode == EPhotoRewindMode::FallRecovery;
	FadeStartedAt = -1.0;
	Markers.Reset();

	for (const FRewindPhotoEvent& Event : Events)
	{
		if (Event.BeforeAction && Event.Action != EPhotoRewindAction::None &&
			Event.Time >= OldestTime && Event.Time <= StartTime)
			Markers.Add({Event.Time, Event.Sequence, Event.Action});
	}
}

void UPhotoRewindTimeline::ClearTarget()
{
	bHasTarget = false;
}

void UPhotoRewindTimeline::Finish()
{
	FadeStartedAt = FPlatformTime::Seconds();
}

void UPhotoRewindTimeline::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	constexpr double FadeSeconds = 0.24;
	const float Fade = FadeStartedAt < 0.0 ? 1.0f
		: static_cast<float>(std::clamp(1.0 - (FPlatformTime::Seconds() - FadeStartedAt) / FadeSeconds, 0.0, 1.0));
	const float Opacity = ParentOpacity * RenderOpacity * Fade;
	if (!IsVisible() || Opacity <= 0.0f || CachedRect.W <= 0.0f || CachedRect.H <= 0.0f)
		return;

	const float Scale = CachedScale;
	const float Width = std::min(CachedRect.W * 0.78f, 620.0f * Scale);
	const float Left = CachedRect.X + (CachedRect.W - Width) * 0.5f;
	const float Y = CachedRect.Y + CachedRect.H - 74.0f * Scale;
	const float Span = StartTime - OldestTime;
	const auto GetX = [&](float Time) {
		const float Fraction = Span > 0.0f ? std::clamp((Time - OldestTime) / Span, 0.0f, 1.0f) : 1.0f;
		return Left + Width * Fraction;
	};

	const float HeadX = GetX(CurrentTime);
	const FLinearColor Shadow(0.02f, 0.03f, 0.04f, 0.78f * Opacity);
	const FLinearColor Track(0.88f, 0.9f, 0.94f, 0.55f * Opacity);
	const FLinearColor Cursor(0.96f, 0.98f, 1.0f, Opacity);
	const FLinearColor Target(1.0f, 0.83f, 0.54f, Opacity);
	DrawList.AddLine(FVector2(Left, Y), FVector2(Left + Width, Y), 5.0f * Scale, Shadow);
	DrawList.AddLine(FVector2(Left, Y), FVector2(Left + Width, Y), 2.0f * Scale, Track);

	const auto DrawMarker = [&](float X, float Size, const FLinearColor& Color) {
		const FVector2 LeftTip(X - Size * Scale, Y - (Size + 5.0f) * Scale);
		const FVector2 Tip(X, Y - 5.0f * Scale);
		const FVector2 RightTip(X + Size * Scale, LeftTip.Y);
		DrawList.AddLine(LeftTip, Tip, 4.0f * Scale, Shadow);
		DrawList.AddLine(Tip, RightTip, 4.0f * Scale, Shadow);
		DrawList.AddLine(LeftTip, Tip, 2.0f * Scale, Color);
		DrawList.AddLine(Tip, RightTip, 2.0f * Scale, Color);
	};

	const FMarker* Goal = nullptr;
	float LastMarkerTime = -1.0f;
	for (const FMarker& Marker : Markers)
	{
		if (bHasTarget && Marker.Sequence == TargetSequence)
			Goal = &Marker;
		if (Marker.Time == LastMarkerTime)
			continue;
		DrawMarker(GetX(Marker.Time), 4.0f, Cursor);
		LastMarkerTime = Marker.Time;
	}

	if (bHasTarget)
	{
		const float GoalX = GetX(TargetTime);
		DrawMarker(GoalX, 6.0f, Target);
		if (Font)
		{
			FString Label = "안전 지점";
			if (Goal)
				Label = Goal->Action == EPhotoRewindAction::Capture ? "촬영 직전" : "배치 직전";
			const float FontSize = 17.0f * Scale;
			const float LabelWidth = std::min(FUIDrawList::MeasureText(Label, *Font, FontSize).X, CachedRect.W);
			const float LabelX = std::clamp(GoalX - LabelWidth * 0.5f, CachedRect.X,
				CachedRect.X + CachedRect.W - LabelWidth);
			const FUIRect LabelRect{LabelX, Y - 36.0f * Scale, LabelWidth, 20.0f * Scale};
			DrawList.AddText({LabelRect.X, LabelRect.Y + Scale, LabelRect.W, LabelRect.H},
				Label, *Font, FontSize, Shadow, 1);
			DrawList.AddText(LabelRect, Label, *Font, FontSize, Target, 1);
		}
	}

	const FVector2 HeadTop(HeadX, Y - 3.0f * Scale);
	const FVector2 HeadBottom(HeadX, Y + 7.0f * Scale);
	DrawList.AddLine(HeadTop, HeadBottom, 5.0f * Scale, Shadow);
	DrawList.AddLine(HeadTop, HeadBottom, 2.0f * Scale, Cursor);
}

// 열린 창의 둥근 모서리를 남기고 주변을 반투명하게 가린다.
static void DrawViewfinderSurround(FUIDrawList& DrawList, const FUIRect& Outer, const FUIRect& Window,
	float Radius, const FLinearColor& Color, float OuterRadius = 0.0f)
{
	const float Right = Window.X + Window.W;
	const float Bottom = Window.Y + Window.H;
	const float OuterRight = Outer.X + Outer.W;
	const float OuterBottom = Outer.Y + Outer.H;
	DrawList.AddRect({Outer.X, Outer.Y + OuterRadius, Outer.W, Window.Y - Outer.Y - OuterRadius}, Color);
	DrawList.AddRect({Outer.X, Bottom, Outer.W, OuterBottom - Bottom - OuterRadius}, Color);
	DrawList.AddRect({Outer.X, Window.Y, Window.X - Outer.X, Window.H}, Color);
	DrawList.AddRect({Right, Window.Y, OuterRight - Right, Window.H}, Color);

	constexpr int32 CornerSteps = 12;
	if (OuterRadius > 0.0f)
	{
		const float OuterStep = OuterRadius / CornerSteps;
		for (int32 Index = 0; Index < CornerSteps; ++Index)
		{
			const float Y = Index * OuterStep;
			const float DY = OuterRadius - Y - OuterStep * 0.5f;
			const float Inset = OuterRadius - std::sqrt(std::max(0.0f, OuterRadius * OuterRadius - DY * DY));
			DrawList.AddRect({Outer.X + Inset, Outer.Y + Y, Outer.W - 2.0f * Inset, OuterStep}, Color);
			DrawList.AddRect({Outer.X + Inset, OuterBottom - Y - OuterStep, Outer.W - 2.0f * Inset, OuterStep}, Color);
		}
	}
	const float Step = Radius / CornerSteps;
	for (int32 Index = 0; Index < CornerSteps; ++Index)
	{
		const float Y = Index * Step;
		const float DY = Radius - Y - Step * 0.5f;
		const float Inset = Radius - std::sqrt(std::max(0.0f, Radius * Radius - DY * DY));
		DrawList.AddRect({Window.X, Window.Y + Y, Inset, Step}, Color);
		DrawList.AddRect({Right - Inset, Window.Y + Y, Inset, Step}, Color);
		DrawList.AddRect({Window.X, Bottom - Y - Step, Inset, Step}, Color);
		DrawList.AddRect({Right - Inset, Bottom - Y - Step, Inset, Step}, Color);
	}
}

void UPhotoPuzzleFrame::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	if (!IsVisible())
		return;

	if (ViewfinderAlpha > 0.0f)
	{
		const auto Frame = FPhotoFrame::Centered(static_cast<uint32>(CachedRect.W), static_cast<uint32>(CachedRect.H),
			FPhotoCameraState::PuzzleFrameHeightOnScreen, FilmAspect);
		const float Left = CachedRect.X + Frame.X;
		const float Top = CachedRect.Y + Frame.Y;
		const float Right = Left + Frame.Width;
		const float Bottom = Top + Frame.Height;
		const float Opacity = ParentOpacity * RenderOpacity * ViewfinderAlpha;

		if (IsShutterPlaying())
		{
			float Coverage = 0.0f;
			if (ShutterElapsed < ShutterCloseDuration)
			{
				const float T = std::clamp(ShutterElapsed / ShutterCloseDuration, 0.0f, 1.0f);
				Coverage = T * T; // 빠르게 내려오며 닫힘 (Ease-In)
			}
			else if (ShutterElapsed < ShutterCloseDuration + ShutterHoldDuration)
			{
				Coverage = 1.0f;
			}
			else
			{
				const float T = std::clamp((ShutterElapsed - ShutterCloseDuration - ShutterHoldDuration) / ShutterOpenDuration, 0.0f, 1.0f);
				const float Inv = 1.0f - T;
				Coverage = Inv * Inv; // 부드럽게 올라가며 열림 (Ease-Out)
			}

			const float BladeHeight = Frame.Height * 0.5f * Coverage;
			if (BladeHeight > 0.5f)
			{
				const FLinearColor CurtainColor(0.03f, 0.03f, 0.035f, 0.98f * Opacity);
				const float FrameWidth = static_cast<float>(Frame.Width);
				// 위·아래 셔터 블레이드가 중앙으로 동시에 닫혔다가 다시 열림
				DrawList.AddRect({ Left, Top, FrameWidth, BladeHeight }, CurtainColor);
				DrawList.AddRect({ Left, Bottom - BladeHeight, FrameWidth, BladeHeight }, CurtainColor);

				if (Coverage < 0.999f)
				{
					const FLinearColor EdgeColor(0.35f, 0.35f, 0.38f, 0.9f * Opacity);
					const float TopEdgeY = Top + BladeHeight;
					const float BottomEdgeY = Bottom - BladeHeight;
					DrawList.AddLine(FVector2(Left, TopEdgeY), FVector2(Right, TopEdgeY), 2.0f, EdgeColor);
					DrawList.AddLine(FVector2(Left, BottomEdgeY), FVector2(Right, BottomEdgeY), 2.0f, EdgeColor);
				}
			}
		}

		const float FrameWidth = static_cast<float>(Frame.Width);
		const float FrameHeight = static_cast<float>(Frame.Height);
		const float ShortSide = std::min(FrameWidth, FrameHeight);
		const float Scale = std::min(CachedScale, FrameWidth / 360.0f);
		const FUIRect Window{Left, Top, FrameWidth, FrameHeight};
		const float Radius = ShortSide * 0.055f;
		const float Rim = ShortSide * 0.052f;
		const float CasingX = std::min(FrameWidth * 0.24f, Left - CachedRect.X);
		const float CasingY = std::min(FrameHeight * 0.25f, Top - CachedRect.Y);
		const FUIRect Casing{Left - CasingX, Top - CasingY, FrameWidth + 2.0f * CasingX, FrameHeight + 2.0f * CasingY};
		const FUIRect Lip{Left - Rim, Top - Rim, FrameWidth + 2.0f * Rim, FrameHeight + 2.0f * Rim};
		DrawViewfinderSurround(DrawList, CachedRect, Window, Radius, FLinearColor(0.08f, 0.10f, 0.11f, 0.70f * Opacity));
		DrawViewfinderSurround(DrawList, Casing, Window, Radius, FLinearColor(0.035f, 0.046f, 0.046f, 0.83f * Opacity),
			std::min(CasingX, CasingY) * 0.40f);
		DrawViewfinderSurround(DrawList, Lip, Window, Radius, FLinearColor(0.008f, 0.012f, 0.014f, 0.92f * Opacity), Rim);

		const FVector2 Center((Left + Right) * 0.5f, (Top + Bottom) * 0.5f);
		const float Half = ShortSide * 0.12f;
		const float Arm = Half * 0.52f;
		const FLinearColor Reticle(0.012f, 0.020f, 0.021f, 0.95f * Opacity);
		const FVector2 Corners[] = {{Center.X - Half, Center.Y - Half}, {Center.X + Half, Center.Y - Half},
			{Center.X + Half, Center.Y + Half}, {Center.X - Half, Center.Y + Half}};
		for (const FVector2& Corner : Corners)
		{
			const FVector2 HorizontalEnd(Corner.X + (Corner.X < Center.X ? Arm : -Arm), Corner.Y);
			const FVector2 VerticalEnd(Corner.X, Corner.Y + (Corner.Y < Center.Y ? Arm : -Arm));
			DrawList.AddLine(Corner, HorizontalEnd, 2.0f * Scale, Reticle);
			DrawList.AddLine(Corner, VerticalEnd, 2.0f * Scale, Reticle);
		}

		if (Font && Scale > 0.0f)
		{
			const FString FilmLabel = RemainingFilm < 0 ? "무제한" : std::to_string(RemainingFilm) + "장";
			const char* AspectLabel = FilmAspect == FPhotoCameraState::HalfFrameAspect ? "3:4" : "3:2";
			const FString Readout = FString(AspectLabel) + "  |  필름 " + FilmLabel + "  |  필터 " + GetPhotoFilterLabel(FilterStyle);
			const float FontSize = 22.0f * Scale;
			const float LabelWidth = FUIDrawList::MeasureText(Readout, *Font, FontSize).X + 24.0f * Scale;
			const FUIRect LabelRect{Left + (FrameWidth - LabelWidth) * 0.5f, Bottom + Rim + 10.0f * Scale, LabelWidth, 36.0f * Scale};
			DrawList.AddText(LabelRect, Readout, *Font, FontSize, FLinearColor(0.88f, 0.91f, 0.90f, Opacity), 1);
		}
	}

	PaintPlacementSnap(DrawList, ParentOpacity);

	if (bShowCrosshair)
	{
		const float CX = CachedRect.X + CachedRect.W * 0.5f;
		const float CY = CachedRect.Y + CachedRect.H * 0.5f;
		if (bInteractFocused)
		{
			const FLinearColor FocusColor(1.0f, 0.92f, 0.45f, 0.95f * ParentOpacity);
			const float Half = 7.0f;
			DrawList.AddLine(FVector2(CX - Half, CY - Half), FVector2(CX + Half, CY - Half), 2.0f, FocusColor);
			DrawList.AddLine(FVector2(CX + Half, CY - Half), FVector2(CX + Half, CY + Half), 2.0f, FocusColor);
			DrawList.AddLine(FVector2(CX + Half, CY + Half), FVector2(CX - Half, CY + Half), 2.0f, FocusColor);
			DrawList.AddLine(FVector2(CX - Half, CY + Half), FVector2(CX - Half, CY - Half), 2.0f, FocusColor);
			DrawList.AddRect(FUIRect{CX - 2.0f, CY - 2.0f, 4.0f, 4.0f}, FocusColor);
		}
		else
		{
			const FLinearColor DotColor(1.0f, 1.0f, 1.0f, 0.75f * ParentOpacity);
			DrawList.AddRect(FUIRect{CX - 2.0f, CY - 2.0f, 4.0f, 4.0f}, DotColor);
		}
	}
}

void UPhotoPuzzleImage::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	if (!IsVisible())
		return;

	const float ThumbW = std::max(ThumbnailSize.X, 1.0f);
	const float ThumbH = std::max(ThumbnailSize.Y, 1.0f);
	const float PhotoAspect = ThumbW / ThumbH;

	// Ready 위치: 오른쪽 아래 썸네일
	const FUIRect ReadyRect{
		CachedRect.X + CachedRect.W - 28.0f - ThumbW,
		CachedRect.Y + CachedRect.H - 74.0f - ThumbH,
		ThumbW,
		ThumbH
	};

	// Aiming 위치: 화면 중앙 카메라 촬영 영역
	const auto Frame = FPhotoFrame::Centered(static_cast<uint32>(CachedRect.W), static_cast<uint32>(CachedRect.H),
		AimFrameHeightOnScreen, PhotoAspect);
	const FUIRect AimRect{
		CachedRect.X + Frame.X,
		CachedRect.Y + Frame.Y,
		static_cast<float>(Frame.Width),
		static_cast<float>(Frame.Height)
	};

	const float ClampedAlpha = std::clamp(AimAlpha, 0.0f, 1.0f);
	const float Ease = ClampedAlpha * (2.0f - ClampedAlpha); // Ease-Out
	const auto LerpF = [](float A, float B, float T) { return A + (B - A) * T; };

	const float ReadyCX = ReadyRect.X + ReadyRect.W * 0.5f;
	const float ReadyCY = ReadyRect.Y + ReadyRect.H * 0.5f;
	const float AimCX = AimRect.X + AimRect.W * 0.5f;
	const float AimCY = AimRect.Y + AimRect.H * 0.5f;

	const float DrawW = LerpF(ReadyRect.W, AimRect.W, Ease);
	const float DrawH = LerpF(ReadyRect.H, AimRect.H, Ease);
	const float DrawCX = LerpF(ReadyCX, AimCX, Ease);
	const float DrawCY = LerpF(ReadyCY, AimCY, Ease);
	const FUIRect DrawRect{ DrawCX - DrawW * 0.5f, DrawCY - DrawH * 0.5f, DrawW, DrawH };

	const float EffectiveAngle = RotationDeg * Ease;
	const float Rad = EffectiveAngle * (3.14159265f / 180.0f);
	const float CosA = std::cos(Rad);
	const float SinA = std::sin(Rad);
	const auto RotatePoint = [&](const FVector2& Pt)
	{
		const float DX = Pt.X - DrawCX;
		const float DY = Pt.Y - DrawCY;
		return FVector2(DrawCX + DX * CosA - DY * SinA, DrawCY + DX * SinA + DY * CosA);
	};

	// 불투명하게 그려 실제 월드 위에 사진이 겹쳐지는 착시 효과를 유지한다
	const float Opacity = ParentOpacity * RenderOpacity;
	FLinearColor Color = ColorAndOpacity;
	Color.A *= Opacity;

	if (UTexture2D* Tex = GetTexture())
		DrawList.AddRotatedImage(DrawRect, EffectiveAngle, Tex, Color);
	else
		DrawList.AddRect(DrawRect, Color);

	// 사진 테두리
	const FLinearColor BorderColor(1.0f, 1.0f, 1.0f, 0.75f * Opacity);
	const FVector2 C0 = RotatePoint(FVector2(DrawRect.X, DrawRect.Y));
	const FVector2 C1 = RotatePoint(FVector2(DrawRect.X + DrawRect.W, DrawRect.Y));
	const FVector2 C2 = RotatePoint(FVector2(DrawRect.X + DrawRect.W, DrawRect.Y + DrawRect.H));
	const FVector2 C3 = RotatePoint(FVector2(DrawRect.X, DrawRect.Y + DrawRect.H));
	DrawList.AddLine(C0, C1, 2.0f, BorderColor);
	DrawList.AddLine(C1, C2, 2.0f, BorderColor);
	DrawList.AddLine(C2, C3, 2.0f, BorderColor);
	DrawList.AddLine(C3, C0, 2.0f, BorderColor);

	if (HoldProgress > 0.0f)
	{
		const float Inset = std::min(16.0f * CachedScale, std::min(DrawW, DrawH) * 0.2f);
		const float TrackY = DrawRect.Y + DrawH - Inset;
		const FVector2 Start = RotatePoint({DrawRect.X + Inset, TrackY});
		const FVector2 End = RotatePoint({DrawRect.X + DrawW - Inset, TrackY});
		DrawList.AddLine(Start, End, 8.0f * CachedScale, FLinearColor(0.05f, 0.05f, 0.06f, 0.85f * Opacity));
		DrawList.AddLine(Start, Start + (End - Start) * HoldProgress, 4.0f * CachedScale,
			FLinearColor(1.0f, 0.86f, 0.52f, Opacity));
	}

	if (!bShowMeshOverlay)
		return;

	const auto ToImage = [&](const FVector2& Point)
	{
		return RotatePoint(FVector2(DrawRect.X + Point.X * DrawRect.W, DrawRect.Y + Point.Y * DrawRect.H));
	};
	for (const FOverlayTriangle& Triangle : OverlayTriangles)
	{
		const FLinearColor TriColor = Triangle.bCut ? FLinearColor(1.0f, 0.55f, 0.1f, Opacity) :
			FLinearColor(0.1f, 0.9f, 1.0f, Opacity * 0.8f);
		const float Width = Triangle.bCut ? 2.0f : 1.0f;
		const FVector2 A = ToImage(Triangle.Points[0]);
		const FVector2 B = ToImage(Triangle.Points[1]);
		const FVector2 C = ToImage(Triangle.Points[2]);
		DrawList.AddLine(A, B, Width, TriColor);
		DrawList.AddLine(B, C, Width, TriColor);
		DrawList.AddLine(C, A, Width, TriColor);
	}
}

// 카드 HUD가 마우스 입력을 통과시키고 장수 표시에 사용할 폰트를 준비한다.
UPhotoInventoryWidget::UPhotoInventoryWidget()
{
	Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	Font = UAssetManager::GetAssetByPath<UFont>("Engine/Fonts/Pretendard.json");
}

// 인벤토리의 썸네일과 선택을 반영하고, Q로 전환할 때는 보간값을 유지한다.
void UPhotoInventoryWidget::SetPhotos(const TArray<FHeldPhotoSlot>& Slots, int32 SelectedIndex, bool bAnimateSelection)
{
	bAnimateSelection = bAnimateSelection && Cards.Num() == Slots.Num();
	Cards.SetNum(Slots.Num(), false);
	ActiveIndex = SelectedIndex;
	for (int32 Index = 0; Index < Slots.Num(); ++Index)
	{
		const FHeldPhotoSlot& Slot = Slots[Index];
		FCard& Card = Cards[Index];
		Card.Texture = Slot.Texture ? Slot.Texture : Slot.BackdropTexture;
		Card.Aspect = std::clamp(Slot.Aspect, 0.25f, 4.0f);
		if (!bAnimateSelection)
			Card.SelectionAlpha = Index == ActiveIndex ? 1.0f : 0.0f;
	}
}

// 선택된 카드는 들어 올리고 이전 카드는 원래 위치로 되돌린다.
void UPhotoInventoryWidget::Tick(float DeltaTime)
{
	const float Step = DeltaTime / 0.16f;
	for (int32 Index = 0; Index < Cards.Num(); ++Index)
	{
		float& Alpha = Cards[Index].SelectionAlpha;
		Alpha = std::clamp(Alpha + (Index == ActiveIndex ? Step : -Step), 0.0f, 1.0f);
	}
}

// 좌하단에 썸네일을 부채꼴로 그리고 선택 카드를 맨 앞에 표시한다.
void UPhotoInventoryWidget::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	if (!IsVisible() || Cards.Num() < 2)
		return;

	constexpr int32 MaxVisibleCards = 6;
	const int32 VisibleCount = std::min(Cards.Num(), MaxVisibleCards);
	const int32 FirstIndex = std::clamp(ActiveIndex - VisibleCount / 2, 0, Cards.Num() - VisibleCount);
	const float Scale = std::min(CachedScale, CachedRect.W / 960.0f);
	const float OriginX = CachedRect.X + 105.0f * Scale;
	const float Bottom = CachedRect.Y + CachedRect.H;
	const float Opacity = ParentOpacity * RenderOpacity;

	// 사진 비율을 유지하고 회전된 종이 위에 썸네일을 그린다.
	const auto DrawCard = [&](int32 Index)
	{
		const FCard& Card = Cards[Index];
		const float Position = static_cast<float>(Index - FirstIndex);
		const float Fan = 2.0f * Position / (VisibleCount - 1) - 1.0f;
		const float Lift = Card.SelectionAlpha * Card.SelectionAlpha * (3.0f - 2.0f * Card.SelectionAlpha);
		const float Angle = Fan * 17.0f * (1.0f - Lift * 0.65f);
		const float Radians = Angle * (3.14159265f / 180.0f);
		const FVector2 Along(std::cos(Radians), std::sin(Radians));
		const FVector2 Down(-Along.Y, Along.X);
		const FVector2 Center(OriginX + Position * 48.0f * Scale,
			Bottom - (157.0f + 15.0f * (1.0f - Fan * Fan) + 28.0f * Lift) * Scale);
		const float CardScale = Scale * (1.0f + 0.12f * Lift);
		const float Width = std::min(112.0f, 80.0f * Card.Aspect) * CardScale;
		const float Height = Width / Card.Aspect;
		const FVector2 PaperCenter = Center + Down * (4.0f * CardScale);
		const FVector2 PaperHalfWidth = Along * (Width * 0.5f + 7.0f * CardScale);
		const float PaperHeight = Height + 22.0f * CardScale;
		const FVector2 ShadowOffset(0.0f, 3.0f * Scale);
		DrawList.AddLine(PaperCenter - PaperHalfWidth + ShadowOffset, PaperCenter + PaperHalfWidth + ShadowOffset,
			PaperHeight + 2.0f * Scale, FLinearColor(0.0f, 0.0f, 0.0f, 0.65f * Opacity));
		DrawList.AddLine(PaperCenter - PaperHalfWidth, PaperCenter + PaperHalfWidth, PaperHeight,
			FLinearColor(0.82f + 0.18f * Lift, 0.81f + 0.13f * Lift, 0.77f - 0.19f * Lift, Opacity));
		if (Card.Texture)
			DrawList.AddRotatedImage({Center.X - Width * 0.5f, Center.Y - Height * 0.5f, Width, Height},
				Angle, Card.Texture.get(), FLinearColor(1.0f, 1.0f, 1.0f, Opacity));
		else
			DrawList.AddLine(Center - Along * (Width * 0.5f), Center + Along * (Width * 0.5f),
				Height, FLinearColor(0.18f, 0.18f, 0.18f, Opacity));
	};

	for (int32 Index = FirstIndex; Index < FirstIndex + VisibleCount; ++Index)
		if (Index != ActiveIndex)
			DrawCard(Index);
	if (Cards.IsValidIndex(ActiveIndex))
		DrawCard(ActiveIndex);

	if (Font && Cards.Num() > MaxVisibleCards)
	{
		const FString Count = std::to_string(ActiveIndex + 1) + " / " + std::to_string(Cards.Num());
		const FUIRect CountRect{CachedRect.X + 42.0f * Scale, Bottom - 89.0f * Scale, 78.0f * Scale, 30.0f * Scale};
		DrawList.AddRect(CountRect, FLinearColor(0.0f, 0.0f, 0.0f, 0.65f * Opacity));
		DrawList.AddText(CountRect, Count, *Font, 20.0f * Scale, FLinearColor(1.0f, 1.0f, 1.0f, Opacity), 1);
	}
}

APhotoPuzzleCharacter::APhotoPuzzleCharacter()
{
	PrimaryActorTick.bCanEverTick = true;
	SkeletalMeshComponent->SetCollisionProfileName(FName("NoCollision"));
	SkeletalMeshComponent->SetHiddenInGame(true);

	// 레퍼런스 프롤로그 체감(천천히 둘러보는 산책 템포)에 맞춘 이동 속도와 몸 반경.
	// 캡슐 반높이(100)는 그대로 둬서 눈높이 165cm를 유지한다.
	CapsuleComponent->CapsuleRadius = 35.0f;
	CharacterMovementComponent->MaxWalkSpeed = 350.0f;

	EyeCamera = CreateDefaultSubobject<UCameraComponent>("EyeCamera");
	EyeCamera->SetupAttachment(CapsuleComponent);
	EyeCamera->SetRelativeLocation(FVector(0.0f, 0.0f, 65.0f));
	EyeCamera->SetExternalInputManaged(true);
	// Pitch belongs to the camera so the movement capsule stays upright.
	EyeCamera->bUsePawnControlRotation = true;
}

void APhotoPuzzleCharacter::BeginPlay()
{
	Super::BeginPlay();
	StartLocation = GetActorLocation();
	LastFootstepLocation = StartLocation;
}

void APhotoPuzzleCharacter::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	const FVector Location = GetActorLocation();
	FVector FootstepDelta = Location - LastFootstepLocation;
	FootstepDelta.Z = 0.0f;
	LastFootstepLocation = Location;
	auto* PC = Cast<APhotoPuzzlePlayerController>(GetWorld()->GetPlayerController());
	if (PC && PC->IsRewinding())
	{
		FootstepTravel = 0.0f;
		return;
	}
	if (Location.Z < StartLocation.Z - 1000.0f)
	{
		FootstepTravel = 0.0f;
		if (PC && PC->StartAutoRewind())
			return;
		CharacterMovementComponent->StopMovementImmediately();
		CapsuleComponent->SetWorldLocation(StartLocation, false);
		LastFootstepLocation = StartLocation;
		return;
	}

	constexpr float FootstepStride = 125.0f;
	constexpr float MinFootstepSpeed = 15.0f;
	constexpr float FootstepTravelTolerance = 10.0f;
	const float Distance = FootstepDelta.Size();
	const float MaxWalkTravel = CharacterMovementComponent->MaxWalkSpeed * DeltaTime + FootstepTravelTolerance;
	if (!PC || PC->GetPawn() != this || PC->IsMoveInputIgnored() || PC->IsPortalTransitionActive() || GetWorld()->IsPaused() ||
		!CharacterMovementComponent->IsMovingOnGround() || DeltaTime <= 0.0f ||
		Distance <= MinFootstepSpeed * DeltaTime || Distance > MaxWalkTravel)
	{
		FootstepTravel = 0.0f;
		return;
	}
	FootstepTravel += Distance;
	if (FootstepTravel >= FootstepStride)
	{
		FootstepTravel = std::fmod(FootstepTravel, FootstepStride);
		PhotoAudio::PlayOneShot(GetWorld(), PhotoAudio::EEvent::Footstep);
	}
}

// 실제로 지면을 떠난 점프에만 발구름 소리를 재생한다.
void APhotoPuzzleCharacter::Jump()
{
	const bool bWasFalling = IsFalling();
	Super::Jump();
	if (!bWasFalling && IsFalling())
	{
		FootstepTravel = 0.0f;
		PhotoAudio::PlayOneShot(GetWorld(), PhotoAudio::EEvent::Jump);
	}
}

// 이동 컴포넌트가 착지를 확인하면 발소리 거리를 초기화하고 착지음을 재생한다.
void APhotoPuzzleCharacter::Landed(const FHitResult& Hit)
{
	Super::Landed(Hit);
	FootstepTravel = 0.0f;
	LastFootstepLocation = GetActorLocation();
	const auto* PC = Cast<APhotoPuzzlePlayerController>(GetController());
	if (PC && !PC->IsRewinding() && !PC->IsPortalTransitionActive())
		PhotoAudio::PlayOneShot(GetWorld(), PhotoAudio::EEvent::Land);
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
	ValidPreviewMaterial = MakePhotoMaterial(FVector4(0.04f, 0.9f, 0.7f, 0.57f), EMaterialBlendMode::Translucent);
	BlockedPreviewMaterial = MakePhotoMaterial(FVector4(1.0f, 0.12f, 0.08f, 0.57f), EMaterialBlendMode::Translucent);
	CreateHeldPhotoCard();
	CreateHeldCameraProp();

	ApplyStageSettings();
	BackgroundMusic.Start(*this, PhotoAudio::GetStageMusic(*GetWorld()));
	// 텔레포터로 넘어온 게 아니면 새 게임이라 도움말을 처음부터 다시 보여 준다
	const bool bArrivedByTeleport = GArrivedByTeleporter || APortalActor::ConsumeArrivedByPortal();
	if (!bArrivedByTeleport)
		GLearnedKeyHints = 0;
	TeleportArrivalDelay = bArrivedByTeleport ? 1.0f : -1.0f;
	GArrivedByTeleporter = false;
	StageElapsed = 0.0f;
	VerifyShotFrameDelay = 6;
	bVerifyShotsDone = false;

	PhotoHUD = NewObject<UUserWidget>();
	auto* Canvas = NewObject<UCanvasPanel>(PhotoHUD);
	PhotoFrame = NewObject<UPhotoPuzzleFrame>(Canvas);
	PhotoFrame->Anchors = FVector4(0, 0, 1, 1);
	PhotoFrame->Offsets = FVector4(0, 0, 0, 0);
	PhotoFrame->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	Canvas->AddChild(PhotoFrame);

	PhotoImage = NewObject<UPhotoPuzzleImage>(Canvas);
	PhotoImage->Anchors = FVector4(0, 0, 1, 1);
	PhotoImage->Offsets = FVector4(0, 0, 0, 0);
	PhotoImage->SetThumbnailSize(FVector2(300.0f, 188.0f));
	PhotoImage->Visibility = static_cast<int32>(EUIVisibility::Hidden);
	Canvas->AddChild(PhotoImage);

	InventoryWidget = NewObject<UPhotoInventoryWidget>(Canvas);
	InventoryWidget->Anchors = FVector4(0, 0, 1, 1);
	InventoryWidget->Offsets = FVector4(0, 0, 0, 0);
	InventoryWidget->SetPhotos(PhotoInventory, ActivePhotoIndex, false);
	Canvas->AddChild(InventoryWidget);

	PhotoPrompt = NewObject<UTextBlock>(Canvas);
	PhotoPrompt->Anchors = FVector4(0.5f, 1, 0.5f, 1);
	PhotoPrompt->Offsets = FVector4(0, -28, 0, 0);
	PhotoPrompt->AlignmentX = 0.5f;
	PhotoPrompt->AlignmentY = 1;
	PhotoPrompt->FontSize = 24;
	Canvas->AddChild(PhotoPrompt);

	SubtitleBar = NewObject<UPhotoSubtitleBar>(Canvas);
	SubtitleBar->Anchors = FVector4(0, 0, 1, 1);
	SubtitleBar->Offsets = FVector4(0, 0, 0, 0);
	Canvas->AddChild(SubtitleBar);

	KeyHint = NewObject<UPhotoKeyHint>(Canvas);
	KeyHint->Anchors = FVector4(0, 0, 1, 1);
	KeyHint->Offsets = FVector4(0, 0, 0, 0);
	Canvas->AddChild(KeyHint);

	RewindTimeline = NewObject<UPhotoRewindTimeline>(Canvas);
	RewindTimeline->Anchors = FVector4(0, 0, 1, 1);
	RewindTimeline->Offsets = FVector4(0, 0, 0, 0);
	RewindTimeline->Visibility = static_cast<int32>(EUIVisibility::Hidden);
	Canvas->AddChild(RewindTimeline);

	SyncPhotoHUDVisibility();
	PhotoHUD->SetRootWidget(Canvas);
	PhotoHUD->SetOwningWorld(GetWorld());
	PhotoHUD->OnDestroyed = [this]() {
		PhotoHUD = nullptr;
		PhotoFrame = nullptr;
		PhotoImage = nullptr;
		InventoryWidget = nullptr;
		PhotoPrompt = nullptr;
		SubtitleBar = nullptr;
		KeyHint = nullptr;
		RewindTimeline = nullptr;
	};
	PhotoHUD->AddToViewport();
	if (!PhotoHUD->IsInViewport())
		PhotoHUD->Destroy();
	// 씬 액터의 BeginPlay가 먼저 실행되어 이미 시네마틱 모드일 수 있으므로 뷰포트 추가 후에도 비표시를 재확정한다.
	SyncPhotoHUDVisibility();
}

void APhotoPuzzlePlayerController::EndPlay()
{
	ResetRewindInput();
	ClearInteractionFocus();
	ClearPlacementFeedback();
	if (IsRewinding())
		StopRewind();
	RewindSound.Stop();
	BackgroundMusic.Stop();
	RewindFadeStrength = 0.0f;
	RewindBandPhase = 0.0f;
	LastRewindVisualTime = -1.0;
	CancelPendingPhotoCapture();
	if (HeldPhotoPictureMaterial)
		HeldPhotoPictureMaterial->SetBaseColorTexture(nullptr);
	ClearPreviews();
	if (PhotoHUD)
		PhotoHUD->Destroy();
	if (PauseMenu)
		PauseMenu->Destroy();
	HeldActor.Reset();
	AligningPerspective.Reset();
	PerspectiveInputCooldown = 0.0f;
	bPerspectiveLookInputThisFrame = false;
	HeldState = EHeldObjectState::None;
	HoldState = EPhotoHoldState::None;
	AimBlendAlpha = 0.0f;
	PhotoRollAngle = 0.0f;
	bPlaceHolding = false;
	PlaceHoldTime = 0.0f;
	RewindSamples.Reset();
	DiscardPhotoEvents(RewindEvents.Num());
	PhotoInventory.Reset();
	ActivePhotoIndex = -1;
	PhotoCapturedActors.Reset();
	SubtitleQueue.Reset();
	SubtitleIndex = -1;
	SubtitleTimer = 0.0f;
	ActiveKeyHint = -1;
	CurrentPhotoAssetPath.clear();
	CapturedTexture.reset();
	BackdropTexture.reset();
	Super::EndPlay();
}

void APhotoPuzzlePlayerController::ApplyStageSettings()
{
	StageTitle = "Viewfinder";
	bInstantCameraUnlocked = true;
	RemainingFilm = -1;
	ActiveCameraFilter = EMaterialRenderStyle::Default;
	CaptureMaxDepth = 2000.0f;
	UWorld* World = GetWorld();
	if (!World)
		return;
	for (ULevel* Level : World->GetLevels())
		for (AActor* Actor : Level->GetActors())
			if (auto* Settings = Cast<APhotoStageSettingsActor>(Actor))
			{
				StageTitle = Settings->StageTitle;
				bInstantCameraUnlocked = Settings->bStartWithInstantCamera;
				RemainingFilm = Settings->InitialFilmCount;
				ActiveCameraFilter = Settings->GetInitialFilter();
				if (Settings->PlayerCaptureMaxDepth > 0.0f)
					CaptureMaxDepth = Settings->PlayerCaptureMaxDepth;
				ConfigureRewindBridge(Settings->RewindBridgePartPrefix, Settings->RewindBridgeTriggerPlank);
				return;
			}
}

void APhotoPuzzlePlayerController::ConfigureRewindBridge(const FString& PartPrefix, const FString& TriggerPlank)
{
	RewindBridgeParts.Reset();
	RewindBridgeTrigger.Reset();
	RewindBridgeCollapseTime = -1.0f;

	if (PartPrefix.empty() || TriggerPlank.empty())
		return;

	for (ULevel* Level : GetWorld()->GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || GetWorld()->IsPendingDestroy(Actor) || !Actor->GetName().starts_with(PartPrefix))
				continue;

			UPrimitiveComponent* PartComp = nullptr;
			if (UPhotoCuttableComponent* Cuttable = PhotoCuttable::FindMutable(Actor))
				PartComp = Cuttable->GetMesh();
			else if (auto* StaticActor = Cast<AStaticMeshActor>(Actor))
				PartComp = StaticActor->GetStaticMeshComponent();
			if (!PartComp)
				continue;

			RewindBridgeParts.Add({PartComp, PartComp->GetWorldLocation(), PartComp->GetWorldRotation(), PartComp->GetCollisionEnabled()});
			if (Actor->GetName() == TriggerPlank)
			{
				RewindBridgeTrigger = PartComp;
				RewindBridgeCenter = PartComp->GetWorldLocation();
			}
		}
}

void APhotoPuzzlePlayerController::TickRewindBridge(const APhotoPuzzleCharacter& Character)
{
	if (!bRewindEnabled || IsPortalTransitionActive())
		return;

	if (RewindBridgeCollapseTime < 0.0f)
	{
		const UPrimitiveComponent* Trigger = RewindBridgeTrigger.Get();
		if (!Trigger || !Character.CapsuleComponent || RewindSamples.Num() < 2 ||
			!Character.CharacterMovementComponent->IsMovingOnGround())
			return;
		const FVector Feet = Character.GetActorLocation() -
			FVector(0.0f, 0.0f, Character.CapsuleComponent->GetScaledCapsuleHalfHeight());
		FVector Center = RewindBridgeCenter;
		FVector Extent(50.0f, 50.0f, 50.0f);
		if (const auto* StaticTrigger = Cast<UStaticMeshComponent>(Trigger))
		{
			const FBox LocalBounds = StaticTrigger->CalcLocalBounds();
			const FVector WorldScale = StaticTrigger->GetWorldScale3D();
			const FVector LocalCenter = (LocalBounds.Min + LocalBounds.Max) * 0.5f;
			Center = Trigger->GetWorldLocation() +
				Trigger->GetWorldRotation().Quaternion().RotateVector(LocalCenter * WorldScale);
			Extent = (LocalBounds.Max - LocalBounds.Min) * 0.5f * WorldScale.GetAbs();
		}
		else if (const auto* BoxTrigger = Cast<UBoxComponent>(Trigger))
		{
			Extent = BoxTrigger->GetScaledBoxExtent();
		}
		else
		{
			const FBox Bounds = Trigger->CalcBounds();
			Center = (Bounds.Min + Bounds.Max) * 0.5f;
			Extent = (Bounds.Max - Bounds.Min) * 0.5f;
		}
		const FVector Offset = Trigger->GetWorldRotation().Quaternion().UnitInverse().RotateVector(Feet - Center);
		if (std::abs(Offset.X) > Extent.X + 18.0f || std::abs(Offset.Y) > Extent.Y ||
			Offset.Z < -10.0f || Offset.Z > Extent.Z + 12.0f)
			return;
		RewindBridgeCollapseTime = RecordTime;
		PhotoAudio::PlayOneShotAtLocation(GetWorld(), Center, PhotoAudio::EEvent::BridgeCollapse);
	}

	ApplyRewindBridgePose(RecordTime);
}

void APhotoPuzzlePlayerController::ApplyRewindBridgePose(float Time)
{
	if (RewindBridgeCollapseTime < 0.0f)
		return;

	const bool bCollapsed = Time >= RewindBridgeCollapseTime;
	for (int32 Index = 0; Index < RewindBridgeParts.Num(); ++Index)
	{
		const FRewindBridgePart& Part = RewindBridgeParts[Index];
		UPrimitiveComponent* Comp = Part.Component.Get();
		if (!Comp)
			continue;

		const float Delay = std::min(0.18f, (Part.Location - RewindBridgeCenter).Size() * 0.00065f);
		const float Fall = std::clamp((Time - RewindBridgeCollapseTime - Delay) / 0.8f, 0.0f, 1.0f);
		const float Swing = Index % 2 == 0 ? 1.0f : -1.0f;
		const float Drop = 425.0f + Part.Location.Z - RewindBridgeCenter.Z;
		const float Tilt = 4.0f * Fall * (1.0f - Fall);
		const FVector Location = Part.Location + FVector(12.0f * Fall * Swing, 0.0f, -Drop * Fall * Fall);
		const FRotator Rotation(Part.Rotation.Pitch + 38.0f * Tilt * Swing,
			Part.Rotation.Yaw + 12.0f * Fall * Swing, Part.Rotation.Roll + 20.0f * Tilt);

		const ECollisionEnabled Collision = bCollapsed ? ECollisionEnabled::NoCollision : Part.Collision;
		if (bCollapsed && Comp->GetCollisionEnabled() != Collision)
			Comp->SetCollisionEnabled(Collision);
		if (!bCollapsed || (Location - Comp->GetWorldLocation()).SizeSquared() > SMALL_NUMBER)
			Comp->SetWorldLocationAndRotation(Location, Rotation, false);
		if (!bCollapsed && Comp->GetCollisionEnabled() != Collision)
			Comp->SetCollisionEnabled(Collision);
	}
}

namespace
{
PhotoGameplayState::FPhotoSlotSummary MakeSlotSummary(const FHeldPhotoSlot& Slot)
{
	return {
		Slot.Pieces.Num(),
		Slot.CapturedActors.Num(),
		(Slot.BackdropTexture || Slot.Texture) && !Slot.BackdropMesh.Vertices.IsEmpty()
	};
}
}

PhotoGameplayState::FPhotoStateSnapshot APhotoPuzzlePlayerController::BuildGameplayStateSnapshot() const
{
	PhotoGameplayState::FPhotoStateSnapshot State;
	State.InventoryCount = PhotoInventory.Num();
	State.ActivePhotoIndex = ActivePhotoIndex;
	State.HoldState = HoldState;
	State.HeldState = HeldState;
	State.bHasHeldItem = HeldActor.IsValid();
	State.bHasPhoto = bHasPhoto;
	State.bPhotoUsed = bPhotoUsed;
	State.bPhotoPreviewDirty = bPhotoPreviewDirty;
	State.bCapturePending = bCapturePending;
	State.bCameraAiming = bCameraAiming;
	State.bPlaceHolding = bPlaceHolding;
	State.bPlacementBlockedBySafety = bPlacementBlockedBySafety;
	State.PlaceHoldTime = PlaceHoldTime;
	State.PhotoRollAngle = PhotoRollAngle;
	State.AimBlendAlpha = AimBlendAlpha;
	State.CaptureStatus = CaptureStatus;
	State.PlacementStatus = PlacementStatus;
	State.ActiveSlot = {
		PhotoPieces.Num(),
		PhotoCapturedActors.Num(),
		(BackdropTexture || CapturedTexture) && !PhotoBackdropMesh.Vertices.IsEmpty()
	};
	return State;
}

void APhotoPuzzlePlayerController::ApplyGameplayStateSnapshot(const PhotoGameplayState::FPhotoStateSnapshot& State)
{
	ActivePhotoIndex = State.ActivePhotoIndex;
	HoldState = State.HoldState;
	HeldState = State.HeldState;
	bHasPhoto = State.bHasPhoto;
	bPhotoUsed = State.bPhotoUsed;
	bPhotoPreviewDirty = State.bPhotoPreviewDirty;
	bCapturePending = State.bCapturePending;
	bCameraAiming = State.bCameraAiming;
	bPlaceHolding = State.bPlaceHolding;
	bPlacementBlockedBySafety = State.bPlacementBlockedBySafety;
	PlaceHoldTime = State.PlaceHoldTime;
	PhotoRollAngle = State.PhotoRollAngle;
	AimBlendAlpha = State.AimBlendAlpha;
	CaptureStatus = State.CaptureStatus;
	PlacementStatus = State.PlacementStatus;
}

void APhotoPuzzlePlayerController::SyncActivePhotoFromInventory(bool bAnimateSelection)
{
	if (InventoryWidget)
		InventoryWidget->SetPhotos(PhotoInventory, ActivePhotoIndex, bAnimateSelection);

	PhotoGameplayState::FPhotoStateSnapshot State = BuildGameplayStateSnapshot();
	if (ActivePhotoIndex < 0 || ActivePhotoIndex >= PhotoInventory.Num())
	{
		PhotoGameplayState::ApplySyncActiveSlot(State, nullptr);
		ApplyGameplayStateSnapshot(State);
		PhotoPieces.Reset();
		PhotoCapturedActors.Reset();
		CapturedTexture.reset();
		BackdropTexture.reset();
		CurrentPhotoAssetPath.clear();
		PhotoBackdropMesh = FStaticMeshData{};
		PhotoFrozenLight = FFrozenPhotoLightData{};
		ClearPreviews();
		bPhotoPreviewDirty = false;
		HeldPhotoSwitchAlpha = 1.0f;
		UpdateHeldPhotoVisual(nullptr, 300.0f / 188.0f);
		if (PhotoImage)
		{
			PhotoImage->SetTexture(nullptr);
			PhotoImage->SetMeshOverlay({}, FMatrix());
		}
		return;
	}

	const FHeldPhotoSlot& Slot = PhotoInventory[ActivePhotoIndex];
	const PhotoGameplayState::FPhotoSlotSummary Summary = MakeSlotSummary(Slot);
	PhotoGameplayState::ApplySyncActiveSlot(State, &Summary);
	ApplyGameplayStateSnapshot(State);
	PhotoPieces = Slot.Pieces;
	PhotoCapturedActors = Slot.CapturedActors;
	VolumeInPhoto = Slot.Volume;
	PhotoToClip = Slot.PhotoToClip;
	PhotoBackdropMesh = Slot.BackdropMesh;
	PhotoFrozenLight = Slot.FrozenLight;
	CapturedTexture = Slot.Texture;
	BackdropTexture = Slot.BackdropTexture ? Slot.BackdropTexture : Slot.Texture;
	CurrentPhotoAssetPath = Slot.PhotoAssetPath;
	RebuildPreviews();
	bPhotoPreviewDirty = false;

	if (bAnimateSelection && HoldState == EPhotoHoldState::Ready && AimBlendAlpha <= 0.01f)
	{
		// 연타로 다시 고르면 현재 카드 높이에서 다음 전환을 이어간다.
		HeldPhotoSwitchAlpha = std::min(HeldPhotoSwitchAlpha, 1.0f - HeldPhotoSwitchAlpha);
	}
	else
	{
		HeldPhotoSwitchAlpha = 1.0f;
		UpdateHeldPhotoVisual(CapturedTexture.get(), Slot.Aspect);
	}
	if (PhotoImage)
	{
		PhotoImage->SetTexture(CapturedTexture.get());
		PhotoImage->SetThumbnailSize(Slot.ThumbnailSize);
		PhotoImage->SetAimFrameHeightOnScreen(Slot.FrameHeightOnScreen);
		PhotoImage->SetMeshOverlay(PhotoPieces, PhotoToClip);
	}
}

void APhotoPuzzlePlayerController::AddPhotoToInventory(FHeldPhotoSlot Slot, bool bInstantCapture)
{
	PhotoGameplayState::FPhotoStateSnapshot State = BuildGameplayStateSnapshot();
	PhotoInventory.Add(std::move(Slot));
	const PhotoGameplayState::FPhotoSlotSummary Summary = MakeSlotSummary(PhotoInventory.Last());
	if (bInstantCapture)
		PhotoGameplayState::ApplyInstantCapture(State, Summary);
	else
		PhotoGameplayState::ApplyAddPhoto(State, Summary, true);
	ApplyGameplayStateSnapshot(State);
	SyncActivePhotoFromInventory();
}

void APhotoPuzzlePlayerController::CycleHeldPhoto()
{
	if (PhotoInventory.IsEmpty())
	{
		SetPhotoHeld(false);
		return;
	}
	if (!IsPhotoHeld())
	{
		if (ActivePhotoIndex < 0 || ActivePhotoIndex >= PhotoInventory.Num())
			ActivePhotoIndex = 0;
		SyncActivePhotoFromInventory();
		SetPhotoHeld(true);
		return;
	}
	if (PhotoInventory.Num() > 1)
	{
		PhotoGameplayState::FPhotoStateSnapshot State = BuildGameplayStateSnapshot();
		PhotoGameplayState::ApplyCyclePhotoSelection(State);
		ApplyGameplayStateSnapshot(State);
		SyncActivePhotoFromInventory(true);
		PhotoAudio::PlayOneShot(GetWorld(), PhotoAudio::EEvent::PhotoCycle);
		CaptureStatus.clear();
	}
	else
	{
		SetPhotoHeld(false);
	}
}

void APhotoPuzzlePlayerController::StartSubtitleSequence(const FString& Speaker, const TArray<FString>& Lines)
{
	if (Lines.IsEmpty())
		return;
	// 같은 축음기를 여러 번 눌러도 재생 중인 대사를 겹쳐 쌓지 않는다
	for (const FSubtitleSequence& Queued : SubtitleQueue)
		if (Queued.Speaker == Speaker && Queued.Lines.Num() == Lines.Num() && Queued.Lines[0] == Lines[0])
			return;
	SubtitleQueue.Add({Speaker, Lines});
	if (SubtitleIndex < 0)
	{
		SubtitleIndex = 0;
		ShowCurrentSubtitle();
	}
}

void APhotoPuzzlePlayerController::ShowCurrentSubtitle()
{
	const FSubtitleSequence& Seq = SubtitleQueue[0];
	const FString& Line = Seq.Lines[SubtitleIndex];
	SubtitleTimer = GetSubtitleLineDuration(Line);
	if (SubtitleBar)
	{
		SubtitleBar->SetLine(Seq.Speaker.empty() ? Line : (Seq.Speaker + ": " + Line));
		SubtitleBar->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	}
}

void APhotoPuzzlePlayerController::TickSubtitles(float DeltaTime)
{
	if (SubtitleIndex < 0 || SubtitleQueue.IsEmpty())
		return;
	SubtitleTimer -= DeltaTime;
	if (SubtitleTimer > 0.0f)
		return;
	++SubtitleIndex;
	if (SubtitleIndex >= SubtitleQueue[0].Lines.Num())
	{
		SubtitleQueue.RemoveAt(0);
		SubtitleIndex = SubtitleQueue.IsEmpty() ? -1 : 0;
	}
	if (SubtitleIndex >= 0)
	{
		ShowCurrentSubtitle();
		return;
	}
	if (SubtitleBar)
		SubtitleBar->Visibility = static_cast<int32>(EUIVisibility::Hidden);
}

void APhotoPuzzlePlayerController::TickSubtitleTriggers(const APhotoPuzzleCharacter& Character)
{
	UWorld* World = GetWorld();
	if (!World || !Character.CapsuleComponent)
		return;
	const FVector Feet = Character.CapsuleComponent->GetWorldLocation();
	for (ULevel* Level : World->GetLevels())
		for (AActor* Actor : Level->GetActors())
			if (auto* Trigger = Cast<ASubtitleTriggerActor>(Actor))
				if (!Trigger->bFired && Trigger->EventName.empty() && Trigger->ContainsPoint(Feet))
				{
					Trigger->bFired = true;
					StartSubtitleSequence(Trigger->SpeakerName, Trigger->DialogueLines);
				}
}

void APhotoPuzzlePlayerController::FireSubtitleEvent(const FString& EventName)
{
	UWorld* World = GetWorld();
	if (!World)
		return;
	for (ULevel* Level : World->GetLevels())
		for (AActor* Actor : Level->GetActors())
			if (auto* Trigger = Cast<ASubtitleTriggerActor>(Actor))
				if (!Trigger->bFired && Trigger->EventName == EventName)
				{
					Trigger->bFired = true;
					StartSubtitleSequence(Trigger->SpeakerName, Trigger->DialogueLines);
					return;
				}
}

// 사용한 조작을 기록하고 다음 도움말까지의 시간을 초기화한다.
void APhotoPuzzlePlayerController::MarkKeyHintLearned(int32 Hint)
{
	if (IsKeyHintLearned(Hint))
		return;
	GLearnedKeyHints |= 1u << Hint;
	KeyHintElapsed = 0.0f;
}

// 플레이어 상태에 맞는 미학습 도움말을 골라 페이드한다.
void APhotoPuzzlePlayerController::TickKeyHints(float DeltaTime)
{
	StageElapsed += DeltaTime;
	KeyHintElapsed += DeltaTime;
	// 떨어졌을 때 자동으로 되감기는 건 플레이어가 R을 쓴 게 아니다
	if (!IsKeyHintLearned(KeyHint_Rewind) && (RewindMode == EPhotoRewindMode::Hold || RewindMode == EPhotoRewindMode::Quick))
		MarkKeyHintLearned(KeyHint_Rewind);
	if (!KeyHint)
		return;

	// 지금 이 조작이 필요한 상황인지. 익힌 도움말은 다시 띄우지 않는다
	const bool bHeld = IsPhotoHeld() && HeldState == EHeldObjectState::Photo;
	const bool bFree = HeldState == EHeldObjectState::None && !bHeld && !bCapturePending && !IsRewinding();
	auto Wants = [&](int32 Hint) -> bool {
		if (IsKeyHintLearned(Hint) || IsRewinding() || PauseMenu)
			return false;
		if (IsInCameraMode())
			return bCameraAiming ? Hint == KeyHint_TakePhoto && !bCapturePending && RemainingFilm != 0 : Hint == KeyHint_AimCamera;
		switch (Hint)
		{
		case KeyHint_Move: return StageElapsed > 0.6f;
		case KeyHint_Jump: return IsKeyHintLearned(KeyHint_Move) && KeyHintElapsed > 2.5f;
		case KeyHint_Interact: return FocusedInteractable.IsValid() && !IsPhotoAiming();
		case KeyHint_HoldPhoto: return bFree && bHasPhoto && !bPhotoUsed && !PhotoInventory.IsEmpty();
		case KeyHint_AimPhoto: return bHeld && HoldState == EPhotoHoldState::Ready;
		case KeyHint_PlacePhoto: return bHeld && IsPhotoAiming();
		case KeyHint_RotatePhoto: return bHeld && IsPhotoAiming() && IsKeyHintLearned(KeyHint_PlacePhoto);
		case KeyHint_Rewind: return bFree && IsKeyHintLearned(KeyHint_PlacePhoto) && KeyHintElapsed > 1.5f;
		case KeyHint_RaiseCamera: return bFree && bInstantCameraUnlocked;
		default: return false;
		}
	};

	const bool bKeepActive = ActiveKeyHint >= 0 && Wants(ActiveKeyHint);
	if (!bKeepActive && KeyHint->FadeAlpha <= 0.0f)
	{
		ActiveKeyHint = -1;
		// 바로 앞 도움말을 익힌 직후에는 잠깐 쉬고 다음 것을 띄운다
		if (KeyHintElapsed > 0.8f)
			for (int32 Hint = 0; Hint < KeyHint_Count; ++Hint)
				if (Wants(Hint))
				{
					ActiveKeyHint = Hint;
					TArray<FKeyHintCap> Caps;
					FString Text;
					GetKeyHintContent(Hint, Caps, Text);
					KeyHint->SetHint(Caps, Text);
					break;
				}
	}

	constexpr float FadeSeconds = 0.25f;
	const float Target = (ActiveKeyHint >= 0 && Wants(ActiveKeyHint)) ? 1.0f : 0.0f;
	const float Step = DeltaTime / FadeSeconds;
	KeyHint->FadeAlpha = Target > KeyHint->FadeAlpha
		? std::min(Target, KeyHint->FadeAlpha + Step)
		: std::max(Target, KeyHint->FadeAlpha - Step);
}

void APhotoPuzzlePlayerController::TryRunVerifyScreenshots()
{
	if (bVerifyShotsDone)
		return;
	char ShotSpecPath[MAX_PATH] = {};
	char OutDirPath[MAX_PATH] = {};
	if (GetEnvironmentVariableA("KURISU_VERIFY_SHOTS", ShotSpecPath, MAX_PATH) == 0 ||
		GetEnvironmentVariableA("KURISU_VERIFY_OUT", OutDirPath, MAX_PATH) == 0)
	{
		bVerifyShotsDone = true;
		return;
	}
	if (VerifyShotFrameDelay > 0)
	{
		--VerifyShotFrameDelay;
		return;
	}
	bVerifyShotsDone = true;
	UWorld* World = GetWorld();
	if (!World)
		return;

	std::ifstream File(ShotSpecPath);
	if (!File.is_open())
		return;
	std::string Line;
	int32 Saved = 0;
	while (std::getline(File, Line))
	{
		if (Line.empty() || Line[0] == '#')
			continue;
		std::istringstream Iss(Line);
		std::string Name;
		float X = 0, Y = 0, Z = 0, Pitch = 0, Yaw = 0, Fov = 60.0f;
		if (!(Iss >> Name >> X >> Y >> Z >> Pitch >> Yaw))
			continue;
		Iss >> Fov;
		const std::filesystem::path OutPng = std::filesystem::path(OutDirPath) / (Name + ".png");
		if (RenderVerificationScreenshot(*World, FVector(X, Y, Z), FRotator(Pitch, Yaw, 0.0f), Fov, OutPng))
		{
			++Saved;
			KRS_LOG(Info, "[VerifyShot] Saved {}", OutPng.string());
		}
	}
	KRS_LOG(Info, "[VerifyShot] Completed {} verification screenshots", Saved);
	PostQuitMessage(0);
}

void APhotoPuzzlePlayerController::CreateHeldPhotoCard()
{
	HeldPhotoRoot = Cast<USceneComponent>(AddComponent(USceneComponent::StaticClass(), NAME_None));
	HeldPhotoFrameMesh = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None));
	HeldPhotoFrameMesh->SetupAttachment(HeldPhotoRoot);
	HeldPhotoFrameMesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Cube"));
	HeldPhotoFrameMesh->SetCollisionProfileName(FName("NoCollision"));
	HeldPhotoFrameMesh->SetCastShadow(false);
	HeldPhotoFrameMesh->bFirstPersonOnly = true;
	HeldPhotoFrameMesh->SetVisibility(false);
	if (UMaterial* PaperMat = MakePhotoMaterial(FVector4(0.95f, 0.94f, 0.90f, 1.0f), EMaterialBlendMode::Opaque))
		HeldPhotoFrameMesh->SetMaterial(0, PaperMat);

	HeldPhotoPictureMesh = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None));
	HeldPhotoPictureMesh->SetupAttachment(HeldPhotoRoot);
	HeldPhotoPictureMesh->SetStaticMesh(UAssetManager::GetAssetByPath<UStaticMesh>("Plane"));
	HeldPhotoPictureMesh->SetCollisionProfileName(FName("NoCollision"));
	HeldPhotoPictureMesh->SetCastShadow(false);
	HeldPhotoPictureMesh->bFirstPersonOnly = true;
	HeldPhotoPictureMesh->SetVisibility(false);

	if (const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial"))
	{
		HeldPhotoPictureMaterial = UMaterial::CreateInstance(Base);
		HeldPhotoPictureMaterial->BaseColor = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
		HeldPhotoPictureMaterial->BlendMode = EMaterialBlendMode::Opaque;
		HeldPhotoPictureMaterial->ShadingModel = EMaterialShadingModel::Unlit;
		HeldPhotoPictureMaterial->bTwoSided = true;
		HeldPhotoPictureMaterial->SyncLegacyStates();
		HeldPhotoPictureMesh->SetMaterial(0, HeldPhotoPictureMaterial);
	}

	UpdateHeldPhotoVisual(nullptr, HeldPhotoAspect);
}

void APhotoPuzzlePlayerController::UpdateHeldPhotoVisual(UTexture2D* Texture, float Aspect)
{
	HeldPhotoAspect = std::clamp(Aspect, 0.6f, 2.2f);
	constexpr float PhotoWidth = 15.0f;
	const float PhotoHeight = PhotoWidth / HeldPhotoAspect;
	constexpr float SideBorder = 1.4f;
	constexpr float TopBorder = 1.4f;
	constexpr float BottomBorder = 3.6f;

	if (HeldPhotoFrameMesh)
	{
		const float FrameWidth = PhotoWidth + SideBorder * 2.0f;
		const float FrameHeight = PhotoHeight + TopBorder + BottomBorder;
		HeldPhotoFrameMesh->SetRelativeLocation(FVector(0.0f, 0.0f, (TopBorder - BottomBorder) * 0.5f));
		HeldPhotoFrameMesh->SetRelativeScale3D(FVector(0.008f, FrameWidth / 100.0f, FrameHeight / 100.0f));
	}
	if (HeldPhotoPictureMesh)
	{
		HeldPhotoPictureMesh->SetTransform(FTransform(
			MakePlaneFacingCameraQuat(),
			FVector(-0.55f, 0.0f, 0.0f),
			FVector(PhotoWidth / 100.0f, PhotoHeight / 100.0f, 1.0f)));
	}
	if (HeldPhotoPictureMaterial)
	{
		HeldPhotoPictureMaterial->SetBaseColorTexture(Texture);
		HeldPhotoPictureMaterial->bInverseToneMap = (CapturedTexture != nullptr && Texture == CapturedTexture.get());
		HeldPhotoPictureMaterial->SyncLegacyStates();
	}
}

// 월드에서 줍는 인스턴트 카메라 에셋으로 손에 드는 프롭을 만든다.
void APhotoPuzzlePlayerController::CreateHeldCameraProp()
{
	UStaticMesh* Mesh = UAssetManager::GetAssetByPath<UStaticMesh>("Models/InstantCamera/InstantCamera_Static.fbx.bin");
	if (!Mesh)
		return;

	HeldCameraMesh = Cast<UStaticMeshComponent>(AddComponent(UStaticMeshComponent::StaticClass(), NAME_None));
	HeldCameraMesh->SetStaticMesh(Mesh);
	HeldCameraMesh->SetCollisionProfileName(FName("NoCollision"));
	HeldCameraMesh->SetCastShadow(false);
	HeldCameraMesh->bFirstPersonOnly = true;
	HeldCameraMesh->SetVisibility(false);
	const FBox Bounds = HeldCameraMesh->CalcLocalBounds();
	const FVector Size = Bounds.Max - Bounds.Min;
	HeldCameraMeshCenter = (Bounds.Min + Bounds.Max) * 0.5f;
	HeldCameraMeshScale = 20.0f / std::max({Size.X, Size.Y, Size.Z, 1.0f});
}

// 사진 카드와 카메라 프롭의 들기·내리기·조준·셔터 동작을 갱신한다.
void APhotoPuzzlePlayerController::UpdateHeldProps(APhotoPuzzleCharacter* Character, float DeltaTime)
{
	const float Step = DeltaTime / 0.20f;
	const bool bLiftCard = IsPhotoHeld() && !IsPhotoAiming();
	HeldPhotoLiftAlpha = Character ? std::clamp(HeldPhotoLiftAlpha + (bLiftCard ? Step : -Step), 0.0f, 1.0f) : 0.0f;
	HeldCameraLiftAlpha = Character ? std::clamp(HeldCameraLiftAlpha + (IsInCameraMode() ? Step : -Step), 0.0f, 1.0f) : 0.0f;
	CameraAimAlpha = Character ? std::clamp(CameraAimAlpha + (bCameraAiming ? Step : -Step), 0.0f, 1.0f) : 0.0f;
	HeldCameraKickAlpha = Character ? std::max(0.0f, HeldCameraKickAlpha - DeltaTime / 0.18f) : 0.0f;

	// 조준이 진행되면 손의 3D 카드에서 화면의 사진 프리뷰로 넘긴다.
	const bool bShowCard = Character && HeldPhotoLiftAlpha > 0.0f && AimBlendAlpha < PhotoAimHandoff;
	const bool bShowCamera = Character && HeldCameraLiftAlpha > 0.0f && CameraAimAlpha < 0.70f;
	if (HeldPhotoFrameMesh)
		HeldPhotoFrameMesh->SetVisibility(bShowCard);
	if (HeldPhotoPictureMesh)
		HeldPhotoPictureMesh->SetVisibility(bShowCard);
	if (HeldCameraMesh)
		HeldCameraMesh->SetVisibility(bShowCamera);
	if (!bShowCard && (!HeldCameraMesh || !bShowCamera))
		return;

	FMinimalViewInfo View;
	Character->CalcCamera(0.0f, View);
	if (bShowCard)
		UpdateHeldPhotoTransform(View);
	if (HeldCameraMesh && bShowCamera)
	{
		const float Lift = HeldCameraLiftAlpha * HeldCameraLiftAlpha * (3.0f - 2.0f * HeldCameraLiftAlpha);
		const float Kick = HeldCameraKickAlpha * HeldCameraKickAlpha;
		const float Aim = CameraAimAlpha * CameraAimAlpha * (3.0f - 2.0f * CameraAimAlpha);
		const FQuat CameraRotation = View.Rotation.Quaternion();
		const FQuat HandRotation = CameraRotation * FRotator(7.0f * (1.0f - Aim) - 22.0f * (1.0f - Lift) - 8.0f * Kick,
			-12.0f * (1.0f - Aim), -6.0f * (1.0f - Aim) - 12.0f * (1.0f - Lift)).Quaternion();
		const FVector Center = View.Location + CameraRotation.GetForwardVector() * (36.0f - 20.0f * Aim - 4.0f * Kick) +
			CameraRotation.GetRightVector() * (22.0f * (1.0f - Aim)) +
			CameraRotation.GetUpVector() * (-15.0f + 13.0f * Aim - 25.0f * (1.0f - Lift));
		const FVector Origin = Center - HandRotation.RotateVector(HeldCameraMeshCenter * HeldCameraMeshScale);
		HeldCameraMesh->SetTransform(FTransform(HandRotation, Origin, FVector(HeldCameraMeshScale)));
	}
}

// 시점 기준의 손 위치에 3D 사진 카드를 보간해 배치한다.
void APhotoPuzzlePlayerController::UpdateHeldPhotoTransform(const FMinimalViewInfo& View)
{
	if (!HeldPhotoRoot)
		return;

	const FQuat CamQuat = View.Rotation.Quaternion();
	const FVector Forward = CamQuat.GetForwardVector();
	const FVector Right = CamQuat.GetRightVector();
	const FVector Up = CamQuat.GetUpVector();

	// 그냥 들고 있을 때(Ready)는 우하단 손 위치에 폴라로이드 카드를 표시한다
	const float SwitchDip = std::sin(HeldPhotoSwitchAlpha * 3.14159265f);
	const float LiftAlpha = HeldPhotoLiftAlpha * std::clamp(1.0f - AimBlendAlpha / PhotoAimHandoff, 0.0f, 1.0f);
	const float Lift = LiftAlpha * LiftAlpha * (3.0f - 2.0f * LiftAlpha);
	const float Lower = 1.0f - Lift;
	const FVector Location = View.Location + Forward * 36.0f + Right * (11.5f + 3.0f * SwitchDip) +
		Up * (-9.5f - 12.0f * SwitchDip - 26.0f * Lower);
	const FQuat HandTilt = FRotator(6.0f - 24.0f * Lower, -12.0f, -4.0f - 10.0f * SwitchDip).Quaternion();
	HeldPhotoRoot->SetTransform(FTransform(CamQuat * HandTilt, Location, FVector(1.0f, 1.0f, 1.0f)));
}

void APhotoPuzzlePlayerController::ApplyLoadedPhotoAsset(const FPhotoAssetData& Asset, const FString& AssetPath)
{
	// .kphoto 에셋을 인벤토리 사진 한 장으로 만든다
	FHeldPhotoSlot Slot;
	Slot.Pieces = Asset.Pieces;
	Slot.CapturedActors = Asset.CapturedActors;
	Slot.Volume = Asset.VolumeInPhoto;
	Slot.PhotoToClip = Asset.PhotoToClip;
	Slot.FrozenLight = Asset.FrozenLight;
	Slot.RequiredPlacementRoll = Asset.RequiredPlacementRoll;
	PhotoLightingCapture::UploadBakedShadow(Slot.FrozenLight);
	Slot.PhotoAssetPath = PhotoAsset::NormalizeAssetPath(AssetPath);

	UTexture2D* ThumbTex = Asset.ThumbnailPath.empty()
		? nullptr
		: UAssetManager::Get().LoadTexture(Asset.ThumbnailPath, false);
	Slot.Texture = MakeNonOwningTexturePtr(ThumbTex);

	if (Asset.bIncludeBackdrop)
	{
		Slot.BackdropMesh = Asset.BackdropMesh;
		UTexture2D* BgTex = Asset.BackdropTexturePath.empty()
			? nullptr
			: UAssetManager::Get().LoadTexture(Asset.BackdropTexturePath, false);
		Slot.BackdropTexture = BgTex ? MakeNonOwningTexturePtr(BgTex) : Slot.Texture;
	}

	Slot.Aspect = std::clamp(Asset.Aspect, 0.25f, 4.0f);
	const float ThumbW = 300.0f * std::min(1.0f, Slot.Aspect);
	Slot.ThumbnailSize = FVector2(ThumbW, ThumbW / Slot.Aspect);
	AddPhotoToInventory(std::move(Slot));
}

void APhotoPuzzlePlayerController::SetPhotoHeld(bool bInHeld)
{
	const bool bPickingUpPhoto = bInHeld && !IsPhotoHeld();
	PhotoGameplayState::FPhotoStateSnapshot State = BuildGameplayStateSnapshot();
	const bool bShouldRebuild = PhotoGameplayState::ApplySetPhotoHeld(State, bInHeld);
	ApplyGameplayStateSnapshot(State);
	if (bPickingUpPhoto && IsPhotoHeld())
		PhotoAudio::PlayOneShot(GetWorld(), PhotoAudio::EEvent::PhotoLift);
	if (bShouldRebuild)
		RebuildPreviews();
}

void APhotoPuzzlePlayerController::StandUpFromChair()
{
	if (!SeatedChair.IsValid())
		return;
	SeatedChair.Reset();
	SetIgnoreMoveInput(false);
	if (auto* Char = Cast<APhotoPuzzleCharacter>(GetPawn()); Char && Char->CapsuleComponent)
	{
		Char->CapsuleComponent->SetWorldLocationAndRotation(
			PreSitLocation, FRotator(0.0f, PreSitRotation.Yaw, 0.0f), false);
		ControlRotation = PreSitRotation;
	}
}

void APhotoPuzzlePlayerController::ClearInteractionFocus()
{
	UnavailableInteractableStatus = nullptr;
	if (FocusedInteractable.IsValid())
		FocusedInteractable->SetHighlighted(false);
	FocusedInteractable.Reset();
}

void APhotoPuzzlePlayerController::UpdateInteractionFocus(APhotoPuzzleCharacter& Character)
{
	UnavailableInteractableStatus = nullptr;
	// 월드 아이템이나 카메라를 들고 있을 때는 상호작용 하이라이트를 끈다.
	if (HeldState == EHeldObjectState::Item || IsInCameraMode())
	{
		ClearInteractionFocus();
		return;
	}

	UWorld* World = GetWorld();
	if (!World)
	{
		ClearInteractionFocus();
		return;
	}

	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);
	const FVector Start = View.Location;
	const FVector End = Start + View.Rotation.Quaternion().GetForwardVector() * InteractTraceDistance;

	FCollisionQueryParams Params(&Character);
	if (HeldActor.IsValid())
		Params.AddIgnoredActor(HeldActor.Get());

	FHitResult Hit;
	UInteractableComponent* NextFocus = nullptr;
	const bool bLineHit = World->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params);
	if (bLineHit)
	{
		if (AActor* HitActor = Hit.GetActor())
		{
			if (UInteractableComponent* Interactable = PhotoInteraction::Find(HitActor);
				Interactable && !Interactable->IsHeld() &&
				Hit.Distance <= Interactable->MaxInteractDistance)
			{
				if (Interactable->bInteractable)
					NextFocus = Interactable;
				else if (const auto* Stand = Cast<AFixedCameraStandActor>(HitActor); Stand && !Stand->CanShoot())
					UnavailableInteractableStatus = "고정 카메라에 필름이 없습니다.";
				else if (const auto* Copier = Cast<APhotoCopierActor>(HitActor); Copier && !Copier->CanCopy())
					UnavailableInteractableStatus = "복사 가능 횟수를 모두 사용했습니다.";
			}
		}
	}

	// 이젤·탁자 등 BlockAll 프롭 위/겹침 상태의 얇은 APhotoPickupActor가 가려질 때 시선 근접 폴백 허용
	if (!NextFocus)
	{
		const FVector Dir = View.Rotation.Quaternion().GetForwardVector();
		constexpr float PickupAimRadius = 42.0f;
		constexpr float OverlapGraceDistance = 130.0f;
		float BestScore = FLT_MAX;
		for (ULevel* Level : World->GetLevels())
		{
			if (!Level)
				continue;
			for (AActor* Actor : Level->GetActors())
			{
				auto* Pickup = Cast<APhotoPickupActor>(Actor);
				if (!Pickup || World->IsPendingDestroy(Pickup) || Pickup->IsPickedUp())
					continue;
				UInteractableComponent* Inter = Pickup->GetInteractable();
				if (!Inter || !Inter->bInteractable || Inter->IsHeld())
					continue;
				const FVector ToPickup = Pickup->GetActorLocation() - Start;
				const float Along = FVector::Dot(ToPickup, Dir);
				if (Along <= 0.0f || Along > Inter->MaxInteractDistance)
					continue;
				if (bLineHit && Hit.Distance + OverlapGraceDistance < Along)
					continue;
				const float PerpDist = (ToPickup - Dir * Along).Size();
				if (PerpDist <= PickupAimRadius && PerpDist < BestScore)
				{
					BestScore = PerpDist;
					NextFocus = Inter;
				}
			}
		}
	}

	if (FocusedInteractable.Get() != NextFocus)
	{
		if (FocusedInteractable.IsValid())
			FocusedInteractable->SetHighlighted(false);
		FocusedInteractable = NextFocus;
		if (FocusedInteractable.IsValid())
			FocusedInteractable->SetHighlighted(true);
	}
}

void APhotoPuzzlePlayerController::TryPickUp(APhotoPuzzleCharacter& Character, AActor& Target, UInteractableComponent& Interactable)
{
	if (Interactable.Kind == EInteractableKind::Holdable)
	{
		if (IsPhotoHeld())
			SetPhotoHeld(false);
		ClearInteractionFocus();

		Interactable.BeginHold();
		HeldActor = &Target;
		HeldState = EHeldObjectState::Item;
		bSnapHeldItem = false;
		if (Cast<APhotoPuzzleBattery>(&Target))
			PhotoAudio::PlayOneShot(GetWorld(), PhotoAudio::EEvent::BatteryPickUp);
		KRS_LOG(Info, "[PhotoPuzzle] Picked up item: {}", Interactable.DisplayName);
		return;
	}

	if (Interactable.Kind == EInteractableKind::Generic)
	{
		if (auto* Exit = Cast<APhotoPuzzleExit>(&Target))
		{
			ClearInteractionFocus();
			Exit->TriggerExit();
			return;
		}
		if (auto* Copier = Cast<APhotoCopierActor>(&Target))
		{
			if (!Copier->CanCopy())
			{
				CaptureStatus = "복사 가능 횟수를 모두 사용했습니다.";
				return;
			}
			if (ActivePhotoIndex < 0 || ActivePhotoIndex >= PhotoInventory.Num())
			{
				CaptureStatus = "복사할 사진을 먼저 주우세요.";
				return;
			}
			const int32 PrevCopies = Copier->GetRemainingCopies();
			PushPhotoEvent({}, {}, nullptr, nullptr, nullptr, EPhotoRewindAction::None, {}, Copier, PrevCopies);
			Copier->ConsumeCopy();
			FHeldPhotoSlot Copy = PhotoInventory[ActivePhotoIndex];
			Copy.Title = Copy.Title.empty() ? "Copied Photo" : (Copy.Title + " (Copy)");
			AddPhotoToInventory(std::move(Copy));
			PhotoAudio::PlayOneShotAtLocation(GetWorld(), Target.GetActorLocation(), PhotoAudio::EEvent::Copier);
			CaptureStatus = "사진을 복사했습니다. (" + std::to_string(Copier->GetRemainingCopies()) + "장 남음)";
			KRS_LOG(Info, "[PhotoPuzzle] Copied photo via {} (remaining {})", Copier->GetName(), Copier->GetRemainingCopies());
			return;
		}
		if (auto* Stand = Cast<AFixedCameraStandActor>(&Target))
		{
			if (!Stand->CanShoot())
			{
				CaptureStatus = "고정 카메라에 필름이 없습니다.";
				return;
			}
			UWorld* CurrentWorld = GetWorld();
			if (!CurrentWorld)
				return;
			FVector LensLoc;
			FRotator LensRot;
			Stand->GetCaptureView(LensLoc, LensRot);
			FHeldPhotoSlot Shot;
			TArray<TWeakObjectPtr<AActor>> BlockedActors;
			FString CaptureErrorStatus;
			if (!CaptureOffscreenPhotoSlot(*CurrentWorld, LensLoc, LensRot, Stand->CaptureFOV, Stand->CaptureMaxDepth,
				ActiveCameraFilter, "Fixed Camera Photo", Shot, &BlockedActors, &CaptureErrorStatus))
			{
				CaptureStatus = CaptureErrorStatus.empty() ? "고정 카메라 촬영에 실패했습니다." : CaptureErrorStatus;
				return;
			}
			const int32 PrevShots = Stand->GetRemainingShots();
			PushPhotoEvent({}, {}, nullptr, nullptr, CaptureRewindMarker("FixedCapture", &Character),
				EPhotoRewindAction::Capture, {}, Stand, PrevShots);
			Stand->ConsumeShot();
			AddPhotoToInventory(std::move(Shot));
			PhotoAudio::PlayOneShotAtLocation(CurrentWorld, LensLoc, PhotoAudio::EEvent::Shutter);
			if (PhotoFrame)
				PhotoFrame->TriggerShutter();
			for (const TWeakObjectPtr<AActor>& BlockedPtr : BlockedActors)
				if (AActor* Blocked = BlockedPtr.Get(); Blocked && !CurrentWorld->IsPendingDestroy(Blocked))
					PhotoProtection::TriggerBlockedEffect(Blocked);
			CaptureStatus = "고정 카메라로 촬영했습니다. (" + std::to_string(Stand->GetRemainingShots()) + "장 남음)";
			KRS_LOG(Info, "[PhotoPuzzle] Fixed camera capture ({} pieces, {} actors, {} left)",
				PhotoPieces.Num(), PhotoCapturedActors.Num(), Stand->GetRemainingShots());
			return;
		}
		if (auto* CamPickup = Cast<AInstantCameraPickupActor>(&Target))
		{
			if (CamPickup->IsPickedUp())
				return;
			ClearInteractionFocus();
			PushPhotoEvent({}, {}, nullptr, nullptr, nullptr, EPhotoRewindAction::None, {}, CamPickup, 0);
			CamPickup->SetPickedUp(true);
			bInstantCameraUnlocked = true;
			RemainingFilm = CamPickup->GrantFilmCount;
			SetCameraMode(true);
			CaptureStatus = "인스턴트 카메라를 얻었습니다.";
			KRS_LOG(Info, "[PhotoPuzzle] Picked up Instant Camera (film={})", RemainingFilm);
			return;
		}
		if (auto* FilterMachine = Cast<AFilterMachineActor>(&Target))
		{
			const int32 NextIdx = (static_cast<int32>(ActiveCameraFilter) + 1) % 5;
			ActiveCameraFilter = static_cast<EMaterialRenderStyle>(NextIdx);
			FilterMachine->SetDisplayedFilter(ActiveCameraFilter);
			PhotoAudio::PlayOneShot(GetWorld(), PhotoAudio::EEvent::FilterSwitch);
			const char* FilterLabel = GetPhotoFilterLabel(ActiveCameraFilter);
			CaptureStatus = FString("사진 필터 ") + FilterLabel;
			KRS_LOG(Info, "[PhotoPuzzle] Switched camera filter to {}", FilterLabel);
			return;
		}
		if (auto* Gramo = Cast<AGramophoneActor>(&Target))
		{
			StartSubtitleSequence(Gramo->SpeakerName, Gramo->DialogueLines);
			PhotoAudio::PlayOneShotAtLocation(GetWorld(), Target.GetActorLocation(), PhotoAudio::EEvent::Gramophone);
			CaptureStatus = "축음기 재생 중";
			return;
		}
		if (auto* InspectProp = Cast<AInspectablePropActor>(&Target))
		{
			PhotoAudio::PlayOneShotAtLocation(GetWorld(), Target.GetActorLocation(),
				InspectProp->bPlayRadioStatic ? PhotoAudio::EEvent::RadioStatic : PhotoAudio::EEvent::PropInteract);
			if (!InspectProp->DialogueLines.IsEmpty())
				StartSubtitleSequence(InspectProp->SpeakerName, InspectProp->DialogueLines);
			return;
		}
		if (auto* Chair = Cast<ASeatChairActor>(&Target))
		{
			if (Character.CapsuleComponent)
			{
				ClearInteractionFocus();
				PreSitLocation = Character.CapsuleComponent->GetWorldLocation();
				PreSitRotation = ControlRotation;
				SeatedChair = Chair;
				SetIgnoreMoveInput(true);
				if (Character.CharacterMovementComponent)
					Character.CharacterMovementComponent->StopMovementImmediately();
				const FRotator SeatRot = Chair->GetSeatedViewRotation();
				Character.CapsuleComponent->SetWorldLocationAndRotation(
					Chair->GetSeatedPawnLocation(), FRotator(0.0f, SeatRot.Yaw, 0.0f), false);
				ControlRotation = SeatRot;
				PhotoAudio::PlayOneShotAtLocation(GetWorld(), Target.GetActorLocation(), PhotoAudio::EEvent::PropInteract);
				if (!Chair->bSitDialoguePlayed && !Chair->SitDialogueLines.IsEmpty())
				{
					Chair->bSitDialoguePlayed = true;
					StartSubtitleSequence(Chair->SpeakerName, Chair->SitDialogueLines);
				}
			}
			return;
		}
		return;
	}

	if (Interactable.Kind == EInteractableKind::PhotoPickup)
	{
		auto* Pickup = Cast<APhotoPickupActor>(&Target);
		if (!Pickup || Pickup->IsPickedUp())
			return;

		if (!Pickup->PhotoAssetPath.empty())
		{
			FPhotoAssetData LoadedAsset;
			FString LoadError;
			if (PhotoAsset::LoadFromFile(Pickup->PhotoAssetPath, LoadedAsset, &LoadError))
			{
				for (const FPhotoCapturedActor& Actor : LoadedAsset.CapturedActors)
				{
					if (Actor.Kind != ECapturedActorKind::StaticMesh || UAssetManager::GetAssetByPath<UStaticMesh>(Actor.MeshPath))
						continue;
					LoadError = "Failed to resolve captured actor MeshPath: " + Actor.MeshPath;
					break;
				}
			}
			else if (LoadError.empty())
				LoadError = "Could not load .kphoto";
			if (!LoadError.empty())
			{
				CaptureStatus = "사진을 불러오지 못했습니다.";
				KRS_LOG(Warning, "[PhotoPuzzle] Failed to load photo asset '{}': {}",
					Pickup->PhotoAssetPath, LoadError);
				return;
			}

			ClearInteractionFocus();
			PushPhotoEvent({}, {}, Pickup);
			Pickup->SetPickedUp(true);
			ApplyLoadedPhotoAsset(LoadedAsset, Pickup->PhotoAssetPath);
			PhotoInventory.Last().Title = Pickup->PhotoTitle;
			CaptureStatus = "사진을 주웠습니다.";
			KRS_LOG(Info, "[PhotoPuzzle] Picked up photo: {} ({})", Pickup->PhotoTitle, Pickup->PhotoAssetPath);
			return;
		}

		if (Pickup->bCaptureFromScene && !Pickup->HasCapturedPhotoData())
			Pickup->CaptureFromWorld();
		if (const auto& Data = Pickup->GetPreCapturedPhoto())
		{
			ClearInteractionFocus();
			PushPhotoEvent({}, {}, Pickup);
			Pickup->SetPickedUp(true);
			FHeldPhotoSlot Slot = Data->Slot;
			Slot.SourceCapture = Data;
			AddPhotoToInventory(std::move(Slot));
			CaptureStatus = "사진을 주웠습니다.";
			KRS_LOG(Info, "[PhotoPuzzle] Picked up photo: {} ({} pieces, {} actors, inv={})",
				Pickup->PhotoTitle, PhotoPieces.Num(), PhotoCapturedActors.Num(), PhotoInventory.Num());
			return;
		}

		CaptureStatus = Pickup->bCaptureFromScene ? "사진 촬영에 실패했습니다." : "사진을 불러오지 못했습니다.";
		KRS_LOG(Warning, "[PhotoPuzzle] No photo data for pickup '{}'", Pickup->PhotoTitle);
	}
}

void APhotoPuzzlePlayerController::UpdateHeldItem(APhotoPuzzleCharacter& Character, float DeltaTime)
{
	AActor* Item = HeldActor.Get();
	if (!Item || !GetWorld() || GetWorld()->IsPendingDestroy(Item))
	{
		HeldActor.Reset();
		if (HeldState == EHeldObjectState::Item)
			HeldState = EHeldObjectState::None;
		return;
	}

	UInteractableComponent* Interactable = PhotoInteraction::Find(Item);
	USceneComponent* Root = Item->GetRootComponent();
	if (!Interactable || !Root)
		return;

	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);
	const FQuat CamQuat = View.Rotation.Quaternion();
	const FVector Forward = CamQuat.GetForwardVector();
	const FVector Right = CamQuat.GetRightVector();
	const FVector Up = CamQuat.GetUpVector();

	const FVector DesiredPos = View.Location + Forward * Interactable->HoldOffset.X +
		Right * Interactable->HoldOffset.Y + Up * Interactable->HoldOffset.Z;
	const FRotator TargetRot(
		Interactable->HoldRotation.Pitch,
		View.Rotation.Yaw + Interactable->HoldRotation.Yaw,
		Interactable->HoldRotation.Roll);
	const FQuat TargetQuat = TargetRot.Quaternion();

	// 벽에 가까이 붙었을 때 들고 있는 배터리가 벽을 뚫지 않도록 스윕으로 앞쪽으로 당긴다
	FVector SafePos = DesiredPos;
	const FVector HalfExtent = GetActorHalfExtent(*Item);
	FCollisionQueryParams Params(&Character);
	Params.AddIgnoredActor(Item);
	FHitResult SweepHit;
	if (GetWorld()->SweepSingleByChannel(SweepHit, View.Location, DesiredPos, TargetQuat, ECC_WorldStatic,
		FCollisionShape::MakeBox(HalfExtent * 0.9f), Params) && SweepHit.bBlockingHit)
	{
		const float PullBack = std::max(0.0f, SweepHit.Time - 0.05f);
		SafePos = View.Location + (DesiredPos - View.Location) * PullBack;
	}

	const float Dt = std::clamp(DeltaTime, 0.0f, 0.1f);
	const float Alpha = bSnapHeldItem ? 1.0f : (1.0f - std::exp(-HeldItemLerpSpeed * Dt));
	bSnapHeldItem = false;

	const FVector CurrentPos = Root->GetWorldLocation();
	const FVector NextPos = CurrentPos + (SafePos - CurrentPos) * Alpha;
	Root->SetWorldLocationAndRotation(NextPos, TargetRot, false);
}

void APhotoPuzzlePlayerController::DropHeldItem(APhotoPuzzleCharacter& Character)
{
	AActor* Item = HeldActor.Get();
	if (!Item)
	{
		HeldState = EHeldObjectState::None;
		return;
	}

	UInteractableComponent* Interactable = PhotoInteraction::Find(Item);
	if (!Interactable)
	{
		HeldActor.Reset();
		HeldState = EHeldObjectState::None;
		return;
	}

	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);
	const FQuat CamQuat = View.Rotation.Quaternion();
	const FVector Forward = CamQuat.GetForwardVector();
	const FVector Up = CamQuat.GetUpVector();
	const FRotator DropRot(0.0f, View.Rotation.Yaw + Interactable->HoldRotation.Yaw, 0.0f);
	const FQuat DropQuat = DropRot.Quaternion();

	const FVector IdealDrop = View.Location + Forward * HeldItemDropDistance + Up * -12.0f;
	const FVector HalfExtent = GetActorHalfExtent(*Item);
	FCollisionQueryParams Params(&Character);
	Params.AddIgnoredActor(Item);

	FVector DropPos = IdealDrop;
	FHitResult SweepHit;
	if (GetWorld()->SweepSingleByChannel(SweepHit, View.Location, IdealDrop, DropQuat, ECC_WorldStatic,
		FCollisionShape::MakeBox(HalfExtent + FVector(2.0f, 2.0f, 2.0f)), Params) && SweepHit.bBlockingHit)
	{
		DropPos = SweepHit.bStartPenetrating
			? (View.Location + Forward * 45.0f)
			: (SweepHit.Location + SweepHit.ImpactNormal * 3.0f);
	}

	Interactable->EndHold(FTransform(DropQuat, DropPos, Item->GetActorScale3D()));
	if (Cast<APhotoPuzzleBattery>(Item))
		PhotoAudio::PlayOneShotAtLocation(GetWorld(), DropPos, PhotoAudio::EEvent::BatteryDrop);
	KRS_LOG(Info, "[PhotoPuzzle] Dropped item: {}", Interactable->DisplayName);
	HeldActor.Reset();
	AligningPerspective.Reset();
	PerspectiveInputCooldown = 0.0f;
	bPerspectiveLookInputThisFrame = false;
	HeldState = EHeldObjectState::None;
}

// 카메라를 들거나 내리며 사진과 촬영 요청의 상태를 정리한다.
void APhotoPuzzlePlayerController::SetCameraMode(bool bActive)
{
	if (bActive && !bInstantCameraUnlocked)
	{
		CaptureStatus = "인스턴트 카메라를 먼저 획득하세요.";
		return;
	}

	PhotoGameplayState::FPhotoStateSnapshot State = BuildGameplayStateSnapshot();
	if (!PhotoGameplayState::ApplySetCameraMode(State, bActive))
		return;
	if (bActive)
	{
		ClearInteractionFocus();
		MarkKeyHintLearned(KeyHint_RaiseCamera);
	}
	else
		CancelPendingPhotoCapture();

	ApplyGameplayStateSnapshot(State);
}

// 일시정지와 리와인드가 같은 경로에서 사진 입력과 진행 표시를 정리한다.
void APhotoPuzzlePlayerController::ResetPhotoInput()
{
	PhotoGameplayState::FPhotoStateSnapshot State = BuildGameplayStateSnapshot();
	if (State.bCapturePending || IsInCameraMode())
		CancelPendingPhotoCapture();
	PhotoGameplayState::ApplyResetPhotoInput(State);
	ApplyGameplayStateSnapshot(State);
	if (PhotoFrame)
		PhotoFrame->ViewfinderAlpha = 0.0f;
	if (InventoryWidget)
		InventoryWidget->RenderOpacity = 1.0f;
	if (PhotoImage)
		PhotoImage->SetPlacementVisual(AimBlendAlpha, PhotoRollAngle, 0.0f);
	ClearPlacementFeedback();
	UpdateHeldProps(nullptr, 0.0f);
}

// 촬영 가능한 상태에서 다음 렌더 프레임에 사진 촬영을 요청한다.
void APhotoPuzzlePlayerController::TryCapturePhoto(APhotoPuzzleCharacter& Character)
{
	auto* CameraManager = GetCameraManager();
	if (!CameraManager || CameraManager->GetViewTarget().Target.Get() != &Character || CameraManager->IsBlending())
		return;

	if (!PhotoModifier.IsValid())
	{
		auto* Modifier = NewObject<UCameraModifier_Photo>(CameraManager);
		CameraManager->AddCameraModifier(Modifier);
		PhotoModifier = Modifier;
	}

	CaptureStatus.clear();
	bCapturePending = true;
	const float Aspect = PhotoFrame ? PhotoFrame->FilmAspect : FPhotoCameraState::FilmAspect;
	PhotoModifier->RequestPuzzleCapture(Aspect, [this](UTexture2D* Texture, const FSceneView& View, const FPhotoFrame& Frame) {
		OnPhotoCaptured(Texture, View, Frame);
	});
}

// 렌더 요청과 아직 인벤토리에 반영되지 않은 촬영 결과를 취소한다.
void APhotoPuzzlePlayerController::CancelPendingPhotoCapture()
{
	if (PhotoModifier.IsValid())
		PhotoModifier->CancelCapture();
	if (PendingCapture)
	{
		FSlicingEventRecord DiscardedEvent;
		FSlicingStats::ConsumePendingCaptureEvent(DiscardedEvent);
		PendingCapture.reset();
	}
	bCapturePending = false;
}

// 진행 중인 사진 배치 홀드와 화면에 전달된 진행률을 초기화한다.
void APhotoPuzzlePlayerController::CancelPlacementHold()
{
	bPlaceHolding = false;
	PlaceHoldTime = 0.0f;
	if (PhotoImage)
		PhotoImage->SetPlacementVisual(AimBlendAlpha, PhotoRollAngle, 0.0f);
}

// 사진 프레임의 배치 완료 효과를 초기화한다.
void APhotoPuzzlePlayerController::ClearPlacementFeedback()
{
	if (PhotoFrame)
		PhotoFrame->ClearPlacementSnap();
}

void APhotoPuzzlePlayerController::OnPhotoCaptured(UTexture2D* Texture, const FSceneView& View, const FPhotoFrame& Frame)
{
	bCapturePending = false;
	TSharedPtr<UTexture2D> NewTexture(Texture);
	if (!NewTexture)
	{
		CaptureStatus = "사진 촬영에 실패했습니다.";
		return;
	}

	const float FarDepth = std::min(CaptureMaxDepth, View.FarClip);
	if (Frame.Width == 0 || Frame.Height == 0 || View.ViewRect.Width <= 0.0f || View.ViewRect.Height <= 0.0f ||
		!std::isfinite(FarDepth) || FarDepth <= View.NearClip)
	{
		CaptureStatus = "촬영 범위를 계산하지 못했습니다.";
		return;
	}

	FSlicingEventRecord StatsEvent;
	StatsEvent.EventId = FSlicingStats::AllocateEventId();
	StatsEvent.Kind = ESlicingEventKind::Capture;
	StatsEvent.EventStartSeconds = FPlatformTime::Seconds();
	StatsEvent.CaptureCallbackFrame = {true, FSlicingStats::GetCurrentFrameId(), 0.0, false, false};
	auto AbortCapture = [&](const FString& Status, const FString& Asset, const FString& Reason)
	{
		CaptureStatus = Status;
		StatsEvent.bSucceeded = false;
		StatsEvent.FailureSummary = std::format("{}: {}", Asset, Reason);
		StatsEvent.EventElapsedMs = (FPlatformTime::Seconds() - StatsEvent.EventStartSeconds) * 1000.0;
		KRS_LOG(Warning, "[PhotoPuzzle] Capture aborted - asset '{}' failed: {}", Asset, Reason);
		FSlicingStats::RecordEvent(std::move(StatsEvent));
	};

	UWorld& World = *GetWorld();
	auto Capture = std::make_unique<FPendingCapture>();
	const FTransform Anchor = GetPhotoAnchor(View.ViewLocation, View.ViewRotation, PlacementAngleSnap);
	const FMatrix AnchorMatrix = Anchor.GetLocalMatrix();
	const FMatrix WorldToAnchor = AnchorMatrix.Inverse();
	const FMatrix CroppedViewProjection = GetCroppedViewProjection(View, Frame);
	FFrustumPlanes Volume = ExtractFrustumPlanes(CroppedViewProjection);
	const float EyeDepth = FVector::Dot(View.ViewForward, View.ViewLocation);
	Volume.Planes[4] = {View.ViewForward, -EyeDepth - View.NearClip};
	Volume.Planes[5] = {-View.ViewForward, EyeDepth + FarDepth};

	const FNonDestructivePlatformExtractionResult ExtractResult = ExtractCapturedCuttablePiecesInVolume(
		World, Volume, Anchor, WorldToAnchor, View.PhotoFilterStyle,
		Capture->Pieces, Capture->ForegroundActors, &Capture->BlockedActors, &StatsEvent.Targets);
	if (!ExtractResult.bSucceeded)
	{
		AbortCapture(ExtractResult.Status, ExtractResult.FailedAsset, ExtractResult.FailureReason);
		return;
	}

	PhotoCaptureShared::CollectCapturedActorsInVolume(World, Volume, Anchor, View.PhotoFilterStyle, Capture->CapturedActors, &Capture->ForegroundActors);

	// The render callback snapshots the intact scene. Finalize capture on the next world tick.
	Capture->Texture = std::move(NewTexture);
	Capture->CaptureView = View;
	Capture->CaptureFrame = Frame;
	Capture->PhotoVolume = PhotoAsset::ToLocalVolume(Volume, AnchorMatrix);
	Capture->PhotoToClip = AnchorMatrix * CroppedViewProjection;
	const FVector LocalForward = WorldToAnchor.TransformVector(View.ViewForward).GetSafeNormal();
	// 배경판을 8000~9000 거리(원경 타워 12000~15000보다 앞, 플레이 공간보다 충분히 뒤)에 배치한다
	const float BackdropDepth = std::min(std::max(FarDepth * 4.5f, 8000.0f), View.FarClip * 0.5f);
	Capture->BackdropMesh = PhotoAsset::BuildBackdropMeshData(Capture->PhotoToClip, LocalForward, BackdropDepth);
	Capture->FrozenLight = PhotoLightingCapture::Capture(World, AnchorMatrix, Volume);
	Capture->Width = Frame.Width;
	Capture->Height = Frame.Height;
	FSlicingStats::SetPendingCaptureEvent(std::move(StatsEvent));
	PendingCapture = std::move(Capture);
	bCapturePending = true;
}

void APhotoPuzzlePlayerController::FinishPhotoCapture()
{
	auto Capture = std::move(PendingCapture);
	bCapturePending = false;
	FSlicingEventRecord StatsEvent;
	if (!FSlicingStats::ConsumePendingCaptureEvent(StatsEvent))
	{
		StatsEvent.EventId = FSlicingStats::AllocateEventId();
		StatsEvent.Kind = ESlicingEventKind::Capture;
		StatsEvent.EventStartSeconds = FPlatformTime::Seconds();
	}
	StatsEvent.ApplyFrame = {true, FSlicingStats::GetCurrentFrameId(), 0.0, false, false};
	StatsEvent.EventElapsedMs = (FPlatformTime::Seconds() - StatsEvent.EventStartSeconds) * 1000.0;
	FSlicingStats::RecordEvent(std::move(StatsEvent));
	{
		const FSlicingEventRecord& Logged = FSlicingStats::GetLastEvent();
		KRS_LOG(Info, "[StatSlicing] Capture Event #{} ({} targets): Decomp={:.2f}ms Cut={:.2f}ms Bound={:.2f}ms Buf={:.2f}ms Phys={:.2f}ms Elapsed={:.2f}ms",
			Logged.EventId, Logged.Targets.Num(), Logged.TotalDecomposeMs, Logged.TotalCellCutMs,
			Logged.TotalBoundaryBuildMs, Logged.TotalBufferPrepMs, Logged.TotalPhysicsCookRegMs, Logged.EventElapsedMs);
	}

	UWorld& World = *GetWorld();
	TSharedPtr<UTexture2D> PrimaryTexture = std::move(Capture->Texture);
	TSharedPtr<UTexture2D> CleanBackdrop = PhotoBackdropCapture::CaptureOffscreenBackdrop(
		World, Capture->CaptureView, Capture->CaptureFrame, Capture->ForegroundActors, PrimaryTexture);

	auto BeforeAction = CaptureRewindMarker("Capture", Cast<APhotoPuzzleCharacter>(GetPawn()));
	PushPhotoEvent({}, {}, nullptr, nullptr, std::move(BeforeAction), EPhotoRewindAction::Capture, {});
	if (RemainingFilm > 0)
		--RemainingFilm;

	const float CapturedAspect = Capture->Height > 0
		? static_cast<float>(Capture->Width) / static_cast<float>(Capture->Height)
		: (300.0f / 188.0f);
	const float ThumbW = 300.0f * std::min(1.0f, CapturedAspect);
	const float ThumbH = ThumbW / CapturedAspect;

	FHeldPhotoSlot NewSlot;
	NewSlot.Title = "Captured Photo";
	NewSlot.Pieces = std::move(Capture->Pieces);
	NewSlot.CapturedActors = std::move(Capture->CapturedActors);
	NewSlot.Volume = Capture->PhotoVolume;
	NewSlot.PhotoToClip = Capture->PhotoToClip;
	NewSlot.BackdropMesh = std::move(Capture->BackdropMesh);
	NewSlot.FrozenLight = Capture->FrozenLight;
	NewSlot.Texture = std::move(PrimaryTexture);
	NewSlot.BackdropTexture = CleanBackdrop ? std::move(CleanBackdrop) : NewSlot.Texture;
	NewSlot.Aspect = CapturedAspect;
	NewSlot.FrameHeightOnScreen = Capture->CaptureView.ViewRect.Height > 0.0f
		? std::clamp(static_cast<float>(Capture->CaptureFrame.Height) / Capture->CaptureView.ViewRect.Height, 0.1f, 1.0f)
		: FPhotoCameraState::PuzzleFrameHeightOnScreen;
	NewSlot.ThumbnailSize = FVector2(ThumbW, ThumbH);
	AddPhotoToInventory(std::move(NewSlot), true);

	// 셔터 연출: 촬영 영역에 셔터 커튼을 내렸다가 올린다.
	// 사진은 이미 복사됐으므로 셔터가 찍히지 않는다
	PhotoAudio::PlayOneShot(&World, PhotoAudio::EEvent::Shutter);
	HeldCameraKickAlpha = 1.0f;
	MarkKeyHintLearned(KeyHint_TakePhoto);
	if (PhotoFrame)
		PhotoFrame->TriggerShutter();

	// 촬영 볼륨 안에서 보호된 오브젝트에 보호막 반짝임 이펙트 재생
	for (const TWeakObjectPtr<AActor>& BlockedPtr : Capture->BlockedActors)
		if (AActor* Blocked = BlockedPtr.Get(); Blocked && !World.IsPendingDestroy(Blocked))
			PhotoProtection::TriggerBlockedEffect(Blocked);

	KRS_LOG(Info, "[PhotoPuzzle] Captured {} pieces + {} actors (non-destructive)",
		PhotoPieces.Num(), PhotoCapturedActors.Num());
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
	if (PreviewSafetyColliders)
		PreviewSafetyColliders->Reset();
	PreviewSafetyBoundScene = nullptr;
	PreviewPieceColliderIndices.Reset();
	PreviewCapturedActorColliderIndices.Reset();
	bPreviewSafetyCollidersBuilt = false;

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
		auto& PreviewMesh = PreviewMeshes.Emplace_GetRef(
			MakePhotoMesh(this, Piece.CapturedMesh, Piece.Materials, Piece.CutMaterialSlot));
		Preview->SetStaticMesh(PreviewMesh.get());
		PlacementPreviews.Add(Preview);
	}
}

bool APhotoPuzzlePlayerController::IsPhotoPlacementRollAligned() const
{
	if (!PhotoInventory.IsValidIndex(ActivePhotoIndex))
		return true;
	const std::optional<float>& Required = PhotoInventory[ActivePhotoIndex].RequiredPlacementRoll;
	constexpr float RollTolerance = 7.5f;
	return !Required || std::abs(std::remainder(PhotoRollAngle - *Required, 360.0f)) <= RollTolerance;
}

FTransform APhotoPuzzlePlayerController::GetPlacementPieceWorldTransform(int32 Index) const
{
	if (PlacementPreviews.IsValidIndex(Index) && PlacementPreviews[Index])
		return GetComponentWorldTransform(*PlacementPreviews[Index]);
	const FTransform BoxWorld = PlaceBox(PhotoPieces[Index].BoxInPhoto, PlacementAnchor);
	const FTransform& LocalMesh = PhotoPieces[Index].MeshInBox;
	return FTransform(
		BoxWorld.Rotation * LocalMesh.Rotation,
		BoxWorld.Location + BoxWorld.Rotation.RotateVector(LocalMesh.Location * BoxWorld.Scale),
		BoxWorld.Scale * LocalMesh.Scale);
}

PhotoPlacementSafety::FPlacementEscapeResult APhotoPuzzlePlayerController::EvaluatePreviewPlacementSafety(
	UWorld& World,
	const APhotoPuzzleCharacter& Character,
	const FTransform& Anchor)
{
	FPhysScene* PhysScene = World.GetPhysicsScene();
	if (!PhysScene || !Character.CapsuleComponent)
		return {};

	if (!PreviewSafetyColliders)
		PreviewSafetyColliders = MakeUnique<PhotoPlacementSafety::FStagedPlacementColliders>();

	if (!bPreviewSafetyCollidersBuilt || PreviewSafetyBoundScene != PhysScene)
	{
		PreviewSafetyColliders->Reset();
		PreviewPieceColliderIndices.Reset();
		PreviewCapturedActorColliderIndices.Reset();
		PreviewPieceColliderIndices.Reserve(PhotoPieces.Num());
		PreviewCapturedActorColliderIndices.Reserve(PhotoCapturedActors.Num());

		for (int32 Index = 0; Index < PhotoPieces.Num(); ++Index)
		{
			const FPhotoPuzzlePiece& Piece = PhotoPieces[Index];
			const FTransform WorldPose = GetPlacementPieceWorldTransform(Index);
			int32 ColliderIdx = INDEX_NONE;
			if (Piece.CapturedSolid)
			{
				ColliderIdx = PreviewSafetyColliders->AddConvexHullsCollider(
					*PhysScene,
					WorldPose,
					GetMeshCutSolidConvexHulls(*Piece.CapturedSolid),
					FName("BlockAll"),
					Piece.PhysicsSettings.get());
			}
			if (ColliderIdx == INDEX_NONE && PreviewMeshes.IsValidIndex(Index) && PreviewMeshes[Index])
			{
				ColliderIdx = PreviewSafetyColliders->AddMeshCollider(
					*PhysScene,
					WorldPose,
					PreviewMeshes[Index]->GetBodySetup(),
					FName("BlockAll"),
					Piece.PhysicsSettings.get());
			}
			PreviewPieceColliderIndices.Add(ColliderIdx);
		}

		for (const FPhotoCapturedActor& Cap : PhotoCapturedActors)
		{
			const FTransform WorldPose = PlaceBox(Cap.ActorInPhoto, Anchor);
			PreviewCapturedActorColliderIndices.Add(
				AddCapturedActorSafetyCollider(*PreviewSafetyColliders, *PhysScene, Cap, WorldPose));
		}

		PreviewSafetyBoundScene = PhysScene;
		bPreviewSafetyCollidersBuilt = true;
	}
	else
	{
		for (int32 Index = 0; Index < PhotoPieces.Num(); ++Index)
		{
			if (PreviewPieceColliderIndices.IsValidIndex(Index))
			{
				PreviewSafetyColliders->SetColliderTransform(
					PreviewPieceColliderIndices[Index], GetPlacementPieceWorldTransform(Index));
			}
		}
		for (int32 Index = 0; Index < PhotoCapturedActors.Num(); ++Index)
		{
			if (PreviewCapturedActorColliderIndices.IsValidIndex(Index))
			{
				PreviewSafetyColliders->SetColliderTransform(
					PreviewCapturedActorColliderIndices[Index],
					PlaceBox(PhotoCapturedActors[Index].ActorInPhoto, Anchor));
			}
		}
	}

	TArray<const FBodyInstance*> IncomingBodies;
	PreviewSafetyColliders->AppendBodyPtrs(IncomingBodies);
	if (IncomingBodies.IsEmpty())
		return {};

	const PhotoPlacementSafety::FPlayerCapsuleParams CapsuleParams = MakePlayerCapsuleParams(Character, Anchor);
	return PhotoPlacementSafety::ResolvePlayerPlacementEscape(World, CapsuleParams, IncomingBodies);
}

void APhotoPuzzlePlayerController::UpdatePlacement(APhotoPuzzleCharacter& Character)
{
	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);
	const FTransform Anchor = GetPhotoAnchor(View.Location, View.Rotation, PlacementAngleSnap, PhotoRollAngle);
	PlacementAnchor = Anchor;
	PlacementVolume = PhotoAsset::ToLocalVolume(VolumeInPhoto, Anchor.GetLocalMatrix().Inverse());
	// 촬영 깊이가 짧은 스튜디오 사진(예: 690)도 배치 시에는 최소 2500까지 절삭되도록 Far 평면을 보정한다
	constexpr float MinPlacementCutDepth = 2500.0f;
	const FVector AnchorForward = Anchor.GetForward();
	const float EyeDepth = FVector::Dot(AnchorForward, Anchor.Location);
	const float CurrentFarDepth = FVector::Dot(PlacementVolume.Planes[5].Normal, Anchor.Location) + PlacementVolume.Planes[5].Distance;
	if (std::isfinite(CurrentFarDepth) && CurrentFarDepth < MinPlacementCutDepth)
		PlacementVolume.Planes[5] = {-AnchorForward, EyeDepth + MinPlacementCutDepth};

	// 겹치는 물체는 배치를 막지 않는다 (놓을 때 잘라내거나 겹친다)
	bCanPlace = IsPhotoPlacementRollAligned() && (!PhotoPieces.IsEmpty() || !PhotoCapturedActors.IsEmpty() ||
		(CapturedTexture != nullptr && !PhotoBackdropMesh.Vertices.IsEmpty()));
	for (int32 Index = 0; Index < PhotoPieces.Num(); ++Index)
	{
		const FTransform Box = PlaceBox(PhotoPieces[Index].BoxInPhoto, Anchor);
		if (!PlacementPreviews.IsValidIndex(Index))
		{
			bCanPlace = false;
			continue;
		}
		UStaticMeshComponent* Preview = PlacementPreviews[Index];
		Preview->GetAttachParent()->SetTransform(Box);
		if (!Preview->GetStaticMesh())
			bCanPlace = false;
	}

	if (bCanPlace)
	{
		if (UWorld* World = GetWorld(); World && World->GetPhysicsScene() && Character.CapsuleComponent)
		{
			const PhotoPlacementSafety::FPlacementEscapeResult EscapeResult =
				EvaluatePreviewPlacementSafety(*World, Character, Anchor);
			PhotoGameplayState::FPhotoStateSnapshot State = BuildGameplayStateSnapshot();
			PhotoGameplayState::ApplyUpdatePlacementSafety(State, EscapeResult.IsAllowed(), EscapeResult.BlockedReason);
			ApplyGameplayStateSnapshot(State);
			if (!EscapeResult.IsAllowed())
				bCanPlace = false;
		}
	}
	else if (bPlacementBlockedBySafety)
	{
		PhotoGameplayState::FPhotoStateSnapshot State = BuildGameplayStateSnapshot();
		PhotoGameplayState::ApplyUpdatePlacementSafety(State, true);
		ApplyGameplayStateSnapshot(State);
	}

	UMaterial* Material = (bCanPlace && PlacementStatus.empty()) ? ValidPreviewMaterial : BlockedPreviewMaterial;
	for (UStaticMeshComponent* Preview : PlacementPreviews)
		for (int32 Slot = 0; Slot < Preview->GetNumMaterials(); ++Slot)
			if (Preview->GetMaterial(Slot) != Material)
				Preview->SetMaterial(Slot, Material);
}

bool APhotoPuzzlePlayerController::FindCutTargets(TArray<UPhotoCuttableComponent*>& OutTargets,
	FString* OutFailedAsset, FString* OutFailureReason) const
{
	return FindCutTargetsForVolume(PlacementVolume, nullptr, OutTargets, OutFailedAsset, OutFailureReason);
}

bool APhotoPuzzlePlayerController::FindCutTargetsForVolume(const FFrustumPlanes& Volume,
	const APerspectivePhotoActor* ExcludedOwner, TArray<UPhotoCuttableComponent*>& OutTargets,
	FString* OutFailedAsset, FString* OutFailureReason) const
{
	UWorld* World = GetWorld();
	if (!World)
		return true;

	// 사진 배치 볼륨과 교차하는 절삭 컴포넌트를 수집한다.
	auto EvaluateCuttable = [&](UPhotoCuttableComponent* Cuttable) -> bool
	{
		if (!Cuttable->CanBeCut() || Cuttable->HasDebugPhotoCut() || Cuttable->IsSimulatingPhysics())
			return true;
		if (Cuttable->CutMode == EPhotoCutMode::SurfaceOnly || Cuttable->IsSurfaceCutActive())
		{
			const UStaticMeshComponent* Mesh = Cuttable->GetMesh();
			if (!Mesh || !Mesh->GetStaticMesh() || !Mesh->IsShown(true))
				return true;
			uint32 PlaneMask = FrustumAllPlanesMask;
			if (ClassifyBoxInFrustum(Mesh->CalcLocalBounds().GetWorldAABB(Mesh->GetWorldMatrix()), Volume, PlaneMask) != EFrustumTest::Outside)
				OutTargets.Add(Cuttable);
			return true;
		}
		bool bSolidInitFailed = false;
		FString SolidError;
		if (Cuttable->IntersectsPhotoVolume(Volume, &bSolidInitFailed, &SolidError))
		{
			OutTargets.Add(Cuttable);
			return true;
		}
		if (bSolidInitFailed)
		{
			if (OutFailedAsset)
				*OutFailedAsset = Cuttable->GetAssetLabel();
			if (OutFailureReason)
				*OutFailureReason = SolidError;
			return false;
		}
		return true;
	};

	// 메시가 여러 개인 액터는 등록된 절삭 컴포넌트를 각각 검사한다.
	auto EvaluateActor = [&](AActor* Actor) -> bool
	{
		if (!Actor || World->IsPendingDestroy(Actor) || (ExcludedOwner && ExcludedOwner->IsTargetActor(Actor)))
			return true;
		for (UActorComponent* Component : Actor->GetComponents())
		{
			if (auto* Cuttable = Cast<UPhotoCuttableComponent>(Component); Cuttable && !EvaluateCuttable(Cuttable))
				return false;
		}
		return true;
	};

	FScene& Scene = World->GetScene();
	Scene.UpdateAllTransforms();
	if (!Scene.PrimitiveSceneProxies.IsEmpty())
	{
		std::unordered_set<AActor*> VisitedActors;
		bool bSucceeded = true;
		Scene.BVH.QueryCull(
			FrustumAllPlanesMask,
			[&Volume](const FBox& Bounds, uint32& Mask)
			{
				return static_cast<EBVHCullResult>(ClassifyBoxInFrustum(Bounds, Volume, Mask));
			},
			[&](FPrimitiveSceneProxy* Proxy)
			{
				if (!bSucceeded || !Proxy)
					return;
				UPrimitiveComponent* Comp = Proxy->GetComponent();
				AActor* Actor = Comp ? Comp->GetOwner() : nullptr;
				if (!Actor || !VisitedActors.insert(Actor).second)
					return;
				if (!EvaluateActor(Actor))
					bSucceeded = false;
			});
		return bSucceeded;
	}

	for (ULevel* Level : World->GetLevels())
		for (AActor* Actor : Level->GetActors())
			if (!EvaluateActor(Actor))
				return false;
	return true;
}

void APhotoPuzzlePlayerController::UpdatePerspectivePuzzles(APhotoPuzzleCharacter& Character, float DeltaTime)
{
	UWorld* World = GetWorld();
	if (!World)
		return;

	for (ULevel* Level : World->GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || World->IsPendingDestroy(Actor))
				continue;
			if (auto* Puzzle = Cast<APerspectivePhotoActor>(Actor))
				Puzzle->TickPendingCapture();
			else if (auto* Pickup = Cast<APhotoPickupActor>(Actor))
				Pickup->TickPendingCapture();
		}

	const bool bMoveInput =
		IsKeyDown(static_cast<int32>(EKeyCode::W)) ||
		IsKeyDown(static_cast<int32>(EKeyCode::A)) ||
		IsKeyDown(static_cast<int32>(EKeyCode::S)) ||
		IsKeyDown(static_cast<int32>(EKeyCode::D)) ||
		IsKeyDown(static_cast<int32>(EKeyCode::Space));
	const bool bPlayerInput = bMoveInput || bPerspectiveLookInputThisFrame;
	bPerspectiveLookInputThisFrame = false;

	constexpr float DefaultEyeZ = 65.0f;
	UCameraComponent* EyeCam = Character.GetEyeCamera();

	if (IsPortalTransitionActive() || IsRewinding() || IsPhotoAiming() || IsInCameraMode() || bCapturePending)
	{
		if (AligningPerspective.IsValid())
		{
			AligningPerspective->ResetAlignmentHold();
			AligningPerspective.Reset();
		}
		return;
	}

	// 플레이어가 직접 움직이거나 시점을 돌리면 자동 보정과 유지 타이머를 즉시 해제하고,
	// 필요했던 눈높이 미세 보정도 움직이는 동안 자연스럽게 기본값(65cm)으로 되돌린다.
	// 반대로 가만히 있는 동안에는 눈높이를 건드리지 않아 실체화 직후 화면 변화가 0이 된다.
	if (bPlayerInput)
	{
		if (AligningPerspective.IsValid())
		{
			AligningPerspective->ResetAlignmentHold();
			AligningPerspective.Reset();
		}
		PerspectiveInputCooldown = 0.25f;
		if (EyeCam)
		{
			FVector RelLoc = EyeCam->GetRelativeLocation();
			if (std::abs(RelLoc.Z - DefaultEyeZ) > 0.01f)
			{
				const float RestoreAlpha = 1.0f - std::exp(-10.0f * std::clamp(DeltaTime, 0.0f, 0.1f));
				RelLoc.Z += (DefaultEyeZ - RelLoc.Z) * RestoreAlpha;
				if (std::abs(RelLoc.Z - DefaultEyeZ) <= 0.05f)
					RelLoc.Z = DefaultEyeZ;
				EyeCam->SetRelativeLocation(RelLoc);
			}
		}
		return;
	}

	if (PerspectiveInputCooldown > 0.0f)
	{
		PerspectiveInputCooldown = std::max(0.0f, PerspectiveInputCooldown - DeltaTime);
		return;
	}

	if (!Character.CharacterMovementComponent->IsMovingOnGround())
	{
		if (AligningPerspective.IsValid())
		{
			AligningPerspective->ResetAlignmentHold();
			AligningPerspective.Reset();
		}
		return;
	}

	FMinimalViewInfo View;
	Character.CalcCamera(0.0f, View);

	APerspectivePhotoActor* ActivePuzzle = AligningPerspective.Get();
	if (ActivePuzzle && (World->IsPendingDestroy(ActivePuzzle) || ActivePuzzle->IsMaterialized()))
	{
		AligningPerspective.Reset();
		ActivePuzzle = nullptr;
	}

	if (!ActivePuzzle)
	{
		for (ULevel* Level : World->GetLevels())
		{
			for (AActor* Actor : Level->GetActors())
			{
				auto* Puzzle = Cast<APerspectivePhotoActor>(Actor);
				if (!Puzzle || World->IsPendingDestroy(Puzzle) || Puzzle->IsMaterialized())
					continue;
				if (Puzzle->IsWithinEntryTolerance(View))
				{
					AligningPerspective = Puzzle;
					ActivePuzzle = Puzzle;
					Puzzle->ResetAlignmentHold();
					break;
				}
			}
			if (ActivePuzzle)
				break;
		}
	}

	if (!ActivePuzzle)
		return;

	// 어그러진 진입 상태에서 정확한 목표 시점(ViewpointRoot)으로 부드럽게 보정 모션을 수행한다
	Character.CharacterMovementComponent->StopMovementImmediately();
	const FTransform Target = ActivePuzzle->GetTargetViewTransform();
	const FRotator TargetRot = Target.Rotation.ToFRotator();
	const FVector CapPos = Character.CapsuleComponent->GetWorldLocation();
	const float Dt = std::clamp(DeltaTime, 0.0f, 0.1f);
	const float Alpha = 1.0f - std::exp(-std::max(ActivePuzzle->SnapLerpSpeed, 1.0f) * Dt);

	const float NextX = CapPos.X + (Target.Location.X - CapPos.X) * Alpha;
	const float NextY = CapPos.Y + (Target.Location.Y - CapPos.Y) * Alpha;
	ControlRotation = FRotator(
		LerpAngle(ControlRotation.Pitch, TargetRot.Pitch, Alpha),
		LerpAngle(ControlRotation.Yaw, TargetRot.Yaw, Alpha),
		0.0f);
	Character.CapsuleComponent->SetWorldLocationAndRotation(
		FVector(NextX, NextY, CapPos.Z), FRotator(0.0f, ControlRotation.Yaw, 0.0f), false);

	if (EyeCam)
	{
		const float DesiredRelZ = std::clamp(Target.Location.Z - CapPos.Z,
			DefaultEyeZ - ActivePuzzle->HeightTolerance, DefaultEyeZ + ActivePuzzle->HeightTolerance);
		FVector RelLoc = EyeCam->GetRelativeLocation();
		RelLoc.Z += (DesiredRelZ - RelLoc.Z) * Alpha;
		EyeCam->SetRelativeLocation(RelLoc);
	}

	// 보정이 완료되어 0 오차로 딱 맞물렸는지 검사 후, 정확한 값으로 고정하고 가만히 유지 시간을 센다
	Character.CalcCamera(0.0f, View);
	if (!ActivePuzzle->IsExactlyAligned(View))
		return;

	ControlRotation = FRotator(TargetRot.Pitch, TargetRot.Yaw, 0.0f);
	Character.CapsuleComponent->SetWorldLocationAndRotation(
		FVector(Target.Location.X, Target.Location.Y, CapPos.Z), FRotator(0.0f, TargetRot.Yaw, 0.0f), false);
	if (EyeCam)
		EyeCam->SetRelativeLocation(FVector(0.0f, 0.0f, Target.Location.Z - CapPos.Z));

	if (ActivePuzzle->AdvanceAlignmentHold(DeltaTime))
	{
		MaterializePerspectivePhoto(*ActivePuzzle);
		AligningPerspective.Reset();
	}
}

void APhotoPuzzlePlayerController::MaterializePerspectivePhoto(APerspectivePhotoActor& Puzzle)
{
	if (Puzzle.IsMaterialized())
		return;

	UWorld& World = *GetWorld();
	TArray<TWeakObjectPtr<UPhotoCuttableComponent>> CutTargets;
	TArray<TWeakObjectPtr<AActor>> Spawned;

	if (Puzzle.bCutWorldInFrustum)
	{
		const FFrustumPlanes CutVolume = Puzzle.BuildWorldCutVolume();
		TArray<UPhotoCuttableComponent*> Targets;
		FString FailedAsset;
		FString FailureReason;
		if (!FindCutTargetsForVolume(CutVolume, &Puzzle, Targets, &FailedAsset, &FailureReason))
		{
			KRS_LOG(Warning, "[PerspectivePhoto] Frustum cut failed for {} (asset '{}': {})",
				Puzzle.GetName(), FailedAsset, FailureReason);
			return;
		}

		FPhotoWorldChanges Changes;
		for (UPhotoCuttableComponent* Target : Targets)
		{
			if (!Changes.PrepareCut(*Target, CutVolume))
			{
				KRS_LOG(Warning, "[PerspectivePhoto] Could not cut {} (asset '{}': {}) - aborted",
					Puzzle.GetName(), Changes.FailedAsset, Changes.FailureReason);
				return;
			}
		}

		TArray<TWeakObjectPtr<APortalActor>> CutPortals;
		if (Changes.Num() > 0 && !Changes.Apply(World, CutTargets, Spawned, CutPortals))
		{
			KRS_LOG(Warning, "[PerspectivePhoto] Frustum cut failed for {} (asset '{}': {})",
				Puzzle.GetName(), Changes.FailedAsset, Changes.FailureReason);
			return;
		}

		for (ULevel* Level : World.GetLevels())
			for (AActor* Actor : Level->GetActors())
			{
				if (!Actor || World.IsPendingDestroy(Actor) || Actor == &Puzzle ||
					Puzzle.IsTargetActor(Actor) || Cast<APhotoPuzzleBackdrop>(Actor))
					continue;
				if (!PhotoProtection::CanOverwrite(Actor) &&
					PhotoCaptureCameraMath::VolumeMayIntersectActorMeshes(CutVolume, *Actor, true))
					PhotoProtection::TriggerBlockedEffect(Actor);
			}
	}

	Puzzle.SetMaterialized(true);
	PushPhotoEvent(std::move(Spawned), std::move(CutTargets), nullptr, &Puzzle);
	FireSubtitleEvent("PhotoPlaced");
	KRS_LOG(Info, "[PerspectivePhoto] Materialized {} (cut {} targets)", Puzzle.GetName(), CutTargets.Num());
}

void APhotoPuzzlePlayerController::PlacePhoto()
{
	// 찍은 사진과 처음 가진 다리 사진 모두 같은 경로로 놓는다:
	// 사진 볼륨에 걸치는 발판의 볼륨 안쪽을 잘라내고, 그 자리에 사진 속 조각을 생성한다
	FSlicingEventRecord StatsEvent;
	StatsEvent.EventId = FSlicingStats::AllocateEventId();
	StatsEvent.Kind = ESlicingEventKind::Placement;
	StatsEvent.EventStartSeconds = FPlatformTime::Seconds();
	StatsEvent.ApplyFrame = {true, FSlicingStats::GetCurrentFrameId(), 0.0, false, false};

	UWorld& World = *GetWorld();
	FPhotoWorldChanges Changes;
	TArray<UPhotoCuttableComponent*> Targets;
	FString FailedAsset;
	FString FailureReason;
	bool bPrepared = FindCutTargets(Targets, &FailedAsset, &FailureReason);
	for (UPhotoCuttableComponent* Target : Targets)
	{
		if (!bPrepared)
			break;
		if (!Changes.PrepareCut(*Target, PlacementVolume, &StatsEvent))
		{
			FailedAsset = Changes.FailedAsset;
			FailureReason = Changes.FailureReason;
			bPrepared = false;
			break;
		}
	}

	TArray<TWeakObjectPtr<UPhotoCuttableComponent>> CutTargets;
	TArray<TWeakObjectPtr<AActor>> Spawned;
	for (ULevel* Level : World.GetLevels())
	{
		if (!bPrepared)
			break;
		for (AActor* Actor : Level->GetActors())
		{
			auto* Portal = Cast<APortalActor>(Actor);
			if (!Portal || World.IsPendingDestroy(Portal) || !CanCutPortal(*Portal))
				continue;
			const UStaticMeshComponent* Source = Portal->GetPhotoCutSource();
			if (!Source)
				continue;
			FStaticMeshData Remaining;
			const auto Status = CutPortalSurface(*Source, PlacementVolume, Remaining);
			if (Status == EMeshSubtractResult::Unchanged)
				continue;
			if ((Status != EMeshSubtractResult::Subtracted && Status != EMeshSubtractResult::Removed) ||
				!Changes.PreparePortalCut(*Portal, std::move(Remaining), PlacementVolume))
			{
				FailedAsset = Changes.FailedAsset.empty() ? Portal->GetName() : Changes.FailedAsset;
				FailureReason = Changes.FailureReason.empty() ? FString("Portal surface cut failed") : Changes.FailureReason;
				bPrepared = false;
				break;
			}
		}
	}
	for (int32 Index = 0; bPrepared && Index < PhotoPieces.Num(); ++Index)
	{
		const FTransform PieceWorldTransform = GetPlacementPieceWorldTransform(Index);
		bPrepared = Changes.PreparePiece(World, PhotoPieces[Index], PieceWorldTransform, &StatsEvent,
			&PhotoFrozenLight, &PlacementAnchor);
		if (!bPrepared)
		{
			FailedAsset = Changes.FailedAsset;
			FailureReason = Changes.FailureReason;
		}
	}
	if (bPrepared && !Changes.Stage(&StatsEvent))
	{
		FailedAsset = Changes.FailedAsset;
		FailureReason = Changes.FailureReason;
		bPrepared = false;
	}

	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	PhotoPlacementSafety::FStagedPlacementColliders CapturedColliders;
	PhotoPlacementSafety::FPlacementEscapeResult EscapeResult;
	if (bPrepared && Character && Character->CapsuleComponent && World.GetPhysicsScene())
	{
		FPhysScene& PhysScene = *World.GetPhysicsScene();
		TArray<const FBodyInstance*> IncomingBodies;
		TArray<const FBodyInstance*> ReplacementBodies;
		TArray<const UPrimitiveComponent*> IgnoredComponents;
		Changes.CollectPlacementSafetyBodies(IncomingBodies, ReplacementBodies, IgnoredComponents);

		for (const FPhotoCapturedActor& Cap : PhotoCapturedActors)
			AddCapturedActorSafetyCollider(CapturedColliders, PhysScene, Cap, PlaceBox(Cap.ActorInPhoto, PlacementAnchor));
		CapturedColliders.AppendBodyPtrs(IncomingBodies);

		const PhotoPlacementSafety::FPlayerCapsuleParams CapsuleParams =
			MakePlayerCapsuleParams(*Character, PlacementAnchor);

		EscapeResult = PhotoPlacementSafety::ResolvePlayerPlacementEscape(
			World, CapsuleParams, IncomingBodies, ReplacementBodies, IgnoredComponents);
		if (!EscapeResult.IsAllowed())
		{
			const FString BlockedReason = EscapeResult.BlockedReason.empty()
				? FString("안전하게 설 공간이 없어 사진을 배치할 수 없습니다.")
				: EscapeResult.BlockedReason;
			PhotoGameplayState::FPhotoStateSnapshot State = BuildGameplayStateSnapshot();
			PhotoGameplayState::ApplyPlacementBlocked(State, BlockedReason);
			ApplyGameplayStateSnapshot(State);
			StatsEvent.bSucceeded = false;
			StatsEvent.FailureSummary = BlockedReason;
			StatsEvent.EventElapsedMs = (FPlatformTime::Seconds() - StatsEvent.EventStartSeconds) * 1000.0;
			FSlicingStats::RecordEvent(std::move(StatsEvent));
			KRS_LOG(Warning, "[PhotoPuzzle] Placement aborted atomically - {}", BlockedReason);
			return;
		}
	}

	const FVector PrePushLocation = (Character && Character->CapsuleComponent)
		? Character->CapsuleComponent->GetWorldLocation()
		: FVector::ZeroVector;
	TArray<TWeakObjectPtr<APortalActor>> CutPortals;
	// Capture rewind marker BEFORE moving the player so rewind restores exact pre-push state (ADR 0001).
	auto BeforeAction = bPrepared ? CaptureRewindMarker("Placement", Character) : nullptr;
	if (!bPrepared || !Changes.Apply(World, CutTargets, Spawned, CutPortals, &StatsEvent))
	{
		if (FailedAsset.empty())
			FailedAsset = Changes.FailedAsset.empty() ? FString("UnknownAsset") : Changes.FailedAsset;
		if (FailureReason.empty())
			FailureReason = Changes.FailureReason.empty() ? FString("Placement apply failed") : Changes.FailureReason;
		PlacementStatus = "사진 배치에 실패했습니다. 사진은 보관됩니다.";
		bPlacementBlockedBySafety = false;
		StatsEvent.bSucceeded = false;
		StatsEvent.FailureSummary = std::format("{}: {}", FailedAsset, FailureReason);
		StatsEvent.EventElapsedMs = (FPlatformTime::Seconds() - StatsEvent.EventStartSeconds) * 1000.0;
		FSlicingStats::RecordEvent(std::move(StatsEvent));
		KRS_LOG(Warning, "[PhotoPuzzle] Placement aborted - asset '{}' failed: {} ({})",
			FailedAsset, FailureReason, PlacementStatus);
		return;
	}

	if (Character && Character->CapsuleComponent && EscapeResult.RequiresMove())
	{
		Character->CapsuleComponent->SetWorldLocation(EscapeResult.SafeLocation, false);
		if (Character->CharacterMovementComponent &&
			EscapeResult.SafeLocation.Z > PrePushLocation.Z + KINDA_SMALL_NUMBER &&
			Character->CharacterMovementComponent->Velocity.Z < 0.0f)
		{
			Character->CharacterMovementComponent->Velocity.Z = 0.0f;
		}
		KRS_LOG(Info, "[PhotoPuzzle] Pushed player out of overlapping photo placement by {:.2f}cm",
			EscapeResult.DisplacementDistance);
	}

	StatsEvent.EventElapsedMs = (FPlatformTime::Seconds() - StatsEvent.EventStartSeconds) * 1000.0;
	FSlicingStats::RecordEvent(std::move(StatsEvent));
	{
		const FSlicingEventRecord& Logged = FSlicingStats::GetLastEvent();
		KRS_LOG(Info, "[StatSlicing] Placement Event #{} ({} targets, {} pieces): Decomp={:.2f}ms Cut={:.2f}ms Bound={:.2f}ms Buf={:.2f}ms Phys={:.2f}ms Elapsed={:.2f}ms",
			Logged.EventId, Logged.Targets.Num(), PhotoPieces.Num(), Logged.TotalDecomposeMs, Logged.TotalCellCutMs,
			Logged.TotalBoundaryBuildMs, Logged.TotalBufferPrepMs, Logged.TotalPhysicsCookRegMs, Logged.EventElapsedMs);
	}

	// 사진 속 3D 프롭·배터리·전원패드·TV 실제 복제 스폰
	int32 SpawnedActorCount = 0;
	TMap<FString, FString> SpawnedPowerTargetNames;
	TArray<APhotoPowerPad*> SpawnedPowerPads;
	TSharedPtr<const FPreCapturedPhoto> ContainingPhoto;
	if (PhotoInventory.IsValidIndex(ActivePhotoIndex) &&
		std::any_of(PhotoCapturedActors.begin(), PhotoCapturedActors.end(),
			[](const FPhotoCapturedActor& Actor) { return Actor.bRepeatContainingPhoto; }))
	{
		const FHeldPhotoSlot& Slot = PhotoInventory[ActivePhotoIndex];
		// Only inventory slots refer back to the source. Captured data never owns itself.
		ContainingPhoto = Slot.SourceCapture ? Slot.SourceCapture : std::make_shared<FPreCapturedPhoto>(FPreCapturedPhoto{Slot});
	}
	const FFrustumPlanes CaptureVolume = PhotoAsset::ToLocalVolume(VolumeInPhoto, PlacementAnchor.GetLocalMatrix().Inverse());
	for (const FPhotoCapturedActor& Cap : PhotoCapturedActors)
	{
		AActor* Cloned = SpawnCapturedActorFromPhoto(World, Cap, PlacementAnchor, ContainingPhoto, &CaptureVolume);
		if (!Cap.SourcePowerTargetName.empty())
			SpawnedPowerTargetNames.Add(Cap.SourcePowerTargetName, Cloned ? Cloned->GetName() : FString{});
		if (Cloned)
		{
			ApplyFilterStyleToActor(*Cloned, Cap.RenderStyle);
			FPhotoWorldChanges::ApplyFrozenLightToActor(*Cloned, PhotoFrozenLight, PlacementAnchor);
			Spawned.Add(Cloned);
			++SpawnedActorCount;
			if (auto* Pad = Cast<APhotoPowerPad>(Cloned))
				SpawnedPowerPads.Add(Pad);
		}
	}
	// Targets placed from the same photo get new names. Connections outside that photo still use their original names.
	for (APhotoPowerPad* Pad : SpawnedPowerPads)
	{
		for (int32 Index = Pad->PoweredTargetNames.Num() - 1; Index >= 0; --Index)
		{
			FString& Name = Pad->PoweredTargetNames[Index];
			if (const FString* SpawnedName = SpawnedPowerTargetNames.Find(Name))
			{
				if (SpawnedName->empty())
					Pad->PoweredTargetNames.RemoveAt(Index);
				else
					Name = *SpawnedName;
			}
		}
	}

	// 새 사진의 시야를 가로막는 기존 배경판에 절두체 창을 뚫어 새 스타일의 하늘·배경이 가려지지 않게 한다.
	TArray<TWeakObjectPtr<APhotoPuzzleBackdrop>> CutBackdrops;
	const FFrustumPlanes BackdropCutVolume = BuildBackdropCutVolume(PlacementVolume, PlacementAnchor, PhotoBackdropMesh);
	for (ULevel* Level : World.GetLevels())
	{
		for (AActor* Actor : Level->GetActors())
		{
			auto* ExistingBackdrop = Cast<APhotoPuzzleBackdrop>(Actor);
			if (!ExistingBackdrop || World.IsPendingDestroy(ExistingBackdrop))
				continue;
			const UStaticMeshComponent* BackdropComp = ExistingBackdrop->GetBackdropMeshComponent();
			if (!BackdropComp || !BackdropComp->IsVisible())
				continue;
			FStaticMeshData RemainingBackdrop;
			const auto Status = CutPortalSurface(*BackdropComp, BackdropCutVolume, RemainingBackdrop);
			if (Status == EMeshSubtractResult::Subtracted || Status == EMeshSubtractResult::Removed)
			{
				if (ExistingBackdrop->CommitPhotoCut(RemainingBackdrop))
					CutBackdrops.Add(ExistingBackdrop);
			}
		}
	}

	// 찍었을 때의 순수 배경을 Far 평면 배경판으로 월드에 남긴다 (충돌 없음, Rewind 시 자동 제거)
	TSharedPtr<UTexture2D> BgTex = BackdropTexture ? BackdropTexture : CapturedTexture;
	if (BgTex && !PhotoBackdropMesh.Vertices.IsEmpty())
	{
		if (auto* Backdrop = World.SpawnActor<APhotoPuzzleBackdrop>())
		{
			if (USceneComponent* Root = Backdrop->GetRootComponent())
				Root->SetTransform(PlacementAnchor);
			if (Backdrop->InitializeBackdrop(PhotoBackdropMesh, std::move(BgTex)))
				Spawned.Add(Backdrop);
			else
				World.DestroyActor(Backdrop);
		}
	}

	// 배치 볼륨과 겹치는 보호(덮어쓰기 면역) 오브젝트에 보호막 이펙트 재생
	for (ULevel* Level : World.GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || World.IsPendingDestroy(Actor) || Cast<APhotoPuzzleBackdrop>(Actor))
				continue;
			if (!PhotoProtection::CanOverwrite(Actor) &&
				PhotoCaptureCameraMath::VolumeMayIntersectActorMeshes(PlacementVolume, *Actor, true))
				PhotoProtection::TriggerBlockedEffect(Actor);
		}

	PushPhotoEvent(std::move(Spawned), std::move(CutTargets), nullptr, nullptr,
		std::move(BeforeAction), EPhotoRewindAction::Placement, std::move(CutPortals),
		nullptr, -1, std::move(CutBackdrops));
	ClearPlacementFeedback();
	if (PhotoFrame && PhotoImage)
	{
		const FVector2 Size = PhotoImage->GetThumbnailSize();
		PhotoFrame->TriggerPlacementSnap(std::max(Size.X, 1.0f) / std::max(Size.Y, 1.0f), PhotoRollAngle,
			PhotoImage->GetAimFrameHeightOnScreen());
	}
	const int32 PlacedPieces = PhotoPieces.Num();
	PhotoGameplayState::FPhotoStateSnapshot PostPlaceState = BuildGameplayStateSnapshot();
	if (PhotoInventory.IsValidIndex(ActivePhotoIndex))
		PhotoInventory.RemoveAt(ActivePhotoIndex);
	const int32 NextIndex = PhotoInventory.IsEmpty()
		? -1
		: std::min(ActivePhotoIndex, PhotoInventory.Num() - 1);
	const std::optional<PhotoGameplayState::FPhotoSlotSummary> NextSummary =
		PhotoInventory.IsValidIndex(NextIndex)
		? std::optional<PhotoGameplayState::FPhotoSlotSummary>(MakeSlotSummary(PhotoInventory[NextIndex]))
		: std::nullopt;
	PhotoGameplayState::ApplyPlacementCommitted(PostPlaceState, NextSummary ? &*NextSummary : nullptr);
	ApplyGameplayStateSnapshot(PostPlaceState);
	SyncActivePhotoFromInventory();
	SetPhotoHeld(false);
	HeldPhotoLiftAlpha = 0.0f;
	PhotoAudio::PlayOneShot(&World, PhotoAudio::EEvent::PlacementCommit);
	MarkKeyHintLearned(KeyHint_PlacePhoto);
	FireSubtitleEvent("PhotoPlaced");
	KRS_LOG(Info, "[PhotoPuzzle] Placed {} pieces + {} actors and cut {} targets (remaining photos={})",
		PlacedPieces, SpawnedActorCount, Changes.Num() - PlacedPieces, PhotoInventory.Num());
}

bool APhotoPuzzlePlayerController::StartAutoRewind()
{
	if (!bRewindEnabled || RewindSamples.Num() < 2)
		return false;
	const float MinTime = RewindSamples[0].Time;
	const float Base = bHasGroundedSample ? LastGroundedTime : std::max(MinTime, RecordTime - 1.5f);
	return StartRewind(EPhotoRewindMode::FallRecovery, std::clamp(Base - 0.25f, MinTime, RecordTime));
}

void APhotoPuzzlePlayerController::SetRewindEnabled(bool bInEnabled)
{
	bRewindEnabled = bInEnabled;
	if (!bRewindEnabled)
	{
		ResetRewindInput();
		StopRewind();
	}
}

void APhotoPuzzlePlayerController::PushPhotoEvent(TArray<TWeakObjectPtr<AActor>> Spawned,
	TArray<TWeakObjectPtr<UPhotoCuttableComponent>> CutTargets, APhotoPickupActor* PickedUpPhoto,
	APerspectivePhotoActor* MaterializedPerspective, TUniquePtr<FRewindSample> BeforeAction, EPhotoRewindAction Action,
	TArray<TWeakObjectPtr<APortalActor>> CutPortals, AActor* GimmickActor, int32 GimmickPrevCounter,
	TArray<TWeakObjectPtr<APhotoPuzzleBackdrop>> CutBackdrops)
{
	FRewindPhotoEvent& Ev = RewindEvents.Emplace_GetRef();
	Ev.Time = RecordTime;
	Ev.Sequence = NextRewindEventSequence++;
	Ev.Action = Action;
	Ev.BeforeAction = std::move(BeforeAction);
	Ev.Spawned = std::move(Spawned);
	Ev.CutTargets = std::move(CutTargets);
	Ev.CutPortals = std::move(CutPortals);
	Ev.CutBackdrops = std::move(CutBackdrops);
	Ev.PickedUpPhoto = PickedUpPhoto;
	Ev.MaterializedPerspective = MaterializedPerspective;
	Ev.RewindGimmickActor = GimmickActor;
	Ev.RewindGimmickCounter = GimmickPrevCounter;
	Ev.InventorySnapshot = PhotoInventory;
	Ev.ActivePhotoIndexSnapshot = ActivePhotoIndex;
	Ev.RemainingFilmSnapshot = RemainingFilm;
	Ev.bInstantCameraUnlockedSnapshot = bInstantCameraUnlocked;
	Ev.Pieces = PhotoPieces;
	Ev.CapturedActors = PhotoCapturedActors;
	Ev.Volume = VolumeInPhoto;
	Ev.PhotoToClip = PhotoToClip;
	Ev.BackdropMesh = PhotoBackdropMesh;
	Ev.FrozenLight = PhotoFrozenLight;
	Ev.Texture = CapturedTexture;
	Ev.PhotoAssetPath = CurrentPhotoAssetPath;
	Ev.BackdropTexture = BackdropTexture;
	if (PhotoImage)
	{
		Ev.ImageSize = PhotoImage->GetThumbnailSize();
		Ev.FrameHeightOnScreen = PhotoImage->GetAimFrameHeightOnScreen();
	}
	Ev.Status = CaptureStatus;
	Ev.bHasPhoto = bHasPhoto;
	Ev.bHeld = IsPhotoHeld();
	Ev.bUsed = bPhotoUsed;
	Ev.bAiming = IsPhotoAiming();
	Ev.AimBlend = AimBlendAlpha;
	Ev.RollAngle = PhotoRollAngle;
}

void APhotoPuzzlePlayerController::ApplyPhotoEvent(const FRewindPhotoEvent& Ev, bool bExact)
{
	for (const auto& ActorPtr : Ev.Spawned)
		if (AActor* Actor = ActorPtr.Get(); Actor && !GetWorld()->IsPendingDestroy(Actor))
			GetWorld()->DestroyActor(Actor);
	if (APhotoPickupActor* Picked = Ev.PickedUpPhoto.Get(); Picked && !GetWorld()->IsPendingDestroy(Picked))
		Picked->SetPickedUp(false);
	if (APerspectivePhotoActor* Perspective = Ev.MaterializedPerspective.Get();
		Perspective && !GetWorld()->IsPendingDestroy(Perspective))
		Perspective->SetMaterialized(false);
	if (AActor* Gimmick = Ev.RewindGimmickActor.Get(); Gimmick && !GetWorld()->IsPendingDestroy(Gimmick))
	{
		if (auto* Copier = Cast<APhotoCopierActor>(Gimmick); Copier && Ev.RewindGimmickCounter >= 0)
			Copier->SetRemainingCopies(Ev.RewindGimmickCounter);
		else if (auto* Stand = Cast<AFixedCameraStandActor>(Gimmick); Stand && Ev.RewindGimmickCounter >= 0)
			Stand->SetRemainingShots(Ev.RewindGimmickCounter);
		else if (auto* CamPickup = Cast<AInstantCameraPickupActor>(Gimmick))
			CamPickup->SetPickedUp(false);
	}

	for (const auto& TargetPtr : Ev.CutTargets)
		if (UPhotoCuttableComponent* Target = TargetPtr.Get();
			Target && Target->GetOwner() && !GetWorld()->IsPendingDestroy(Target->GetOwner()))
			Target->UndoPhotoCut();

	for (const auto& PortalPtr : Ev.CutPortals)
		if (APortalActor* Portal = PortalPtr.Get(); Portal && !GetWorld()->IsPendingDestroy(Portal))
			Portal->UndoPhotoCut();

	for (const auto& BackdropPtr : Ev.CutBackdrops)
		if (APhotoPuzzleBackdrop* Backdrop = BackdropPtr.Get(); Backdrop && !GetWorld()->IsPendingDestroy(Backdrop))
			Backdrop->UndoPhotoCut();

	PhotoInventory = Ev.InventorySnapshot;
	ActivePhotoIndex = Ev.ActivePhotoIndexSnapshot;
	if (InventoryWidget)
		InventoryWidget->SetPhotos(PhotoInventory, ActivePhotoIndex, false);
	HeldPhotoSwitchAlpha = 1.0f;
	RemainingFilm = Ev.RemainingFilmSnapshot;
	bInstantCameraUnlocked = Ev.bInstantCameraUnlockedSnapshot;
	VolumeInPhoto = Ev.Volume;
	PhotoToClip = Ev.PhotoToClip;
	PhotoBackdropMesh = Ev.BackdropMesh;
	PhotoFrozenLight = Ev.FrozenLight;
	PlacementStatus.clear();
	bPlacementBlockedBySafety = false;
	PhotoPieces = Ev.Pieces;
	PhotoCapturedActors = Ev.CapturedActors;
	CapturedTexture = Ev.Texture;
	CurrentPhotoAssetPath = Ev.PhotoAssetPath;
	BackdropTexture = Ev.BackdropTexture;
	CaptureStatus = Ev.Status;
	bHasPhoto = Ev.bHasPhoto;
	HoldState = EPhotoHoldState::None;
	if (Ev.bHeld && !HeldActor.IsValid())
		HoldState = bExact && Ev.bAiming ? EPhotoHoldState::Aiming : EPhotoHoldState::Ready;
	AimBlendAlpha = bExact ? Ev.AimBlend : 0.0f;
	PhotoRollAngle = bExact ? Ev.RollAngle : 0.0f;
	bPlaceHolding = false;
	PlaceHoldTime = 0.0f;
	bPhotoUsed = Ev.bUsed;
	bPhotoPreviewDirty = true;
	if (IsPhotoHeld() && !HeldActor.IsValid())
		HeldState = EHeldObjectState::Photo;
	else if (HeldState == EHeldObjectState::Photo && !IsPhotoHeld())
		HeldState = HeldActor.IsValid() ? EHeldObjectState::Item : EHeldObjectState::None;

	if (bHasPhoto)
	{
		const float Aspect = Ev.ImageSize.Y > 1.0f ? (Ev.ImageSize.X / Ev.ImageSize.Y) : (300.0f / 188.0f);
		UpdateHeldPhotoVisual(CapturedTexture.get(), Aspect);
		if (PhotoImage)
		{
			PhotoImage->TexturePath.clear();
			PhotoImage->SetTexture(CapturedTexture.get());
			PhotoImage->SetThumbnailSize(Ev.ImageSize);
			PhotoImage->SetAimFrameHeightOnScreen(Ev.FrameHeightOnScreen);
			PhotoImage->SetMeshOverlay(PhotoPieces, PhotoToClip);
		}
	}
	else
	{
		UpdateHeldPhotoVisual(nullptr, 300.0f / 188.0f);
		if (PhotoImage)
		{
			PhotoImage->TexturePath.clear();
			PhotoImage->SetTexture(nullptr);
			PhotoImage->SetMeshOverlay({}, FMatrix());
		}
	}
}

void APhotoPuzzlePlayerController::CaptureInteractables(TArray<FRewindInteractableState>& OutStates) const
{
	OutStates.Reset();
	UWorld* World = GetWorld();
	if (!World)
		return;

	for (ULevel* Level : World->GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || World->IsPendingDestroy(Actor))
				continue;
			const UInteractableComponent* Interactable = PhotoInteraction::Find(Actor);
			if (!Interactable)
				continue;
			const auto* Pickup = Cast<APhotoPickupActor>(Actor);
			OutStates.Add({
				Actor,
				Actor->GetActorLocation(),
				Actor->GetActorRotation(),
				Interactable->IsHeld(),
				Pickup ? Pickup->IsPickedUp() : false
			});
		}
}

void APhotoPuzzlePlayerController::SetAllInteractablesRewindSuspended(bool bSuspended)
{
	UWorld* World = GetWorld();
	if (!World)
		return;

	for (ULevel* Level : World->GetLevels())
		for (AActor* Actor : Level->GetActors())
		{
			if (!Actor || World->IsPendingDestroy(Actor) || Cast<APhotoPickupActor>(Actor))
				continue;
			if (UInteractableComponent* Interactable = PhotoInteraction::Find(Actor))
				Interactable->SetRewindSuspended(bSuspended);
		}
}

FRewindSample APhotoPuzzlePlayerController::CaptureRewindSample(APhotoPuzzleCharacter& Character, float Time) const
{
	FRewindSample Sample;
	Sample.Time = Time;
	Sample.Location = Character.GetActorLocation();
	Sample.ControlRotation = ControlRotation;
	Sample.bGrounded = Character.CharacterMovementComponent->IsMovingOnGround();
	if (const UCameraComponent* EyeCam = Character.GetEyeCamera())
		Sample.EyeLocation = EyeCam->GetRelativeLocation();
	CaptureInteractables(Sample.Interactables);
	return Sample;
}

TUniquePtr<FRewindSample> APhotoPuzzlePlayerController::CaptureRewindMarker(
	const char* Action, APhotoPuzzleCharacter* Character) const
{
	(void)Action;
	if (!bRewindEnabled || !Character)
		return {};

	return MakeUnique<FRewindSample>(CaptureRewindSample(*Character, RecordTime));
}

void APhotoPuzzlePlayerController::RecordRewindSample(APhotoPuzzleCharacter& Character, float DeltaTime)
{
	const bool bGrounded = Character.CharacterMovementComponent->IsMovingOnGround();
	if (RewindSamples.IsEmpty())
	{
		RewindSamples.Add(CaptureRewindSample(Character, RecordTime));
		if (bGrounded) { LastGroundedTime = 0.0f; bHasGroundedSample = true; }
		return;
	}

	RecordTime += DeltaTime;
	SampleAccum += DeltaTime;
	if (bGrounded) { LastGroundedTime = RecordTime; bHasGroundedSample = true; }

	if (SampleAccum < RewindSampleInterval)
		return;
	SampleAccum = std::fmod(SampleAccum, RewindSampleInterval);

	RewindSamples.Add(CaptureRewindSample(Character, RecordTime));

	if (RewindSamples.Num() > MaxRewindSamples)
	{
		const int32 Excess = RewindSamples.Num() - MaxRewindSamples;
		// 튜토리얼을 늦게 시작해도 붕괴 직전으로 돌아갈 기록 한 개는 남겨 둔다.
		const int32 FirstToDrop = RewindBridgeCollapseTime >= 0.0f &&
			RewindSamples[0].Time < RewindBridgeCollapseTime && RewindSamples[Excess].Time >= RewindBridgeCollapseTime ? 1 : 0;
		RewindSamples.RemoveAt(FirstToDrop, Excess);
		int32 Drop = 0;
		while (Drop < RewindEvents.Num() && RewindEvents[Drop].Time < RewindSamples[FirstToDrop].Time)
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
			if (UPhotoCuttableComponent* Target = TargetPtr.Get();
				Target && Target->GetOwner() && !GetWorld()->IsPendingDestroy(Target->GetOwner()))
				Target->DiscardOldestPhotoCut();
	for (int32 Index = 0; Index < Count; ++Index)
		for (const auto& PortalPtr : RewindEvents[Index].CutPortals)
			if (APortalActor* Portal = PortalPtr.Get(); Portal && !GetWorld()->IsPendingDestroy(Portal))
				Portal->DiscardOldestPhotoCut();
	for (int32 Index = 0; Index < Count; ++Index)
		for (const auto& BackdropPtr : RewindEvents[Index].CutBackdrops)
			if (APhotoPuzzleBackdrop* Backdrop = BackdropPtr.Get(); Backdrop && !GetWorld()->IsPendingDestroy(Backdrop))
				Backdrop->DiscardOldestPhotoCut();
	RewindEvents.RemoveAt(0, Count);
}

bool APhotoPuzzlePlayerController::StartQuickRewind()
{
	if (IsRewinding() || RewindSamples.IsEmpty())
		return false;

	for (int32 Index = RewindEvents.Num() - 1; Index >= 0; --Index)
	{
		const FRewindPhotoEvent& Event = RewindEvents[Index];
		if (Event.Time < RewindSamples[0].Time)
			break;
		if (!Event.BeforeAction)
			continue;
		if (!StartRewind(EPhotoRewindMode::Quick, Event.Time, Event.Sequence))
			return false;

		QuickRewindStartTime = RewindTime;
		QuickRewindStartedAt = FPlatformTime::Seconds();
		QuickRewindDuration = std::clamp((RewindTime - RewindTargetTime) / QuickRewindReferenceSpeed,
			MinQuickRewindSeconds, MaxQuickRewindSeconds);
		return true;
	}
	return false;
}

bool APhotoPuzzlePlayerController::StartRewind(EPhotoRewindMode Mode, float TargetTime, uint64 TargetSequence)
{
	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (!bRewindEnabled || !Character || RewindSamples.IsEmpty())
		return false;

	if (IsRewinding())
	{
		if (Mode == EPhotoRewindMode::Hold && RewindMode == EPhotoRewindMode::FallRecovery)
		{
			RewindMode = Mode;
			if (RewindTimeline)
				RewindTimeline->ClearTarget();
		}
		return RewindMode == Mode;
	}

	if (RecordTime - RewindSamples[RewindSamples.Num() - 1].Time > 0.001f)
		RewindSamples.Add(CaptureRewindSample(*Character, RecordTime));
	if (RewindSamples.Num() < 2 && Mode != EPhotoRewindMode::Quick)
		return false;

	ResetPhotoInput();
	if (AligningPerspective.IsValid())
	{
		AligningPerspective->ResetAlignmentHold();
		AligningPerspective.Reset();
	}
	PerspectiveInputCooldown = 0.0f;
	bPerspectiveLookInputThisFrame = false;
	ClearInteractionFocus();
	SetAllInteractablesRewindSuspended(true);

	ResetRewindInput();
	RewindMode = Mode;
	RewindTime = RecordTime;
	RewindTargetTime = std::clamp(TargetTime, RewindSamples[0].Time, RecordTime);
	RewindHoldTime = 0.0f;
	QuickRewindTargetSequence = TargetSequence;
	if (RewindTimeline)
	{
		RewindTimeline->Begin(RewindSamples[0].Time, RewindTime, RewindEvents,
			Mode, RewindTargetTime, QuickRewindTargetSequence);
		RewindTimeline->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	}

	SetIgnoreMoveInput(true);
	SetIgnoreLookInput(true);
	Character->CharacterMovementComponent->StopMovementImmediately();
	Character->CharacterMovementComponent->SetComponentTickEnabled(false);
	RewindSound.Start(*this, PhotoAudio::ELoop::Rewind);
	return true;
}

void APhotoPuzzlePlayerController::TickRewind(APhotoPuzzleCharacter& Character, float DeltaTime)
{
	const float Dt = std::clamp(DeltaTime, 0.0f, 0.1f);
	RewindHoldTime += Dt;
	const bool bQuick = RewindMode == EPhotoRewindMode::Quick;
	const bool bHold = RewindMode == EPhotoRewindMode::Hold;
	const float Speed = bHold ? std::min(5.0f, 1.5f + RewindHoldTime * 1.4f) : 2.2f;
	const float MinTime = RewindSamples[0].Time;
	const float StopLimit = bHold ? MinTime : RewindTargetTime;
	bool bReachedTarget = false;
	if (bQuick)
	{
		const double Elapsed = FPlatformTime::Seconds() - QuickRewindStartedAt;
		bReachedTarget = Elapsed >= QuickRewindDuration;
		const float Progress = static_cast<float>(std::clamp(Elapsed / QuickRewindDuration, 0.0, 1.0));
		RewindTime = bReachedTarget ? StopLimit : std::max(StopLimit, QuickRewindStartTime
			+ (StopLimit - QuickRewindStartTime) * Progress);
	}
	else
	{
		RewindTime = std::max(StopLimit, RewindTime - Dt * Speed);
		bReachedTarget = !bHold && RewindTime <= StopLimit;
	}

	if (bHold && RewindBridgeCollapseTime >= 0.0f && MinTime < RewindBridgeCollapseTime &&
		RewindSamples.Num() > 1 && RewindTime < RewindSamples[1].Time &&
		RewindSamples[1].Time - MinTime > 2.0f)
		RewindTime = MinTime;
	ApplyRewindBridgePose(RewindTime);

	TUniquePtr<FRewindSample> ExactSample;
	while (!RewindEvents.IsEmpty())
	{
		const FRewindPhotoEvent& Latest = RewindEvents[RewindEvents.Num() - 1];
		const bool bShouldUndo = bQuick
			? (bReachedTarget ? Latest.Sequence >= QuickRewindTargetSequence : Latest.Time > RewindTime)
			: (RewindTime <= MinTime ? Latest.Time >= RewindTime : Latest.Time > RewindTime);
		if (!bShouldUndo)
			break;

		FRewindPhotoEvent Event = std::move(RewindEvents[RewindEvents.Num() - 1]);
		RewindEvents.Pop();
		const bool bTarget = bQuick && Event.Sequence == QuickRewindTargetSequence;
		if (bTarget)
		{
			ExactSample = std::move(Event.BeforeAction);
			HeldActor.Reset();
		}
		ApplyPhotoEvent(Event, bTarget);
	}

	int32 Hi = RewindSamples.Num() - 1;
	while (Hi > 0 && RewindSamples[Hi - 1].Time >= RewindTime)
		--Hi;
	const int32 Lo = std::max(0, Hi - 1);
	const FRewindSample& A = RewindSamples[Lo];
	const FRewindSample& B = RewindSamples[Hi];
	const float Span = B.Time - A.Time;
	const float Alpha = (Lo != Hi && Span > 1e-5f) ? std::clamp((RewindTime - A.Time) / Span, 0.0f, 1.0f) : 0.0f;

	if (ExactSample)
		ApplyRewindSample(Character, *ExactSample, *ExactSample, 0.0f);
	else
		ApplyRewindSample(Character, A, B, Alpha);

	if (auto* PCM = GetCameraManager())
		PCM->VignetteIntensity += (0.55f - PCM->VignetteIntensity) * std::min(1.0f, Dt * 10.0f);

	if (PhotoHUD)
	{
		PhotoFrame->Visibility = static_cast<int32>(EUIVisibility::Hidden);
		PhotoImage->Visibility = static_cast<int32>(EUIVisibility::Hidden);
		if (bHold)
			PhotoPrompt->SetText(std::format("되감기 {:.1f}배     [R]을 떼면 재개", Speed));
		else
			PhotoPrompt->SetText(bQuick ? "빠른 되감기" : "자동 되감기");
	}

	if (RewindTimeline)
		RewindTimeline->SetTime(RewindTime);
	if (bReachedTarget)
		StopRewind(ExactSample.get());
}

void APhotoPuzzlePlayerController::ApplyRewindSample(
	APhotoPuzzleCharacter& Character, const FRewindSample& A, const FRewindSample& B, float Alpha)
{
	const FVector Loc = A.Location + (B.Location - A.Location) * Alpha;
	ControlRotation = FRotator(
		LerpAngle(A.ControlRotation.Pitch, B.ControlRotation.Pitch, Alpha),
		LerpAngle(A.ControlRotation.Yaw, B.ControlRotation.Yaw, Alpha), 0.0f);
	Character.CapsuleComponent->SetWorldLocationAndRotation(Loc, FRotator(0.0f, ControlRotation.Yaw, 0.0f), false);
	if (UCameraComponent* EyeCam = Character.GetEyeCamera())
		EyeCam->SetRelativeLocation(A.EyeLocation + (B.EyeLocation - A.EyeLocation) * Alpha);

	// 모든 상호작용 액터의 궤적(위치·회전·소지·픽업 상태)을 샘플 A~B 사이로 부드럽게 역재생한다
	AActor* RewoundHeldActor = nullptr;
	UWorld* World = GetWorld();
	for (int32 Index = 0; Index < A.Interactables.Num(); ++Index)
	{
		const FRewindInteractableState& SA = A.Interactables[Index];
		AActor* Actor = SA.Actor.Get();
		if (!Actor || !World || World->IsPendingDestroy(Actor))
			continue;

		const FRewindInteractableState* SB = nullptr;
		if (Index < B.Interactables.Num() && B.Interactables[Index].Actor.Get() == Actor)
		{
			SB = &B.Interactables[Index];
		}
		else
		{
			for (const FRewindInteractableState& Candidate : B.Interactables)
				if (Candidate.Actor.Get() == Actor)
				{
					SB = &Candidate;
					break;
				}
		}

		const FRewindInteractableState& Discrete = (SB && Alpha >= 0.5f) ? *SB : SA;
		if (USceneComponent* Root = Actor->GetRootComponent())
		{
			const FVector ItemLoc = SB ? (SA.Location + (SB->Location - SA.Location) * Alpha) : SA.Location;
			const FRotator ItemRot = SB
				? FRotator(
					LerpAngle(SA.Rotation.Pitch, SB->Rotation.Pitch, Alpha),
					LerpAngle(SA.Rotation.Yaw, SB->Rotation.Yaw, Alpha),
					LerpAngle(SA.Rotation.Roll, SB->Rotation.Roll, Alpha))
				: SA.Rotation;
			Root->SetWorldLocationAndRotation(ItemLoc, ItemRot, false);
		}

		if (auto* Pickup = Cast<APhotoPickupActor>(Actor))
		{
			Pickup->SetPickedUp(Discrete.bPickedUp);
		}
		else if (UInteractableComponent* Interactable = PhotoInteraction::Find(Actor))
		{
			Interactable->SyncHeldStateFromRewind(Discrete.bHeld);
			if (Discrete.bHeld)
				RewoundHeldActor = Actor;
		}
	}

	HeldActor = RewoundHeldActor;
	if (RewoundHeldActor)
	{
		HeldState = EHeldObjectState::Item;
		HoldState = EPhotoHoldState::None;
		AimBlendAlpha = 0.0f;
		PhotoRollAngle = 0.0f;
		bPlaceHolding = false;
		PlaceHoldTime = 0.0f;
	}
	else
	{
		HeldState = IsPhotoHeld() ? EHeldObjectState::Photo : EHeldObjectState::None;
	}

	if (HeldPhotoFrameMesh)
		HeldPhotoFrameMesh->SetVisibility(false);
	if (HeldPhotoPictureMesh)
		HeldPhotoPictureMesh->SetVisibility(false);
}

float APhotoPuzzlePlayerController::GetRewindVisualStrength() const
{
	if (IsRewinding())
		return GetRewindMode() == EPhotoRewindMode::Quick ? QuickRewindVisualStrength : RewindVisualStrength;

	if (RewindFadeStrength <= 0.0f)
		return 0.0f;
	const double Elapsed = FPlatformTime::Seconds() - RewindFadeStartedAt;
	const float Remaining = static_cast<float>(std::clamp(1.0 - Elapsed / RewindVisualFadeSeconds, 0.0, 1.0));
	return RewindFadeStrength * Remaining * Remaining * (3.0f - 2.0f * Remaining);
}

// 실제로 표시되는 촬영 프레임과 같은 필름 비율과 필터를 렌더러에 전달한다.
EMaterialRenderStyle APhotoPuzzlePlayerController::GetPhotoViewFilter(float& OutFilmAspect) const
{
	if (!IsInCameraMode() || (!bCameraAiming && !bCapturePending && CameraAimAlpha <= 0.38f) ||
		IsRewinding() || IsPortalTransitionActive())
		return EMaterialRenderStyle::Default;
	OutFilmAspect = PhotoFrame ? PhotoFrame->FilmAspect : FPhotoCameraState::FilmAspect;
	return ActiveCameraFilter;
}

void APhotoPuzzlePlayerController::GetRewindVisualParams(float& OutStrength, float& OutTimeSeconds, float& OutBandPhase)
{
	OutStrength = GetRewindVisualStrength();
	if (OutStrength <= 0.0f)
	{
		OutTimeSeconds = 0.0f;
		OutBandPhase = 0.0f;
		RewindBandPhase = 0.0f;
		LastRewindVisualTime = -1.0;
		return;
	}

	const double Now = FPlatformTime::Seconds();
	const double DeltaSeconds = LastRewindVisualTime >= 0.0 ? std::clamp(Now - LastRewindVisualTime, 0.0, 0.1) : 0.0;
	LastRewindVisualTime = Now;

	const float SpeedMultiplier = (IsRewinding() && GetRewindMode() == EPhotoRewindMode::Quick)
		? QuickRewindBandSpeedMultiplier
		: 1.0f;
	RewindBandPhase = std::fmod(RewindBandPhase + static_cast<float>(DeltaSeconds) * RewindBandBaseSpeed * SpeedMultiplier, 1.0f);

	// Keep the shader clock small enough to retain sub-frame precision.
	OutTimeSeconds = static_cast<float>(std::fmod(Now, 120.0));
	OutBandPhase = RewindBandPhase;
}

void APhotoPuzzlePlayerController::StopRewind(const FRewindSample* ExactSample)
{
	if (!IsRewinding())
		return;

	if (RewindBridgeCollapseTime >= 0.0f && RewindTime < RewindBridgeCollapseTime)
	{
		if (RewindMode == EPhotoRewindMode::Hold)
			FireSubtitleEvent("RewindBridgeRestored");
		RewindBridgeCollapseTime = -1.0f;
	}

	int32 Keep = RewindSamples.Num();
	while (Keep > 1 && RewindSamples[Keep - 1].Time > RewindTime)
		--Keep;
	RewindSamples.SetNum(Keep);

	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	const bool bGrounded = ExactSample ? ExactSample->bGrounded
		: (!RewindSamples.IsEmpty() && RewindSamples[RewindSamples.Num() - 1].bGrounded);
	if (ExactSample)
	{
		if (!RewindSamples.IsEmpty() && RewindSamples[RewindSamples.Num() - 1].Time == RewindTime)
			RewindSamples[RewindSamples.Num() - 1] = *ExactSample;
		else
			RewindSamples.Add(*ExactSample);
	}
	else if (Character && (RewindSamples.IsEmpty() || RewindSamples[RewindSamples.Num() - 1].Time < RewindTime))
	{
		FRewindSample EndSample = CaptureRewindSample(*Character, RewindTime);
		EndSample.bGrounded = bGrounded;
		RewindSamples.Add(std::move(EndSample));
	}

	RecordTime = RewindTime;
	SampleAccum = 0.0f;
	bHasGroundedSample = false;
	for (int32 i = RewindSamples.Num() - 1; i >= 0; --i)
	{
		if (RewindSamples[i].bGrounded) { LastGroundedTime = RewindSamples[i].Time; bHasGroundedSample = true; break; }
	}

	if (RewindTimeline)
		RewindTimeline->Finish();
	RewindFadeStrength = GetRewindVisualStrength();
	RewindFadeStartedAt = FPlatformTime::Seconds();
	RewindMode = EPhotoRewindMode::None;
	if (GetWorld()->IsPaused())
		RewindSound.Stop();
	else
		RewindSound.FadeOut(static_cast<float>(RewindVisualFadeSeconds), RewindFadeStartedAt);
	QuickRewindTargetSequence = 0;
	SetIgnoreMoveInput(false);
	SetIgnoreLookInput(false);
	SetAllInteractablesRewindSuspended(false);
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

void APhotoPuzzlePlayerController::ResetRewindInput()
{
	RewindPressedAt = -1.0;
	FirstRewindTapAt = -1.0;
}

void APhotoPuzzlePlayerController::ClearInputState()
{
	ResetRewindInput();
	if (RewindMode == EPhotoRewindMode::Quick)
		StopRewind();
	Super::ClearInputState();
}

void APhotoPuzzlePlayerController::UpdateRewindInput()
{
	if (RewindPressedAt < 0.0 || !IsKeyDown(static_cast<int32>(EKeyCode::R)) ||
		FPlatformTime::Seconds() - RewindPressedAt < RewindHoldThresholdSeconds)
		return;

	ResetRewindInput();
	if (!RewindSamples.IsEmpty())
		StartRewind(EPhotoRewindMode::Hold, RewindSamples[0].Time);
}

void APhotoPuzzlePlayerController::ResetFrameInput()
{
	Super::ResetFrameInput();
	if (RewindMode == EPhotoRewindMode::Hold && !IsKeyDown(static_cast<int32>(EKeyCode::R)))
		StopRewind();
	if (bPlaceHolding && !IsKeyDown(static_cast<int32>(EKeyCode::LButton)))
	{
		bPlaceHolding = false;
		PlaceHoldTime = 0.0f;
	}
}

void APhotoPuzzlePlayerController::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (IsCinematicMode())
		return;
	RewindSound.Tick(FPlatformTime::Seconds());
	UpdateRewindInput();
	if (PendingCapture)
		FinishPhotoCapture();
	if (HeldPhotoSwitchAlpha < 1.0f)
	{
		const float PreviousAlpha = HeldPhotoSwitchAlpha;
		const bool bShowSwitch = !IsRewinding() && HoldState == EPhotoHoldState::Ready && AimBlendAlpha <= 0.01f;
		HeldPhotoSwitchAlpha = bShowSwitch ? std::min(1.0f, PreviousAlpha + DeltaTime / 0.28f) : 1.0f;
		// 새 사진은 카드가 내려간 시점에 3D 프롭에 반영한다.
		if (PreviousAlpha <= 0.5f && HeldPhotoSwitchAlpha > 0.5f && PhotoInventory.IsValidIndex(ActivePhotoIndex))
			UpdateHeldPhotoVisual(CapturedTexture.get(), PhotoInventory[ActivePhotoIndex].Aspect);
	}
	if (PhotoFrame)
	{
		PhotoFrame->UpdateShutter(DeltaTime);
		PhotoFrame->UpdatePlacementSnap(DeltaTime);
	}
	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	TickSubtitles(DeltaTime);
	TickKeyHints(DeltaTime);
	if (TeleportArrivalDelay >= 0.0f)
	{
		TeleportArrivalDelay -= DeltaTime;
		if (TeleportArrivalDelay < 0.0f)
			FireSubtitleEvent("TeleporterArrived");
	}
	if (IsRewinding() && Character)
	{
		bPlaceHolding = false;
		PlaceHoldTime = 0.0f;
		for (UStaticMeshComponent* Preview : PlacementPreviews)
			Preview->SetVisibility(false);
		TickRewind(*Character, DeltaTime);
		return;
	}
	if (Character)
	{
		RecordRewindSample(*Character, DeltaTime);
		TickRewindBridge(*Character);
		UpdateInteractionFocus(*Character);
		if (HeldState == EHeldObjectState::Item)
			UpdateHeldItem(*Character, DeltaTime);
		UpdatePerspectivePuzzles(*Character, DeltaTime);
		TickSubtitleTriggers(*Character);
	}
	TryRunVerifyScreenshots();

	// Ready(3D 손에 들기) <-> Aiming(중앙 카메라 영역 배치 조준) 보간
	constexpr float AimTransitionDuration = 0.16f;
	const float TargetAimAlpha = IsPhotoAiming() ? 1.0f : 0.0f;
	const float BlendStep = DeltaTime / AimTransitionDuration;
	if (AimBlendAlpha < TargetAimAlpha)
		AimBlendAlpha = std::min(TargetAimAlpha, AimBlendAlpha + BlendStep);
	else if (AimBlendAlpha > TargetAimAlpha)
		AimBlendAlpha = std::max(TargetAimAlpha, AimBlendAlpha - BlendStep);

	// Aiming 상태에서 좌클릭 길게 눌러 배치
	if (bPlaceHolding)
	{
		if (!IsPhotoAiming() || !Character || !IsKeyDown(static_cast<int32>(EKeyCode::LButton)))
		{
			bPlaceHolding = false;
			PlaceHoldTime = 0.0f;
		}
		else
		{
			PlaceHoldTime += DeltaTime;
			const float RequiredDuration = std::max(PlaceHoldDuration, 0.05f);
			if (PlaceHoldTime >= RequiredDuration)
			{
				bPlaceHolding = false;
				PlaceHoldTime = 0.0f;
				PlacementStatus.clear();
				bPlacementBlockedBySafety = false;
				UpdatePlacement(*Character);
				if (bCanPlace)
					PlacePhoto();
			}
		}
	}

	const bool bHeld = IsPhotoHeld() && HeldState == EHeldObjectState::Photo && Character;
	const bool bAiming = bHeld && IsPhotoAiming();
	UpdateHeldProps(Character, DeltaTime);
	if (bAiming)
		UpdatePlacement(*Character);
	for (UStaticMeshComponent* Preview : PlacementPreviews)
		Preview->SetVisibility(false);

	if (!PhotoHUD)
		return;

	const bool bCameraMode = IsInCameraMode();
	PhotoFrame->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
	PhotoFrame->ViewfinderAlpha = std::clamp((CameraAimAlpha - 0.38f) / 0.32f, 0.0f, 1.0f);
	if (InventoryWidget)
		InventoryWidget->RenderOpacity = 1.0f - PhotoFrame->ViewfinderAlpha;
	PhotoFrame->RemainingFilm = RemainingFilm;
	PhotoFrame->FilterStyle = ActiveCameraFilter;
	PhotoFrame->bShowCrosshair = !bAiming && PhotoFrame->ViewfinderAlpha <= 0.0f;
	PhotoFrame->bInteractFocused = !bAiming && FocusedInteractable.IsValid();
	PhotoImage->RenderOpacity = std::clamp((AimBlendAlpha - PhotoAimFadeStart) /
		(PhotoAimHandoff - PhotoAimFadeStart), 0.0f, 1.0f);
	PhotoImage->Visibility = static_cast<int32>((bHeld && PhotoImage->RenderOpacity > 0.0f)
		? EUIVisibility::HitTestInvisible : EUIVisibility::Hidden);
	const float HoldProgress = bPlaceHolding ? std::clamp(PlaceHoldTime / std::max(PlaceHoldDuration, 0.05f), 0.0f, 1.0f) : 0.0f;
	PhotoImage->SetPlacementVisual(AimBlendAlpha, PhotoRollAngle, HoldProgress);

	const FString CameraHint = bInstantCameraUnlocked ? "     [F] 카메라 들기" : "";
	const FString CycleHint = PhotoInventory.Num() > 1 ? "[Q] 다음 사진" : "[Q] 사진 내리기";
	const char* RewindHint = bRewindEnabled ? "     [R 길게] 되감기" : "";

	if (bCameraMode)
	{
		const FString Status = bCapturePending ? "사진 촬영 중..." : CaptureStatus;
		const char* FinderHint = bCameraAiming ? "[우클릭] 뷰파인더 닫기" : "[우클릭] 뷰파인더 보기";
		PhotoPrompt->SetText((Status.empty() ? "" : (Status + "     ")) + FinderHint +
			"     [좌클릭] 사진 촬영     [H] 비율 전환     [F] 카메라 내리기");
	}
	else if (RewindBridgeCollapseTime >= 0.0f)
	{
		PhotoPrompt->SetText("[R] 길게 눌러 다리가 무너지기 전으로 되감으세요");
	}
	else if (bHeld && PhotoPieces.IsEmpty() && PhotoCapturedActors.IsEmpty() && (!CapturedTexture || PhotoBackdropMesh.Vertices.IsEmpty()))
	{
		PhotoPrompt->SetText(FString("사진에 담긴 촬영 대상이 없습니다.     ") + CycleHint +
			(bAiming ? "     [우클릭] 조준 해제" : "     [우클릭] 사진 내리기"));
	}
	else if (bHeld && !PlacementStatus.empty())
	{
		PhotoPrompt->SetText(PlacementStatus + "     " + CycleHint);
	}
	else if (bAiming && !IsPhotoPlacementRollAligned())
	{
		PhotoPrompt->SetText("[마우스 휠] 사진 속 바닥이 수평이 되도록 돌리세요");
	}
	else if (bAiming && bCanPlace)
	{
		PhotoPrompt->SetText("[좌클릭 길게] 사진 배치     [휠] 회전     [우클릭] 조준 해제     " + CycleHint + CameraHint);
	}
	else if (bAiming)
	{
		PhotoPrompt->SetText("이 위치에 사진을 배치할 수 없습니다.     [휠] 회전     [우클릭] 조준 해제     " + CycleHint);
	}
	else if (SeatedChair.IsValid())
	{
		PhotoPrompt->SetText("[E] 일어서기");
	}
	else if (!FocusedInteractable.IsValid() && UnavailableInteractableStatus)
	{
		PhotoPrompt->SetText(UnavailableInteractableStatus);
	}
	else if (FocusedInteractable.IsValid())
	{
		FString Prompt = CaptureStatus.empty() ? "" : CaptureStatus + "     ";
		Prompt += FocusedInteractable->GetInteractPrompt();
		if (bHeld)
			Prompt += "     [좌클릭] 사진 조준     " + CycleHint;
		else if (bHasPhoto && !bPhotoUsed)
			Prompt += "     [Q / 우클릭] 사진 들기" + CameraHint;
		else
			Prompt += CameraHint + RewindHint;
		PhotoPrompt->SetText(Prompt);
	}
	else if (APortalActor* NearbyPortal = APortalActor::FindNearbyPortal(*this))
	{
		if (NearbyPortal->IsPowered())
			PhotoPrompt->SetText("[E] 순간이동");
		else
			PhotoPrompt->SetText("순간이동기 잠김 (전원 " + std::to_string(NearbyPortal->GetActivePowerCount()) + "/" +
				std::to_string(std::max(1, NearbyPortal->RequiredPowerSources)) + ")");
	}
	else if (HeldState == EHeldObjectState::Item && HeldActor.IsValid())
	{
		const UInteractableComponent* HeldInteractable = PhotoInteraction::Find(HeldActor.Get());
		const FString Name = HeldInteractable ? HeldInteractable->GetPromptDisplayName() : FString{};
		PhotoPrompt->SetText("[E] " + (Name.empty() ? "물건" : Name) + " 놓기" + RewindHint);
	}
	else if (bHeld)
	{
		PhotoPrompt->SetText("[좌클릭] 사진 조준     " + CycleHint + "     [우클릭] 사진 내리기" + CameraHint);
	}
	else if (bHasPhoto && !bPhotoUsed)
	{
		PhotoPrompt->SetText((CaptureStatus.empty() ? "" : (CaptureStatus + "     ")) +
			"[Q / 우클릭] 사진 들기" + CameraHint + RewindHint);
	}
	else if (!CaptureStatus.empty())
	{
		PhotoPrompt->SetText(CaptureStatus + CameraHint + RewindHint);
	}
	else
	{
		PhotoPrompt->SetText("물건을 바라보고 [E]로 상호작용" + CameraHint + RewindHint);
	}
}

void APhotoPuzzlePlayerController::InputAxis(EGameInputAxis Axis, float Delta)
{
	if (IsCinematicMode() || IsPortalTransitionActive() || PauseMenu) // 시네마틱·전환·메뉴 중 시점이 튀지 않게 입력을 쌓지 않는다
		return;
	Super::InputAxis(Axis, Delta);
	if ((Axis == EGameInputAxis::MouseX || Axis == EGameInputAxis::MouseY) && std::abs(Delta) > 0.01f)
		bPerspectiveLookInputThisFrame = true;
	if (Axis == EGameInputAxis::MouseWheel && Delta != 0.0f && IsPhotoAiming() && !IsRewinding() && !GetWorld()->IsPaused())
	{
		constexpr float WheelNotch = 120.0f;
		const float PreviousRollAngle = PhotoRollAngle;
		PhotoRollAngle += (Delta / WheelNotch) * PhotoRotateStepDeg;
		if (PhotoRollAngle != PreviousRollAngle)
			PhotoAudio::PlayOneShot(GetWorld(), PhotoAudio::EEvent::PhotoRotate);
		MarkKeyHintLearned(KeyHint_RotatePhoto);
	}
}

// 승인된 순간이동의 접근 시작에 진입음을 재생한다.
void APhotoPuzzlePlayerController::OnPortalEntered()
{
	PhotoAudio::PlayOneShot(GetWorld(), PhotoAudio::EEvent::PortalEnter);
}

// 접근이 끝나고 원형 화면이 확대되기 시작할 때 확장음을 재생한다.
void APhotoPuzzlePlayerController::OnPortalExpansionStarted()
{
	PhotoAudio::PlayOneShot(GetWorld(), PhotoAudio::EEvent::PortalExpand);
}

bool APhotoPuzzlePlayerController::IsPhotoHUDVisible() const
{
	return PhotoHUD != nullptr
		&& PhotoHUD->Visibility != static_cast<int32>(EUIVisibility::Collapsed)
		&& PhotoHUD->Visibility != static_cast<int32>(EUIVisibility::Hidden);
}

void APhotoPuzzlePlayerController::SyncPhotoHUDVisibility()
{
	if (PhotoHUD != nullptr)
		PhotoHUD->Visibility = static_cast<int32>(IsCinematicMode() ? EUIVisibility::Collapsed : EUIVisibility::HitTestInvisible);
}

void APhotoPuzzlePlayerController::SetCinematicMode(bool bEnable)
{
	Super::SetCinematicMode(bEnable);
	if (bEnable && PauseMenu)
		SetPauseMenuOpen(false);
	SyncPhotoHUDVisibility();
}

void APhotoPuzzlePlayerController::SetPauseMenuOpen(bool bOpen)
{
	if (bOpen == (PauseMenu != nullptr))
		return;
	FWorldContext* Context = GEngine ? GEngine->GetWorldContextFromWorld(GetWorld()) : nullptr;
	FGameViewportClient* Viewport = Context ? Context->GameViewport.get() : nullptr;

	if (bOpen)
	{
		PauseMenu = NewObject<UPauseMenuWidget>();
		PauseMenu->SetOwningWorld(GetWorld());
		PauseMenu->OnResume = [this]() { SetPauseMenuOpen(false); };
		PauseMenu->OnDestroyed = [this]() { PauseMenu = nullptr; };
		PauseMenu->AddToViewport(200); // 사진 HUD·자막 위
		if (!PauseMenu)
			return;
		if (!PauseMenu->IsInViewport())
		{
			PauseMenu->Destroy();
			return;
		}
		ResetPhotoInput();
		GetWorld()->SetPaused(true);
		SetShowMouseCursor(true);
		if (Viewport)
			Viewport->SetMouseCaptureMode(EMouseCaptureMode::NoCapture); // PIE에서 커서를 풀어 메뉴를 누를 수 있게
		return;
	}

	PauseMenu->Destroy(); // OnDestroyed가 PauseMenu를 비운다
	GetWorld()->SetPaused(false);
	ClearInputState(); // 메뉴가 떠 있는 동안 누르고 뗀 키가 남지 않게
	SetShowMouseCursor(false);
	if (Viewport)
		Viewport->SetMouseCaptureMode(EMouseCaptureMode::CapturePermanently); // 게임 빌드에서는 무시된다
}

void APhotoPuzzlePlayerController::InputKey(int32 Key, bool bDown, const FVector2* ViewportPosition)
{
	if (IsCinematicMode())
		return;
	if (Key == static_cast<int32>(EKeyCode::Escape))
	{
		if (bDown && !IsKeyDown(Key))
		{
			if (!PauseMenu)
				SetPauseMenuOpen(true);
			else if (!PauseMenu->CloseSubPanel())
				SetPauseMenuOpen(false);
		}
		Super::InputKey(Key, bDown, ViewportPosition);
		return;
	}
	if (PauseMenu) // 메뉴 클릭은 UI가 먼저 가져간다. 나머지 게임 입력은 막는다
		return;

	const bool bPressed = bDown && !IsKeyDown(Key);
	const bool bReleased = !bDown && IsKeyDown(Key);
	Super::InputKey(Key, bDown, ViewportPosition);
	if (IsPortalTransitionActive())
		return;

	if (Key == static_cast<int32>(EKeyCode::R))
	{
		if (!bRewindEnabled || GetWorld()->IsPaused() || RewindMode == EPhotoRewindMode::Quick)
			return;

		const double Now = FPlatformTime::Seconds();
		if (bPressed && RewindMode != EPhotoRewindMode::Hold)
		{
			RewindPressedAt = Now;
		}
		else if (bReleased)
		{
			if (RewindMode == EPhotoRewindMode::Hold)
				StopRewind();

			const double PressedAt = RewindPressedAt;
			RewindPressedAt = -1.0;
			if (IsRewinding() || PressedAt < 0.0 || Now - PressedAt >= RewindHoldThresholdSeconds)
			{
				FirstRewindTapAt = -1.0;
			}
			else if (FirstRewindTapAt >= 0.0 && PressedAt - FirstRewindTapAt <= RewindDoubleTapSeconds)
			{
				FirstRewindTapAt = -1.0;
				StartQuickRewind();
			}
			else
			{
				FirstRewindTapAt = PressedAt;
			}
		}
		return;
	}

	if (Key == static_cast<int32>(EKeyCode::LButton) && bReleased)
	{
		CancelPlacementHold();
		return;
	}

	auto* Character = Cast<APhotoPuzzleCharacter>(GetPawn());
	if (!bPressed || !Character || GetWorld()->IsPaused() || IsRewinding())
		return;

	const bool bHeld = IsPhotoHeld();
	if (Key == static_cast<int32>(EKeyCode::W) || Key == static_cast<int32>(EKeyCode::A) ||
		Key == static_cast<int32>(EKeyCode::S) || Key == static_cast<int32>(EKeyCode::D))
	{
		MarkKeyHintLearned(KeyHint_Move);
	}
	else if (Key == static_cast<int32>(EKeyCode::Space))
	{
		Character->Jump();
		MarkKeyHintLearned(KeyHint_Jump);
	}
	else if (Key == static_cast<int32>(EKeyCode::E) && !IsInCameraMode() && !bCapturePending && !IsPhotoAiming())
	{
		if (SeatedChair.IsValid())
		{
			StandUpFromChair();
		}
		else if (HeldState == EHeldObjectState::Item)
		{
			DropHeldItem(*Character);
		}
		else if (FocusedInteractable.IsValid())
		{
			MarkKeyHintLearned(KeyHint_Interact);
			if (AActor* Target = FocusedInteractable->GetOwner())
				TryPickUp(*Character, *Target, *FocusedInteractable);
		}
		else
		{
			APortalActor::TryTeleportPlayer(*this);
		}
	}
	else if (Key == static_cast<int32>(EKeyCode::G) && bHeld && bHasPhoto && PhotoImage)
	{
		PhotoImage->ToggleMeshOverlay();
	}
	else
	{
		using EAction = PhotoGameplayState::EPhotoInputAction;
		switch (PhotoGameplayState::ResolvePhotoInput(static_cast<EKeyCode>(Key), BuildGameplayStateSnapshot(),
			RemainingFilm, PhotoFrame && PhotoFrame->IsShutterPlaying()))
		{
		case EAction::ToggleCamera:
			SetCameraMode(!IsInCameraMode());
			break;
		case EAction::ToggleCameraAim:
		{
			PhotoGameplayState::FPhotoStateSnapshot State = BuildGameplayStateSnapshot();
			PhotoGameplayState::ApplyToggleCameraAim(State);
			ApplyGameplayStateSnapshot(State);
			if (bCameraAiming)
				MarkKeyHintLearned(KeyHint_AimCamera);
			break;
		}
		case EAction::Capture:
			TryCapturePhoto(*Character);
			break;
		case EAction::ShowEmptyFilm:
			CaptureStatus = bRewindEnabled ? "필름이 없습니다. [R]을 길게 눌러 되감으세요." : "필름이 없습니다.";
			break;
		case EAction::ToggleAspect:
			if (PhotoFrame)
				PhotoFrame->FilmAspect = PhotoFrame->FilmAspect == FPhotoCameraState::FilmAspect ?
					FPhotoCameraState::HalfFrameAspect : FPhotoCameraState::FilmAspect;
			break;
		case EAction::CyclePhoto:
			CycleHeldPhoto();
			if (IsPhotoHeld())
				MarkKeyHintLearned(KeyHint_HoldPhoto);
			break;
		case EAction::AimPhoto:
			PlacementStatus.clear();
			bPlacementBlockedBySafety = false;
			HoldState = EPhotoHoldState::Aiming;
			MarkKeyHintLearned(KeyHint_AimPhoto);
			CancelPlacementHold();
			if (bPhotoPreviewDirty)
			{
				RebuildPreviews();
				bPhotoPreviewDirty = false;
			}
			break;
		case EAction::StartPlacement:
			PlacementStatus.clear();
			bPlacementBlockedBySafety = false;
			bPlaceHolding = true;
			PlaceHoldTime = 0.0f;
			break;
		case EAction::CancelAim:
			HoldState = EPhotoHoldState::Ready;
			PhotoRollAngle = 0.0f;
			CancelPlacementHold();
			break;
		case EAction::ToggleHeldPhoto:
			SetPhotoHeld(!bHeld);
			if (!bHeld)
				MarkKeyHintLearned(KeyHint_HoldPhoto);
			break;
		case EAction::None:
			break;
		}
	}
}

APhotoPuzzleGameMode::APhotoPuzzleGameMode()
{
	DefaultPawnClass = APhotoPuzzleCharacter::StaticClass();
	PlayerControllerClass = APhotoPuzzlePlayerController::StaticClass();
}

APhotoPuzzleBackdrop::APhotoPuzzleBackdrop()
{
	Mesh = CreateDefaultSubobject<UStaticMeshComponent>("BackdropMesh");
	SetRootComponent(Mesh);
	Mesh->SetCollisionProfileName(FName("NoCollision"));
	Mesh->bCastShadow = false;

	CreateDefaultSubobject<UPhotoProtectionComponent>("PhotoProtection");
}

APhotoPuzzleBackdrop::~APhotoPuzzleBackdrop() = default;

void APhotoPuzzleBackdrop::EndPlay()
{
	if (Mesh)
		Mesh->SetStaticMesh(nullptr);
	BackdropMesh.reset();
	CutHistory.Reset();
	BackdropTexture.reset();
	BackdropMaterial = nullptr;
	Super::EndPlay();
}

bool APhotoPuzzleBackdrop::InitializeBackdrop(const FStaticMeshData& MeshData, TSharedPtr<UTexture2D> InTexture)
{
	if (!Mesh || !InTexture || MeshData.Vertices.IsEmpty() || MeshData.Indices.IsEmpty())
		return false;

	BackdropMaterial = MakePhotoMaterial(FVector4(1.0f, 1.0f, 1.0f, 1.0f), EMaterialBlendMode::Opaque);
	if (!BackdropMaterial)
		return false;
	BackdropMaterial->SetBaseColorTexture(InTexture.get());
	BackdropMaterial->SamplerState = ESamplerState::LinearClamp;
	BackdropMaterial->bTwoSided = false;
	BackdropMaterial->bInverseToneMap = true;
	BackdropMaterial->SyncLegacyStates();

	TArray<UMaterial*> Materials;
	Materials.Add(BackdropMaterial);
	BackdropMesh = MakePhotoMesh(this, MeshData, Materials, INDEX_NONE);
	if (!BackdropMesh)
		return false;

	BackdropTexture = std::move(InTexture);
	Mesh->SetStaticMesh(BackdropMesh.get());
	Mesh->SetMaterial(0, BackdropMaterial);
	return true;
}

// 새 사진 절두체로 뚫린 나머지 배경판 메시를 반영하고 이전 상태를 되감기 스택에 보관한다.
bool APhotoPuzzleBackdrop::CommitPhotoCut(const FStaticMeshData& RemainingMesh)
{
	if (!Mesh || !BackdropMaterial)
		return false;

	const bool bWasVisible = Mesh->IsVisible();
	if (RemainingMesh.Indices.IsEmpty() || RemainingMesh.Vertices.IsEmpty())
	{
		FBackdropCutEntry& Entry = CutHistory.Emplace_GetRef();
		Entry.PreviousMesh = std::move(BackdropMesh);
		Entry.bWasVisible = bWasVisible;
		Mesh->SetStaticMesh(nullptr);
		Mesh->SetVisibility(false);
		return true;
	}

	TArray<UMaterial*> Materials;
	Materials.Add(BackdropMaterial);
	TUniquePtr<UStaticMesh> NewMesh = MakePhotoMesh(this, RemainingMesh, Materials, INDEX_NONE);
	if (!NewMesh)
		return false;

	FBackdropCutEntry& Entry = CutHistory.Emplace_GetRef();
	Entry.PreviousMesh = std::move(BackdropMesh);
	Entry.bWasVisible = bWasVisible;
	BackdropMesh = std::move(NewMesh);
	Mesh->SetStaticMesh(BackdropMesh.get());
	Mesh->SetMaterial(0, BackdropMaterial);
	Mesh->SetVisibility(true);
	return true;
}

// 가장 최근 배경판 절삭을 되돌려 이전 배경판 메시와 가시성을 복원한다.
void APhotoPuzzleBackdrop::UndoPhotoCut()
{
	if (CutHistory.IsEmpty() || !Mesh)
		return;

	FBackdropCutEntry Previous = std::move(CutHistory.Last());
	CutHistory.Pop();
	Mesh->SetStaticMesh(Previous.PreviousMesh.get());
	BackdropMesh = std::move(Previous.PreviousMesh);
	if (BackdropMesh && BackdropMaterial)
		Mesh->SetMaterial(0, BackdropMaterial);
	Mesh->SetVisibility(Previous.bWasVisible);
}

// 만료된 리와인드 이벤트에 대응하는 가장 오래된 배경판 절삭 기록을 정리한다.
void APhotoPuzzleBackdrop::DiscardOldestPhotoCut()
{
	if (!CutHistory.IsEmpty())
		CutHistory.RemoveAt(0);
}

APhotoPuzzleExit::APhotoPuzzleExit()
{
	PrimaryActorTick.bCanEverTick = true;

	auto* Box = CreateDefaultSubobject<UBoxComponent>("ExitBox");
	SetRootComponent(Box);
	Box->BoxExtent = FVector(65.0f, 120.0f, 120.0f);
	Box->SetCollisionProfileName(FName("Trigger"));
	Box->SetCollisionResponseToAllChannels(ECR_Ignore);
	Box->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
	Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);

	// 텔레포터 FBX 메시 3종 (본체, 발판 매트, 옆 박스). 정면은 +X, 바닥은 로컬 Z = -120
	TeleporterMesh = CreateDefaultSubobject<UStaticMeshComponent>("TeleporterMesh");
	TeleporterMesh->SetupAttachment(Box);
	TeleporterMesh->SetMobility(EComponentMobility::Static);
	TeleporterMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -120.0f));
	TeleporterMesh->SetCollisionProfileName(FName("BlockAll"));

	TeleporterMatMesh = CreateDefaultSubobject<UStaticMeshComponent>("TeleporterMatMesh");
	TeleporterMatMesh->SetupAttachment(Box);
	TeleporterMatMesh->SetMobility(EComponentMobility::Static);
	TeleporterMatMesh->SetRelativeLocation(FVector(108.0f, 0.0f, -120.0f));
	TeleporterMatMesh->SetCollisionProfileName(FName("NoCollision"));

	TeleporterBoxMesh = CreateDefaultSubobject<UStaticMeshComponent>("TeleporterBoxMesh");
	TeleporterBoxMesh->SetupAttachment(Box);
	TeleporterBoxMesh->SetMobility(EComponentMobility::Static);
	TeleporterBoxMesh->SetRelativeLocation(FVector(-12.0f, 92.0f, -120.0f));
	TeleporterBoxMesh->SetCollisionProfileName(FName("BlockAll"));

	UStaticMesh* Cube = UAssetManager::GetAssetByPath<UStaticMesh>("Cube");
	UMaterial* MarkerMaterial = nullptr;
	if (const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial"))
	{
		MarkerMaterial = UMaterial::CreateInstance(Base);
		MarkerMaterial->BaseColor = FVector4(0.1f, 0.85f, 0.65f, 1.0f);
		MarkerMaterial->ShadingModel = EMaterialShadingModel::Unlit;
	}
	const auto AddMarker = [&](const char* Name, const FVector& Location, const FVector& Scale) -> UStaticMeshComponent*
	{
		auto* Mesh = CreateDefaultSubobject<UStaticMeshComponent>(Name);
		Mesh->SetupAttachment(Box);
		Mesh->SetRelativeLocation(Location);
		Mesh->SetRelativeScale3D(Scale);
		Mesh->SetStaticMesh(Cube);
		Mesh->SetMaterial(0, MarkerMaterial);
		Mesh->SetCollisionProfileName(FName("NoCollision"));
		return Mesh;
	};
	LeftPost = AddMarker("LeftPost", FVector(0, -130, 5), FVector(0.3f, 0.2f, 2.5f));
	RightPost = AddMarker("RightPost", FVector(0, 130, 5), FVector(0.3f, 0.2f, 2.5f));
	Lintel = AddMarker("Lintel", FVector(0, 0, 140), FVector(0.3f, 2.8f, 0.2f));

	Interactable = CreateDefaultSubobject<UInteractableComponent>("Interactable");
	Interactable->Kind = EInteractableKind::Generic;
	Interactable->DisplayName = "";
	Interactable->ActionLabel = "순간이동";
	Interactable->MaxInteractDistance = 320.0f;

	Cuttable = CreateDefaultSubobject<UPhotoCuttableComponent>("PhotoCuttable");
	Cuttable->bCanBeCut = true;
	Cuttable->bCanBeCaptured = false;
	Cuttable->CutMode = EPhotoCutMode::Auto;
	Cuttable->SetTargetMeshComponent(TeleporterMesh);

	DamagedParticles = CreateDefaultSubobject<UParticleSystemComponent>("TeleporterDamagedFX");
	DamagedParticles->SetupAttachment(Box);
	DamagedParticles->SetRelativeLocation(FVector(0.0f, 0.0f, 15.0f));
	DamagedParticles->SetRelativeScale3D(FVector(2.2f, 2.2f, 2.2f));
	DamagedParticles->SetMobility(EComponentMobility::Movable);
	DamagedParticles->SetAutoActivate(false);
	DamagedParticles->SetVisibility(false);

	ActiveParticles = CreateDefaultSubobject<UParticleSystemComponent>("TeleporterActiveFX");
	ActiveParticles->SetupAttachment(Box);
	ActiveParticles->SetRelativeLocation(FVector(-25.0f, 0.0f, 38.0f));
	ActiveParticles->SetMobility(EComponentMobility::Movable);
	ActiveParticles->SetAutoActivate(false);
	ActiveParticles->SetVisibility(false);

	ApplyTeleporterVisuals();
}

void APhotoPuzzleExit::PostConstruct()
{
	Super::PostConstruct();
	ApplyTeleporterVisuals();
}

void APhotoPuzzleExit::ApplyTeleporterVisuals()
{
	UStaticMesh* Body = bUseTeleporterMesh
		? UAssetManager::GetAssetByPath<UStaticMesh>("Models/Teleporter/Teleporter_Static.fbx.bin")
		: nullptr;
	const bool bShowFbx = Body != nullptr;

	if (TeleporterMesh)
	{
		TeleporterMesh->SetStaticMesh(Body);
		TeleporterMesh->SetVisibility(bShowFbx);
		if (bShowFbx && TeleporterMesh->GetNumMaterials() > 5)
		{
			if (!TeleporterScreenMat)
			{
				if (const auto* Base = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial"))
				{
					TeleporterScreenMat = UMaterial::CreateInstance(Base);
					TeleporterScreenMat->ShadingModel = EMaterialShadingModel::Unlit;
				}
			}
			if (TeleporterScreenMat)
				TeleporterMesh->SetMaterial(5, TeleporterScreenMat);
		}
	}
	if (TeleporterMatMesh)
	{
		UStaticMesh* Mat = bShowFbx
			? UAssetManager::GetAssetByPath<UStaticMesh>("Models/Teleporter/Teleporter_Mat_Static.fbx.bin")
			: nullptr;
		TeleporterMatMesh->SetStaticMesh(Mat);
		TeleporterMatMesh->SetVisibility(Mat != nullptr);
	}
	if (TeleporterBoxMesh)
	{
		UStaticMesh* SideBox = bShowFbx
			? UAssetManager::GetAssetByPath<UStaticMesh>("Models/Teleporter/Teleporter_Box_Static.fbx.bin")
			: nullptr;
		TeleporterBoxMesh->SetStaticMesh(SideBox);
		TeleporterBoxMesh->SetVisibility(SideBox != nullptr);
	}

	for (UStaticMeshComponent* Fallback : {LeftPost, RightPost, Lintel})
		if (Fallback)
			Fallback->SetVisibility(!bShowFbx);

	RefreshPowerVisual();
}

bool APhotoPuzzleExit::IsPowered() const
{
	if (bDamaged || bCompletelyRemoved)
		return false;
	return !bRequiresPower || ActivePowerSources.Num() >= std::max(1, RequiredPowerSources);
}

void APhotoPuzzleExit::SetPowerSourceState(const FString& SourceName, bool bPowered)
{
	const int32 Idx = ActivePowerSources.Find(SourceName);
	if (bPowered && Idx == INDEX_NONE)
		ActivePowerSources.Add(SourceName);
	else if (!bPowered && Idx != INDEX_NONE)
		ActivePowerSources.RemoveAt(Idx);
	RefreshPowerVisual();
}

EMaterialRenderStyle APhotoPuzzleExit::ResolveParticleRenderStyle() const
{
	if (TeleporterMesh)
	{
		if (TeleporterMesh->PhotoRenderStyle != EMaterialRenderStyle::Default)
			return TeleporterMesh->PhotoRenderStyle;
		for (int32 Slot = 0; Slot < TeleporterMesh->GetNumMaterials(); ++Slot)
		{
			if (const UMaterial* Mat = TeleporterMesh->GetMaterial(Slot))
			{
				if (Mat->RenderStyle != EMaterialRenderStyle::Default)
					return Mat->RenderStyle;
			}
		}
	}
	return EMaterialRenderStyle::Default;
}

void APhotoPuzzleExit::SyncParticleRenderStyle()
{
	const EMaterialRenderStyle Style = ResolveParticleRenderStyle();
	if (ActiveParticles)
		ActiveParticles->PhotoRenderStyle = Style;
	if (DamagedParticles)
		DamagedParticles->PhotoRenderStyle = Style;
}

void APhotoPuzzleExit::RefreshPowerVisual()
{
	const bool bUnlocked = IsPowered();
	if (TeleporterScreenMat)
	{
		if (bDamaged || bCompletelyRemoved)
			TeleporterScreenMat->BaseColor = FVector4(0.08f, 0.08f, 0.09f, 1.0f);
		else
			TeleporterScreenMat->BaseColor = bUnlocked
				? FVector4(0.42f, 0.88f, 0.98f, 1.0f)
				: FVector4(0.45f, 0.10f, 0.14f, 1.0f);
		TeleporterScreenMat->SyncLegacyStates();
	}
	if (Interactable && !bReached)
	{
		if (bCompletelyRemoved)
		{
			Interactable->bInteractable = false;
		}
		else if (bDamaged)
		{
			Interactable->ActionLabel = "Teleporter Broken";
			Interactable->bInteractable = false;
		}
		else if (bUnlocked)
		{
			Interactable->ActionLabel = NextMapPath.empty() ? "순간이동 (스테이지 완료)" : "순간이동";
			Interactable->bInteractable = true;
		}
		else
		{
			Interactable->ActionLabel = "순간이동기 잠김 (전원 " +
				std::to_string(ActivePowerSources.Num()) + "/" +
				std::to_string(std::max(1, RequiredPowerSources)) + ")";
			Interactable->bInteractable = true;
		}
	}
	if (ActiveParticles && GetWorld())
	{
		SyncParticleRenderStyle();
		const bool bShouldShowActiveFX = bUnlocked && !bReached;
		if (bShouldShowActiveFX)
		{
			if (!ActiveParticles->GetTemplate())
			{
				if (UParticleSystem* FX = UAssetManager::LoadParticleSystem("Engine/Particles/TeleporterActive.particle"))
					ActiveParticles->SetTemplate(FX);
			}
			if (!ActiveParticles->IsRegistered())
				ActiveParticles->RegisterComponent();
			ActiveParticles->SetVisibility(true);
			if (!ActiveParticles->IsActive() || ActiveParticles->GetEmitterInstances().IsEmpty())
				ActiveParticles->Activate(true);
			else
				ActiveParticles->SetComponentTickEnabled(true);
		}
		else
		{
			ActiveParticles->Deactivate();
			ActiveParticles->ResetParticles();
			ActiveParticles->SetVisibility(false);
		}
	}
}

void APhotoPuzzleExit::BeginPlay()
{
	Super::BeginPlay();
	bReached = false;
	bTransitioning = false;
	bDamaged = false;
	bCompletelyRemoved = false;
	TransitionElapsed = 0.0f;
	ActivePowerSources.Reset();
	ApplyTeleporterVisuals();
	if (Cuttable)
	{
		Cuttable->bCanBeCut = true;
		Cuttable->bCanBeCaptured = false;
		Cuttable->CutMode = EPhotoCutMode::Auto;
		Cuttable->SetTargetMeshComponent(TeleporterMesh);
		Cuttable->OnCutStateChanged = [this](bool bInCut, bool bInCompletelyRemoved)
		{
			OnCutStateChanged(bInCut, bInCompletelyRemoved);
		};
	}
	Cast<UBoxComponent>(GetRootComponent())->OnComponentBeginOverlap.AddDynamic(this, &APhotoPuzzleExit::HandleBeginOverlap);
}

void APhotoPuzzleExit::OnCutStateChanged(bool bInCut, bool bInCompletelyRemoved)
{
	bDamaged = bInCut;
	bCompletelyRemoved = bInCompletelyRemoved;

	if (TeleporterMatMesh)
		TeleporterMatMesh->SetVisibility(!bCompletelyRemoved && TeleporterMatMesh->GetStaticMesh() != nullptr);
	if (TeleporterBoxMesh)
	{
		const bool bShowSide = !bCompletelyRemoved && TeleporterBoxMesh->GetStaticMesh() != nullptr;
		TeleporterBoxMesh->SetVisibility(bShowSide);
		TeleporterBoxMesh->SetCollisionProfileName(bShowSide ? FName("BlockAll") : FName("NoCollision"));
	}

	if (DamagedParticles)
	{
		SyncParticleRenderStyle();
		if (bDamaged && !bCompletelyRemoved)
		{
			if (!DamagedParticles->GetTemplate())
			{
				if (UParticleSystem* FX = UAssetManager::LoadParticleSystem("Engine/Particles/BatteryDamaged.particle"))
					DamagedParticles->SetTemplate(FX);
			}
			if (!DamagedParticles->IsRegistered())
				DamagedParticles->RegisterComponent();
			DamagedParticles->SetVisibility(true);
			DamagedParticles->Activate(true);
		}
		else
		{
			DamagedParticles->Deactivate();
			DamagedParticles->ResetParticles();
			DamagedParticles->SetVisibility(false);
		}
	}

	RefreshPowerVisual();
}

void APhotoPuzzleExit::EndPlay()
{
	if (ActiveParticles)
	{
		ActiveParticles->Deactivate();
		ActiveParticles->ResetParticles();
		ActiveParticles->SetVisibility(false);
	}
	Cast<UBoxComponent>(GetRootComponent())->OnComponentBeginOverlap.RemoveAll(this);
	Super::EndPlay();
}

void APhotoPuzzleExit::HandleBeginOverlap(UPrimitiveComponent*, AActor* OtherActor, UPrimitiveComponent* OtherComponent)
{
	if (bRequireInteractToExit)
		return;
	UWorld* World = GetWorld();
	APawn* Player = World ? World->GetPlayerPawn() : nullptr;
	if (!Player || OtherActor != Player || OtherComponent != Player->GetRootComponent())
		return;
	TriggerExit();
}

void APhotoPuzzleExit::TriggerExit()
{
	UWorld* World = GetWorld();
	if (bReached || !World)
		return;
	if (!IsPowered())
	{
		KRS_LOG(Info, "[PhotoPuzzle] Teleporter locked: power {}/{}", ActivePowerSources.Num(), RequiredPowerSources);
		return;
	}
	bReached = true;
	RefreshPowerVisual();
	PhotoAudio::PlayOneShot(World, PhotoAudio::EEvent::PortalEnter);
	if (Interactable)
	{
		Interactable->SetHighlighted(false);
		Interactable->bInteractable = false;
	}
	auto* PC = Cast<APhotoPuzzlePlayerController>(World->GetPlayerController());
	auto* Char = Cast<APhotoPuzzleCharacter>(World->GetPlayerPawn());
	if (PC)
		PC->SetRewindEnabled(false);

	KRS_LOG(Info, "[PhotoPuzzle] Exit reached (NextMap='{}')", NextMapPath);

	// 원작 텔레포터 연출: 둥근 창으로 부드럽게 접근 줌인 + 화면 밝아짐 페이드 -> 다음 스테이지 전환
	if (!NextMapPath.empty() && PC && Char && Char->CapsuleComponent)
	{
		bTransitioning = true;
		TransitionElapsed = 0.0f;
		PC->SetIgnoreMoveInput(true);
		PC->SetIgnoreLookInput(true);
		if (Char->CharacterMovementComponent)
			Char->CharacterMovementComponent->StopMovementImmediately();

		TransitionStartLoc = Char->CapsuleComponent->GetWorldLocation();
		TransitionStartRot = PC->ControlRotation;

		const FTransform ExitT = GetComponentWorldTransform(*GetRootComponent());
		const FVector FrontDir = ExitT.Rotation.RotateVector(XAxisVector);
		TransitionGoalLoc = ExitT.Location + FrontDir * 72.0f;
		TransitionGoalLoc.Z = TransitionStartLoc.Z;
		const FVector LookDir = (ExitT.Location + FVector(0.0f, 0.0f, 45.0f) - (TransitionGoalLoc + FVector(0.0f, 0.0f, 65.0f))).GetSafeNormal();
		TransitionGoalRot.LookDirection(LookDir);
		return;
	}

	auto* Notice = NewObject<UUserWidget>();
	auto* Canvas = NewObject<UCanvasPanel>(Notice);
	auto* Message = NewObject<UTextBlock>(Canvas);
	FString LocalClearMessage = ClearMessage;
	if (LocalClearMessage == "Exit reached") LocalClearMessage = "순간이동기에 도착했습니다.";
	else if (LocalClearMessage == "Stage 1-1 Cleared!") LocalClearMessage = "스테이지 1-1 완료";
	else if (LocalClearMessage == "Stage 5 Cleared!") LocalClearMessage = "스테이지 5 완료";
	else if (LocalClearMessage == "Stage 6 Cleared!") LocalClearMessage = "스테이지 6 완료";
	Message->SetText(LocalClearMessage.empty() ? "순간이동기에 도착했습니다." : LocalClearMessage);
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

void APhotoPuzzleExit::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!bTransitioning)
		return;
	UWorld* World = GetWorld();
	if (!World)
		return;

	TransitionElapsed += std::clamp(DeltaTime, 0.0f, 0.1f);
	const float Dur = std::max(TransitionDuration, 0.35f);
	const float T = std::clamp(TransitionElapsed / Dur, 0.0f, 1.0f);
	const float Alpha = T * T * (3.0f - 2.0f * T);

	auto* PC = Cast<APhotoPuzzlePlayerController>(World->GetPlayerController());
	auto* Char = Cast<APhotoPuzzleCharacter>(World->GetPlayerPawn());
	if (PC && Char && Char->CapsuleComponent)
	{
		const FVector CurLoc = TransitionStartLoc + (TransitionGoalLoc - TransitionStartLoc) * Alpha;
		const FRotator CurRot(
			LerpAngle(TransitionStartRot.Pitch, TransitionGoalRot.Pitch, Alpha),
			LerpAngle(TransitionStartRot.Yaw, TransitionGoalRot.Yaw, Alpha),
			0.0f);
		Char->CapsuleComponent->SetWorldLocationAndRotation(CurLoc, FRotator(0.0f, CurRot.Yaw, 0.0f), false);
		PC->ControlRotation = CurRot;
	}

	if (TransitionElapsed >= Dur)
	{
		bTransitioning = false;
		if (GEngine && !NextMapPath.empty())
		{
			KRS_LOG(Info, "[PhotoPuzzle] Teleporter traveling to {}", NextMapPath);
			GArrivedByTeleporter = true;
			GEngine->SetClientTravel(World, FURL(NextMapPath));
		}
	}
}
