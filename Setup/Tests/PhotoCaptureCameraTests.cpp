#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoAsset.h"
#include "Gameplay/PhotoPuzzle/PhotoBackdropCapture.h"
#include "Gameplay/PhotoPuzzle/PhotoCaptureCameraMath.h"
#include "Gameplay/PhotoPuzzle/PhotoCuttableComponent.h"
#include "Gameplay/PhotoPuzzle/PhotoProtection.h"
#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Actor/PortalActor.h"
#include "GameFramework/Actor/StaticMeshActor.h"
#include "Physics/BodySetup.h"
#include "Physics/PhysScene.h"
#include "Physics/PhysicsSystem.h"
#include "Render/GeometryGenerator.h"
#include "Render/StaticMeshClipping.h"
#include "Render/Texture2D.h"
#include "ConcaveMeshFixtures.h"
#include <PxPhysicsAPI.h>

#include <cmath>
#include <filesystem>
#include <iostream>
#include <limits>

namespace
{
namespace fs = std::filesystem;

bool Check(bool bPassed, const char* Message)
{
	if (!bPassed)
		std::cerr << "[FAIL] " << Message << '\n';
	return bPassed;
}

bool NearEqual(float A, float B, float Eps = 1e-3f)
{
	return std::abs(A - B) <= Eps;
}

bool VecNearEqual(const FVector& A, const FVector& B, float Eps = 1e-2f)
{
	return NearEqual(A.X, B.X, Eps) && NearEqual(A.Y, B.Y, Eps) && NearEqual(A.Z, B.Z, Eps);
}

bool PointInsideFrustum(const FFrustumPlanes& Volume, const FVector& P, float Eps = 1e-2f)
{
	for (int32 i = 0; i < 6; ++i)
	{
		const float Dist = FVector::Dot(Volume.Planes[i].Normal, P) + Volume.Planes[i].Distance;
		if (Dist < -Eps)
			return false;
	}
	return true;
}

FStaticMeshData MakeClosedCube(float Size = 100.0f)
{
	TUniquePtr<FStaticMeshData> Cube = FGeometryGenerator::CreateCube(Size, FVector4(1, 1, 1, 1));
	Cube->MaterialSlots.Add({"Shell"});
	Cube->Sections.Add({0, static_cast<uint32>(Cube->Indices.Num()), 0});
	return std::move(*Cube);
}

TArray<FVector> MakeBoxHull(const FVector& Min, const FVector& Max)
{
	TArray<FVector> Hull;
	Hull.Add(FVector(Min.X, Min.Y, Min.Z));
	Hull.Add(FVector(Max.X, Min.Y, Min.Z));
	Hull.Add(FVector(Max.X, Max.Y, Min.Z));
	Hull.Add(FVector(Min.X, Max.Y, Min.Z));
	Hull.Add(FVector(Min.X, Min.Y, Max.Z));
	Hull.Add(FVector(Max.X, Min.Y, Max.Z));
	Hull.Add(FVector(Max.X, Max.Y, Max.Z));
	Hull.Add(FVector(Min.X, Max.Y, Max.Z));
	return Hull;
}

FFrustumPlanes MakeBoxVolume(const FVector& Min, const FVector& Max)
{
	FFrustumPlanes Vol;
	Vol.Planes[0] = {FVector(1.0f, 0.0f, 0.0f), -Min.X};
	Vol.Planes[1] = {FVector(-1.0f, 0.0f, 0.0f), Max.X};
	Vol.Planes[2] = {FVector(0.0f, 1.0f, 0.0f), -Min.Y};
	Vol.Planes[3] = {FVector(0.0f, -1.0f, 0.0f), Max.Y};
	Vol.Planes[4] = {FVector(0.0f, 0.0f, 1.0f), -Min.Z};
	Vol.Planes[5] = {FVector(0.0f, 0.0f, -1.0f), Max.Z};
	return Vol;
}

FStaticMeshData MakeOpenQuad(float HalfSize = 100.0f)
{
	FStaticMeshData Quad;
	Quad.MaterialSlots.Add({"Plane"});
	ConcaveMeshFixtures::AddQuadWithPlanarUV(
		Quad,
		FVector(-HalfSize, -HalfSize, 0.0f),
		FVector(HalfSize, -HalfSize, 0.0f),
		FVector(HalfSize, HalfSize, 0.0f),
		FVector(-HalfSize, HalfSize, 0.0f));
	Quad.Sections.Add({0, static_cast<uint32>(Quad.Indices.Num()), 0});
	Quad.AABB = {FVector(-HalfSize, -HalfSize, 0.0f), FVector(HalfSize, HalfSize, 0.0f)};
	return Quad;
}
}

int main()
{
	bool bPassed = true;

	// 1. Cropped vertical FOV matches FrameHeightOnScreen = 0.8 (independent analytical value)
	{
		// 2 * atan(0.8 * tan(30 deg)) in degrees = 49.583506...
		const float ExpectedFov = 49.583506f;
		const float ActualFov = PhotoCaptureCameraMath::ComputeCroppedVerticalFovDeg(60.0f, 0.8f);
		bPassed &= Check(NearEqual(ActualFov, ExpectedFov, 1e-3f),
			"ComputeCroppedVerticalFovDeg(60, 0.8) must match 2*atan(0.8*tan(30 deg))");

		// Custom VF scene FOVs (e.g. 73 deg, 54 deg)
		const float Expected73 = 2.0f * std::atan(0.8f * std::tan(73.0f * 0.5f * (3.14159265358979323846f / 180.0f))) * (180.0f / 3.14159265358979323846f);
		const float Actual73 = PhotoCaptureCameraMath::ComputeCroppedVerticalFovDeg(73.0f, 0.8f);
		bPassed &= Check(NearEqual(Actual73, Expected73, 1e-3f),
			"ComputeCroppedVerticalFovDeg(73, 0.8) must scale proportionally for custom CaptureFOV");
	}

	// 2. Aspect presets, custom clamping, and capture resolution
	{
		bPassed &= Check(NearEqual(PhotoCaptureCameraMath::ResolveAspectRatio(0, 2.0f), 1.5f),
			"Preset 0 (3:2) must resolve to 1.5");
		bPassed &= Check(NearEqual(PhotoCaptureCameraMath::ResolveAspectRatio(1, 2.0f), 0.75f),
			"Preset 1 (3:4) must resolve to 0.75");
		bPassed &= Check(NearEqual(PhotoCaptureCameraMath::ResolveAspectRatio(2, 0.1f), 0.25f),
			"Custom aspect below 0.25 must clamp to 0.25");
		bPassed &= Check(NearEqual(PhotoCaptureCameraMath::ResolveAspectRatio(2, 9.0f), 4.0f),
			"Custom aspect above 4.0 must clamp to 4.0");

		uint32 W = 0, H = 0;
		PhotoCaptureCameraMath::ComputeCaptureResolution(1024, 1.5f, W, H);
		bPassed &= Check(W == 1024 && H == 683,
			"1024 at 3:2 must compute 1024x683");

		PhotoCaptureCameraMath::ComputeCaptureResolution(1024, 0.75f, W, H);
		bPassed &= Check(W == 1024 && H == 1365,
			"1024 at 3:4 must compute 1024x1365");

		PhotoCaptureCameraMath::ComputeCaptureResolution(64, 1.5f, W, H);
		bPassed &= Check(W == 128 && H == 85,
			"Width below 128 must clamp to 128");
	}

	// 3. Output asset path extension & normalization
	{
		bPassed &= Check(PhotoCaptureCameraMath::EnsurePhotoAssetExtension(" .\\Content\\PhotoPuzzle\\Bridge ") == "Content/PhotoPuzzle/Bridge.kphoto",
			"EnsurePhotoAssetExtension should normalize and append .kphoto");
		bPassed &= Check(PhotoCaptureCameraMath::EnsurePhotoAssetExtension("Content/PhotoPuzzle/Bridge.kphoto") == "Content/PhotoPuzzle/Bridge.kphoto",
			"EnsurePhotoAssetExtension should preserve existing .kphoto suffix");
		bPassed &= Check(PhotoCaptureCameraMath::EnsurePhotoAssetExtension("") == "",
			"EnsurePhotoAssetExtension should keep empty path empty");
	}

	// 4. Frustum corners & volume planes consistency under arbitrary pose
	{
		const FVector CamLoc(120.0f, -45.0f, 210.0f);
		const FRotator CamRot(-15.0f, 35.0f, 10.0f);
		const float Aspect = 1.5f;
		const float NearClip = 15.0f;
		const float MaxDepth = 800.0f;
		const float VFov = PhotoCaptureCameraMath::ComputeCroppedVerticalFovDeg(60.0f, 0.8f);

		const FMinimalViewInfo POV = PhotoCaptureCameraMath::BuildCaptureView(
			CamLoc, CamRot, Aspect, NearClip, 100000.0f, VFov);
		const FMatrix ViewProj = POV.CalculateViewMatrix() * POV.CalculateProjectionMatrix();
		const FFrustumPlanes WorldVol = PhotoCaptureCameraMath::BuildWorldCaptureVolume(POV, MaxDepth);

		FVector Corners[8];
		PhotoCaptureCameraMath::ComputeFrustumCornersWorld(
			CamLoc, CamRot, Aspect, NearClip, MaxDepth, VFov, Corners);

		const FVector Forward = CamRot.Quaternion().GetForwardVector();
		const float ExpectedNdcX[4] = {-1.0f, 1.0f, 1.0f, -1.0f};
		const float ExpectedNdcY[4] = {1.0f, 1.0f, -1.0f, -1.0f};
		for (int32 i = 0; i < 8; ++i)
		{
			const float ExpectedDepth = (i < 4) ? NearClip : MaxDepth;
			const float DepthAlongForward = FVector::Dot(Corners[i] - CamLoc, Forward);
			bPassed &= Check(NearEqual(DepthAlongForward, ExpectedDepth, 0.05f),
				"Frustum corner depth along camera forward must match NearClip / CaptureMaxDepth");

			const FVector4 Clip = FVector4(Corners[i], 1.0f) * ViewProj;
			const float NdcX = Clip.X / Clip.W;
			const float NdcY = Clip.Y / Clip.W;
			bPassed &= Check(NearEqual(NdcX, ExpectedNdcX[i % 4], 1e-3f) &&
				NearEqual(NdcY, ExpectedNdcY[i % 4], 1e-3f),
				"Frustum corner must project to exact NDC corner (-1/+1, +1/-1)");
		}

		const FVector CenterMid = CamLoc + Forward * 400.0f;
		const FVector BeforeNear = CamLoc + Forward * (NearClip - 2.0f);
		const FVector BeyondFar = CamLoc + Forward * (MaxDepth + 2.0f);
		const FVector RightOut = CenterMid + CamRot.Quaternion().GetRightVector() * 1000.0f;
		bPassed &= Check(PointInsideFrustum(WorldVol, CenterMid) &&
			!PointInsideFrustum(WorldVol, BeforeNear) &&
			!PointInsideFrustum(WorldVol, BeyondFar) &&
			!PointInsideFrustum(WorldVol, RightOut),
			"WorldCaptureVolume must accept interior points and reject outside near/far/lateral points");
	}

	// 5. Non-destructive piece extraction & filtering (bPhotoCaptureTarget & PhotoProtection::CanCapture)
	{
		const FVector CamLoc(0.0f, 0.0f, 100.0f);
		const FRotator CamRot(0.0f, 0.0f, 0.0f);
		const float Aspect = 1.5f;
		const float NearClip = 10.0f;
		const float MaxDepth = 600.0f;
		const float VFov = PhotoCaptureCameraMath::ComputeCroppedVerticalFovDeg(60.0f, 0.8f);
		const FMinimalViewInfo POV = PhotoCaptureCameraMath::BuildCaptureView(
			CamLoc, CamRot, Aspect, NearClip, 100000.0f, VFov);
		const FFrustumPlanes WorldVol = PhotoCaptureCameraMath::BuildWorldCaptureVolume(POV, MaxDepth);
		const FTransform Anchor(CamRot.Quaternion(), CamLoc);
		const FMatrix WorldToAnchor = Anchor.GetLocalMatrix().Inverse();

		const FStaticMeshData SourceCube = MakeClosedCube(100.0f);
		const uint32 OriginalVertCount = static_cast<uint32>(SourceCube.Vertices.Num());
		const uint32 OriginalIdxCount = static_cast<uint32>(SourceCube.Indices.Num());
		const FVector OriginalV0 = SourceCube.Vertices[0].Position;

		FBodyInstance SourceBody;
		SourceBody.CollisionEnabled = ECollisionEnabled::QueryAndPhysics;
		SourceBody.MassInKgOverride = 25.0f;
		SourceBody.bSimulatePhysics = true;

		PhotoCaptureCameraMath::FPhotoCaptureCandidate Candidate;
		Candidate.SourceMesh = &SourceCube;
		Candidate.LocalBounds = SourceCube.AABB;
		Candidate.BoxToWorld = FTransform(FQuat::Identity(), FVector(300.0f, 0.0f, 100.0f), FVector(1.0f, 1.0f, 1.0f));
		Candidate.MeshToWorld = Candidate.BoxToWorld.GetLocalMatrix();
		Candidate.BoxExtent = FVector(50.0f, 50.0f, 50.0f);
		Candidate.Mobility = EComponentMobility::Movable;
		Candidate.Body = &SourceBody;
		Candidate.bBodyValid = true;
		Candidate.bSimulatePhysics = true;
		Candidate.bPhotoCaptureTarget = true;
		Candidate.bCanCapture = true;
		Candidate.bShownInGame = true;

		// 5a. Eligible target extracts piece without mutating source
		FPhotoPuzzlePiece Piece;
		FString Err;
		const auto StatusOk = PhotoCaptureCameraMath::ExtractPieceNonDestructive(
			Candidate, Anchor, WorldToAnchor, WorldVol, Piece, &Err);
		bPassed &= Check(StatusOk == PhotoCaptureCameraMath::EPhotoExtractStatus::Extracted,
			"Eligible bPhotoCaptureTarget=true candidate inside frustum must extract");
		bPassed &= Check(Piece.CapturedSolid != nullptr && !Piece.CapturedMesh.Vertices.IsEmpty() &&
			Piece.bPhotoCaptureTarget && Piece.Mobility == EComponentMobility::Movable &&
			Piece.PhysicsSettings != nullptr && Piece.PhysicsSettings->bSimulatePhysics &&
			NearEqual(Piece.PhysicsSettings->MassInKgOverride, 25.0f),
			"Extracted piece must preserve solid, mesh, mobility, and physics settings");
		bPassed &= Check(VecNearEqual(Piece.BoxInPhoto.Location, FVector(300.0f, 0.0f, 0.0f)),
			"Extracted piece BoxInPhoto must be relative to Anchor");
		bPassed &= Check(static_cast<uint32>(SourceCube.Vertices.Num()) == OriginalVertCount &&
			static_cast<uint32>(SourceCube.Indices.Num()) == OriginalIdxCount &&
			VecNearEqual(SourceCube.Vertices[0].Position, OriginalV0),
			"Source mesh must remain completely unmodified after non-destructive extraction");

		// 5b. bPhotoCaptureTarget = false must be excluded
		{
			auto NonTarget = Candidate;
			NonTarget.bPhotoCaptureTarget = false;
			FPhotoPuzzlePiece IgnoredPiece;
			bPassed &= Check(PhotoCaptureCameraMath::ExtractPieceNonDestructive(
				NonTarget, Anchor, WorldToAnchor, WorldVol, IgnoredPiece) == PhotoCaptureCameraMath::EPhotoExtractStatus::Excluded,
				"Candidate with bPhotoCaptureTarget=false must be excluded");
		}

		// 5c. PhotoProtection::CanCapture integration
		{
			AActor ProtectedActor;
			auto* Prot = Cast<UPhotoProtectionComponent>(
				ProtectedActor.AddComponent(UPhotoProtectionComponent::StaticClass(), NAME_None, false));
			bPassed &= Check(Prot != nullptr && !PhotoProtection::CanCapture(&ProtectedActor),
				"Actor with default UPhotoProtectionComponent must have CanCapture==false");

			auto Blocked = Candidate;
			Blocked.bCanCapture = PhotoProtection::CanCapture(&ProtectedActor);
			FPhotoPuzzlePiece IgnoredPiece;
			bPassed &= Check(PhotoCaptureCameraMath::ExtractPieceNonDestructive(
				Blocked, Anchor, WorldToAnchor, WorldVol, IgnoredPiece) == PhotoCaptureCameraMath::EPhotoExtractStatus::Excluded,
				"Candidate blocked by PhotoProtection::CanCapture must be excluded");

			Prot->bBlockCapture = false;
			bPassed &= Check(PhotoProtection::CanCapture(&ProtectedActor),
				"Actor with bBlockCapture=false must allow CanCapture==true");
		}

		// 5d. Outside CaptureMaxDepth must return Outside
		{
			auto FarTarget = Candidate;
			FarTarget.BoxToWorld = FTransform(FQuat::Identity(), FVector(1200.0f, 0.0f, 100.0f), FVector(1.0f, 1.0f, 1.0f));
			FarTarget.MeshToWorld = FarTarget.BoxToWorld.GetLocalMatrix();
			FPhotoPuzzlePiece OutsidePiece;
			bPassed &= Check(PhotoCaptureCameraMath::ExtractPieceNonDestructive(
				FarTarget, Anchor, WorldToAnchor, WorldVol, OutsidePiece) == PhotoCaptureCameraMath::EPhotoExtractStatus::Outside,
				"Candidate beyond CaptureMaxDepth must return Outside");
		}

		// 6. Full .kphoto save/load round-trip with extracted piece + backdrop mesh
		const fs::path TempDir = fs::temp_directory_path() / "KurisuPhotoCaptureCameraTests";
		std::error_code Ec;
		fs::remove_all(TempDir, Ec);
		fs::create_directories(TempDir, Ec);

		FPhotoAssetData Asset;
		Asset.Aspect = Aspect;
		Asset.NearClip = NearClip;
		Asset.CaptureMaxDepth = MaxDepth;
		Asset.bIncludeBackdrop = true;
		Asset.ThumbnailPath = "Content/PhotoPuzzle/CamTest.png";
		Asset.BackdropTexturePath = "Content/PhotoPuzzle/CamTest_Backdrop.png";
		Asset.PhotoToClip = Anchor.GetLocalMatrix() * (POV.CalculateViewMatrix() * POV.CalculateProjectionMatrix());
		Asset.VolumeInPhoto = PhotoAsset::ToLocalVolume(WorldVol, Anchor.GetLocalMatrix());
		const FVector LocalForward = WorldToAnchor.TransformVector(CamRot.Quaternion().GetForwardVector()).GetSafeNormal();
		Asset.BackdropMesh = PhotoAsset::BuildBackdropMeshData(Asset.PhotoToClip, LocalForward, MaxDepth);
		Asset.Pieces.Add(Piece);

		const fs::path OutFile = TempDir / "CamTest.kphoto";
		FPhotoAssetData Loaded;
		bPassed &= Check(PhotoAsset::SaveToFile(Asset, OutFile.string(), &Err) &&
			PhotoAsset::LoadFromFile(OutFile.string(), Loaded, &Err) &&
			Loaded.Pieces.Num() == 1 &&
			Loaded.BackdropMesh.Vertices.Num() == 4 &&
			Loaded.Pieces[0].CapturedSolid != nullptr,
			"Baked camera photo asset must round-trip cleanly through PhotoAsset::SaveToFile/LoadFromFile");

		fs::remove_all(TempDir, Ec);
	}

	// 7. Concave mesh non-destructive extraction with separate MeshInBox local transform & repeat orthogonal cut
	{
		const FVector CamLoc(0.0f, 0.0f, 100.0f);
		const FRotator CamRot(0.0f, 0.0f, 0.0f);
		const float Aspect = 1.5f;
		const float NearClip = 10.0f;
		const float MaxDepth = 800.0f;
		const float VFov = PhotoCaptureCameraMath::ComputeCroppedVerticalFovDeg(60.0f, 0.8f);
		const FMinimalViewInfo POV = PhotoCaptureCameraMath::BuildCaptureView(
			CamLoc, CamRot, Aspect, NearClip, 100000.0f, VFov);
		const FFrustumPlanes WorldVol = PhotoCaptureCameraMath::BuildWorldCaptureVolume(POV, MaxDepth);
		const FTransform Anchor(CamRot.Quaternion(), CamLoc);
		const FMatrix WorldToAnchor = Anchor.GetLocalMatrix().Inverse();

		const FStaticMeshData Pipe = ConcaveMeshFixtures::MakeThroughPipeMesh();
		FMeshCutSolidCache PipeCache;
		const std::shared_ptr<const FMeshCutSolid> SharedPipeSolid = PipeCache.GetOrCreate(Pipe).Solid;

		FBodyInstance StaticBody;
		StaticBody.CollisionEnabled = ECollisionEnabled::QueryAndPhysics;
		StaticBody.bSimulatePhysics = false;

		PhotoCaptureCameraMath::FPhotoCaptureCandidate Candidate;
		Candidate.SourceMesh = &Pipe;
		Candidate.ExistingSolid = SharedPipeSolid.get();
		Candidate.LocalBounds = Pipe.AABB;
		Candidate.BoxToWorld = FTransform(FQuat::Identity(), FVector(350.0f, 40.0f, 100.0f), FVector(1.0f, 1.0f, 1.0f));
		Candidate.MeshInBox = FTransform(FRotator(0.0f, 90.0f, 0.0f), FVector(10.0f, 0.0f, -100.0f), FVector(1.0f, 1.0f, 1.0f));
		Candidate.MeshToWorld = Candidate.MeshInBox.GetLocalMatrix() * Candidate.BoxToWorld.GetLocalMatrix();
		Candidate.BoxExtent = FVector(100.0f, 100.0f, 100.0f);
		Candidate.Mobility = EComponentMobility::Static;
		Candidate.Body = &StaticBody;
		Candidate.bBodyValid = true;
		Candidate.bSimulatePhysics = false;
		Candidate.bPhotoCaptureTarget = true;
		Candidate.bCanCapture = true;
		Candidate.bShownInGame = true;

		FPhotoPuzzlePiece Piece;
		FString Err;
		bPassed &= Check(SharedPipeSolid != nullptr &&
			PhotoCaptureCameraMath::ExtractPieceNonDestructive(Candidate, Anchor, WorldToAnchor, WorldVol, Piece, &Err) ==
			PhotoCaptureCameraMath::EPhotoExtractStatus::Extracted,
			"Concave through-pipe candidate with local MeshInBox offset must extract cleanly");
		bPassed &= Check(Piece.CapturedSolid != nullptr && Piece.CapturedSolid != SharedPipeSolid &&
			ConcaveMeshFixtures::IsClosed(Piece.CapturedMesh, true) &&
			Piece.Mobility == EComponentMobility::Static &&
			Piece.PhysicsSettings != nullptr && !Piece.PhysicsSettings->bSimulatePhysics &&
			VecNearEqual(Piece.MeshInBox.Location, FVector(10.0f, 0.0f, -100.0f)) &&
			VecNearEqual(Piece.BoxInPhoto.Location, FVector(350.0f, 40.0f, 0.0f)),
			"Extracted concave piece must separate MeshInBox local transform from actor BoxToWorld and physics state");

		// Cached initial solid failure must short-circuit extraction with the cached error
		{
			FMeshCutSolidCache BadCache;
			const FStaticMeshData EmptyMesh{};
			auto BadCandidate = Candidate;
			BadCandidate.SourceMesh = &EmptyMesh;
			BadCandidate.ExistingSolid = nullptr;
			BadCandidate.InitialSolidResult = &BadCache.GetOrCreate(EmptyMesh);
			FPhotoPuzzlePiece BadPiece;
			FString BadErr;
			bPassed &= Check(PhotoCaptureCameraMath::ExtractPieceNonDestructive(
				BadCandidate, Anchor, WorldToAnchor, WorldVol, BadPiece, &BadErr) ==
				PhotoCaptureCameraMath::EPhotoExtractStatus::Failed && !BadErr.empty(),
				"Cached initial solid failure must be honored without re-decomposing");
		}

		const FPlane OrthogonalZCut{{0, 0, 1}, -100.0f};
		std::shared_ptr<const FMeshCutSolid> RecutPieceSolid;
		FStaticMeshData RecutPieceMesh;
		int32 RecutSlot = INDEX_NONE;
		const FPlane InsideHole[] = {{{1, 0, 0}, 40}, {{-1, 0, 0}, 40}, {{0, 1, 0}, 40},
			{{0, -1, 0}, 40}, {{0, 0, 1}, -10}, {{0, 0, -1}, 90}};
		FStaticMeshData SharedRebuilt;
		int32 SharedSlot = INDEX_NONE;
		bPassed &= Check(SubtractVolumeFromMeshCutSolid(*Piece.CapturedSolid, {&OrthogonalZCut, 1}, 0.001f,
			RecutPieceSolid, RecutPieceMesh, RecutSlot) == EMeshSubtractResult::Subtracted &&
			ConcaveMeshFixtures::IsClosed(RecutPieceMesh, true) &&
			!MeshCutSolidIntersectsVolume(*RecutPieceSolid, InsideHole, 0.001f) &&
			BuildMeshFromMeshCutSolid(*SharedPipeSolid, SharedRebuilt, SharedSlot) &&
			std::abs(ConcaveMeshFixtures::ComputeMeshVolume(SharedRebuilt) - 6000000.0) < 1.0,
			"Re-cutting extracted concave piece from another direction must preserve hole and shared initial solid");

		// Multi-target batch atomicity & policy exclusion (#62)
		{
			FStaticMeshData OpenMesh;
			OpenMesh.Vertices.Add({FVector(350, -20, 90), FVector(-1, 0, 0), FVector4(1, 0, 0, 1), FVector2(0, 0), FVector4(1, 1, 1, 1)});
			OpenMesh.Vertices.Add({FVector(350, 20, 90), FVector(-1, 0, 0), FVector4(1, 0, 0, 1), FVector2(1, 0), FVector4(1, 1, 1, 1)});
			OpenMesh.Vertices.Add({FVector(350, 0, 130), FVector(-1, 0, 0), FVector4(1, 0, 0, 1), FVector2(0.5f, 1), FVector4(1, 1, 1, 1)});
			OpenMesh.Indices = {0, 1, 2};
			OpenMesh.Sections.Add({0, 3, 0});
			OpenMesh.MaterialSlots.Add({"Open"});
			OpenMesh.AABB = {FVector(340, -20, 90), FVector(360, 20, 130)};

			PhotoCaptureCameraMath::FPhotoCaptureCandidate BadTarget = Candidate;
			BadTarget.SourceMesh = &OpenMesh;
			BadTarget.ExistingSolid = nullptr;
			BadTarget.InitialSolidResult = nullptr;
			BadTarget.LocalBounds = OpenMesh.AABB;
			BadTarget.BoxToWorld = FTransform{};
			BadTarget.MeshInBox = FTransform{};
			BadTarget.MeshToWorld = FMatrix::Identity;

			// Case A: non-excluded second target fails -> whole batch aborts and failure reason is reported
			TArray<PhotoCaptureCameraMath::FPhotoCaptureCandidate> FailingBatch;
			FailingBatch.Add(Candidate);
			FailingBatch.Add(BadTarget);
			TArray<FPhotoPuzzlePiece> StagedPieces;
			FString BatchError;
			bool bBatchOk = true;
			for (const auto& Entry : FailingBatch)
			{
				FPhotoPuzzlePiece Extracted;
				const auto Status = PhotoCaptureCameraMath::ExtractPieceNonDestructive(
					Entry, Anchor, WorldToAnchor, WorldVol, Extracted, &BatchError);
				if (Status == PhotoCaptureCameraMath::EPhotoExtractStatus::Failed)
				{
					bBatchOk = false;
					break;
				}
				if (Status == PhotoCaptureCameraMath::EPhotoExtractStatus::Extracted)
					StagedPieces.Add(std::move(Extracted));
			}
			if (!bBatchOk)
				StagedPieces.Reset();
			bPassed &= Check(!bBatchOk && !BatchError.empty() && StagedPieces.IsEmpty(),
				"Failing second target must abort batch atomically with reason and discard first staged piece");

			// Case B: policy-excluded invalid second target is skipped while first valid target succeeds
			PhotoCaptureCameraMath::FPhotoCaptureCandidate ExcludedTarget = BadTarget;
			ExcludedTarget.bCanCapture = false;
			TArray<PhotoCaptureCameraMath::FPhotoCaptureCandidate> PolicyBatch;
			PolicyBatch.Add(Candidate);
			PolicyBatch.Add(ExcludedTarget);
			TArray<FPhotoPuzzlePiece> PolicyPieces;
			FString PolicyError;
			bool bPolicyOk = true;
			for (const auto& Entry : PolicyBatch)
			{
				FPhotoPuzzlePiece Extracted;
				const auto Status = PhotoCaptureCameraMath::ExtractPieceNonDestructive(
					Entry, Anchor, WorldToAnchor, WorldVol, Extracted, &PolicyError);
				if (Status == PhotoCaptureCameraMath::EPhotoExtractStatus::Failed)
				{
					bPolicyOk = false;
					break;
				}
				if (Status == PhotoCaptureCameraMath::EPhotoExtractStatus::Extracted)
					PolicyPieces.Add(std::move(Extracted));
			}
			bPassed &= Check(bPolicyOk && PolicyPieces.Num() == 1,
				"Policy-excluded second target must be skipped while first valid target succeeds");
		}
	}

	// 8. Runtime non-destructive extraction options: metrics, Lua-overridden bPhotoCaptureTarget, debug cut, empty photo
	{
		const FVector CamLoc(0.0f, 0.0f, 100.0f);
		const FRotator CamRot(0.0f, 0.0f, 0.0f);
		const float Aspect = 1.5f;
		const float NearClip = 10.0f;
		const float MaxDepth = 600.0f;
		const float VFov = PhotoCaptureCameraMath::ComputeCroppedVerticalFovDeg(60.0f, 0.8f);
		const FMinimalViewInfo POV = PhotoCaptureCameraMath::BuildCaptureView(
			CamLoc, CamRot, Aspect, NearClip, 100000.0f, VFov);
		const FFrustumPlanes WorldVol = PhotoCaptureCameraMath::BuildWorldCaptureVolume(POV, MaxDepth);
		const FTransform Anchor(CamRot.Quaternion(), CamLoc);
		const FMatrix WorldToAnchor = Anchor.GetLocalMatrix().Inverse();

		const FStaticMeshData LWall = ConcaveMeshFixtures::MakeLWallMesh();
		FMeshCutSolidCache WallCache;
		const std::shared_ptr<const FMeshCutSolid> WallSolid = WallCache.GetOrCreate(LWall).Solid;
		const int32 OriginalWallCells = WallSolid ? GetMeshCutSolidCellCount(*WallSolid) : 0;

		PhotoCaptureCameraMath::FPhotoCaptureCandidate RuntimeCand;
		RuntimeCand.SourceMesh = &LWall;
		RuntimeCand.ExistingSolid = WallSolid.get();
		RuntimeCand.LocalBounds = LWall.AABB;
		RuntimeCand.BoxToWorld = FTransform(FQuat::Identity(), FVector(220.0f, -60.0f, 50.0f), FVector(1.0f, 1.0f, 1.0f));
		RuntimeCand.MeshToWorld = RuntimeCand.BoxToWorld.GetLocalMatrix();
		RuntimeCand.BoxExtent = FVector(100.0f, 100.0f, 50.0f);
		RuntimeCand.Mobility = EComponentMobility::Static;
		RuntimeCand.bPhotoCaptureTarget = false;
		RuntimeCand.bEnforceCaptureTargetFlag = false;
		RuntimeCand.bCanCapture = true;
		RuntimeCand.bShownInGame = true;

		// 8a. Lua-overridden bPhotoCaptureTarget=false extracts when bEnforceCaptureTargetFlag=false and populates metrics
		FPhotoPuzzlePiece Piece;
		FString Err;
		PhotoCaptureCameraMath::FPhotoExtractMetrics Metrics;
		bPassed &= Check(WallSolid != nullptr &&
			PhotoCaptureCameraMath::ExtractPieceNonDestructive(
				RuntimeCand, Anchor, WorldToAnchor, WorldVol, Piece, &Err, &Metrics) ==
				PhotoCaptureCameraMath::EPhotoExtractStatus::Extracted &&
			!Piece.bPhotoCaptureTarget &&
			Metrics.CellsBefore == OriginalWallCells &&
			Metrics.IntersectionCells > 0 &&
			GetMeshCutSolidCellCount(*WallSolid) == OriginalWallCells &&
			Piece.CapturedSolid != nullptr &&
			Piece.CapturedSolid.get() != WallSolid.get(),
			"Runtime extraction with bEnforceCaptureTargetFlag=false must extract, record metrics, and leave ExistingSolid untouched");

		// 8b. bHasDebugCut=true intersecting frustum must fail; outside frustum must return Outside
		{
			auto DebugCutIn = RuntimeCand;
			DebugCutIn.bHasDebugCut = true;
			FPhotoPuzzlePiece Ignored;
			FString DebugErr;
			bPassed &= Check(PhotoCaptureCameraMath::ExtractPieceNonDestructive(
				DebugCutIn, Anchor, WorldToAnchor, WorldVol, Ignored, &DebugErr) ==
				PhotoCaptureCameraMath::EPhotoExtractStatus::Failed && !DebugErr.empty(),
				"bHasDebugCut=true intersecting frustum must fail with reason");

			auto DebugCutOut = DebugCutIn;
			DebugCutOut.BoxToWorld = FTransform(FQuat::Identity(), FVector(1500.0f, 0.0f, 50.0f), FVector(1.0f, 1.0f, 1.0f));
			DebugCutOut.MeshToWorld = DebugCutOut.BoxToWorld.GetLocalMatrix();
			bPassed &= Check(PhotoCaptureCameraMath::ExtractPieceNonDestructive(
				DebugCutOut, Anchor, WorldToAnchor, WorldVol, Ignored) ==
				PhotoCaptureCameraMath::EPhotoExtractStatus::Outside,
				"bHasDebugCut=true outside frustum must return Outside");
		}

		// 8c. Empty photo (all candidates outside) yields 0 pieces cleanly
		{
			auto OutsideCand = RuntimeCand;
			OutsideCand.BoxToWorld = FTransform(FQuat::Identity(), FVector(1500.0f, 0.0f, 50.0f), FVector(1.0f, 1.0f, 1.0f));
			OutsideCand.MeshToWorld = OutsideCand.BoxToWorld.GetLocalMatrix();
			FPhotoPuzzlePiece Ignored;
			PhotoCaptureCameraMath::FPhotoExtractMetrics EmptyMetrics;
			bPassed &= Check(PhotoCaptureCameraMath::ExtractPieceNonDestructive(
				OutsideCand, Anchor, WorldToAnchor, WorldVol, Ignored, nullptr, &EmptyMetrics) ==
				PhotoCaptureCameraMath::EPhotoExtractStatus::Outside &&
				EmptyMetrics.IntersectionCells == 0,
				"Outside candidate must yield Outside and zero intersection cells for empty photo");
		}
	}

	// 9. Foreground actor collection, RAII visibility restoration, and empty-photo backdrop shortcut
	{
		AActor* ActorA = NewObject<AActor>();
		AActor* ActorB = NewObject<AActor>();
		AActor* ActorC = NewObject<AActor>();

		auto* CompVisible = Cast<UStaticMeshComponent>(
			ActorA->AddComponent(UStaticMeshComponent::StaticClass(), NAME_None, false));
		auto* CompInvisible = Cast<UStaticMeshComponent>(
			ActorA->AddComponent(UStaticMeshComponent::StaticClass(), NAME_None, false));
		auto* CompHiddenInGame = Cast<UStaticMeshComponent>(
			ActorB->AddComponent(UStaticMeshComponent::StaticClass(), NAME_None, false));
		auto* CompBothHidden = Cast<UStaticMeshComponent>(
			ActorC->AddComponent(UStaticMeshComponent::StaticClass(), NAME_None, false));

		CompVisible->SetVisibility(true);
		CompVisible->SetHiddenInGame(false);

		CompInvisible->SetVisibility(false);
		CompInvisible->SetHiddenInGame(false);

		CompHiddenInGame->SetVisibility(true);
		CompHiddenInGame->SetHiddenInGame(true);

		CompBothHidden->SetVisibility(false);
		CompBothHidden->SetHiddenInGame(true);

		// 9a. CollectForegroundActors deduplicates and filters null weak pointers
		TArray<TWeakObjectPtr<AActor>> RawActors;
		RawActors.Add(nullptr);
		RawActors.Add(ActorA);
		RawActors.Add(ActorB);
		RawActors.Add(ActorA); // duplicate
		RawActors.Add(ActorC);

		const TArray<AActor*> Collected = PhotoBackdropCapture::CollectForegroundActors(nullptr, RawActors);
		bPassed &= Check(Collected.Num() == 3 &&
			Collected[0] == ActorA && Collected[1] == ActorB && Collected[2] == ActorC,
			"CollectForegroundActors must deduplicate actors and skip null pointers while preserving order");

		// 9b. FScopedHideForegroundActors hides all primitives in scope and restores exact prior flags (even with duplicates)
		TArray<AActor*> WithDuplicate;
		WithDuplicate.Add(ActorA);
		WithDuplicate.Add(ActorA);
		WithDuplicate.Add(ActorB);
		WithDuplicate.Add(ActorC);
		{
			PhotoBackdropCapture::FScopedHideForegroundActors HideScope(nullptr, WithDuplicate);
			bPassed &= Check(!CompVisible->IsVisible() && CompVisible->IsHiddenInGame() &&
				!CompInvisible->IsVisible() && CompInvisible->IsHiddenInGame() &&
				!CompHiddenInGame->IsVisible() && CompHiddenInGame->IsHiddenInGame() &&
				!CompBothHidden->IsVisible() && CompBothHidden->IsHiddenInGame(),
				"FScopedHideForegroundActors must hide all primitive components while in scope");
		}
		bPassed &= Check(CompVisible->IsVisible() && !CompVisible->IsHiddenInGame(),
			"FScopedHideForegroundActors must restore originally visible component");
		bPassed &= Check(!CompInvisible->IsVisible() && !CompInvisible->IsHiddenInGame(),
			"FScopedHideForegroundActors must preserve originally invisible component");
		bPassed &= Check(CompHiddenInGame->IsVisible() && CompHiddenInGame->IsHiddenInGame(),
			"FScopedHideForegroundActors must preserve originally hidden-in-game component");
		bPassed &= Check(!CompBothHidden->IsVisible() && CompBothHidden->IsHiddenInGame(),
			"FScopedHideForegroundActors must preserve component that had both flags hidden");

		// 9c. Empty foreground list skips offscreen render pass and reuses primary texture
		const TSharedPtr<UTexture2D> PrimaryTex(NewObject<UTexture2D>());
		const TSharedPtr<UTexture2D> OffscreenTex(NewObject<UTexture2D>());
		{
			TArray<TWeakObjectPtr<AActor>> EmptyForeground;
			int32 PassCalls = 0;
			const TSharedPtr<UTexture2D> Result = PhotoBackdropCapture::ResolveBackdropWithHiddenForeground(
				nullptr, EmptyForeground, PrimaryTex,
				[&]() -> TSharedPtr<UTexture2D>
				{
					++PassCalls;
					return OffscreenTex;
				});
			bPassed &= Check(PassCalls == 0 && Result == PrimaryTex,
				"Empty foreground photo must skip offscreen backdrop pass and reuse PrimaryTexture");
		}

		// 9d. Non-empty foreground hides actors during offscreen pass, restores after, and returns rendered backdrop
		{
			int32 PassCalls = 0;
			bool bHiddenDuringPass = false;
			const TSharedPtr<UTexture2D> Result = PhotoBackdropCapture::ResolveBackdropWithHiddenForeground(
				nullptr, RawActors, PrimaryTex,
				[&]() -> TSharedPtr<UTexture2D>
				{
					++PassCalls;
					bHiddenDuringPass =
						!CompVisible->IsVisible() && CompVisible->IsHiddenInGame() &&
						!CompHiddenInGame->IsVisible() && CompHiddenInGame->IsHiddenInGame();
					return OffscreenTex;
				});
			bPassed &= Check(PassCalls == 1 && bHiddenDuringPass && Result == OffscreenTex &&
				CompVisible->IsVisible() && !CompVisible->IsHiddenInGame() &&
				!CompInvisible->IsVisible() && !CompInvisible->IsHiddenInGame() &&
				CompHiddenInGame->IsVisible() && CompHiddenInGame->IsHiddenInGame() &&
				!CompBothHidden->IsVisible() && CompBothHidden->IsHiddenInGame(),
				"ResolveBackdropWithHiddenForeground must hide during pass, return backdrop, and restore visibility");
		}

		// 9e. Failed offscreen pass (returns nullptr) still restores visibility and falls back to PrimaryTexture
		{
			const TSharedPtr<UTexture2D> Result = PhotoBackdropCapture::ResolveBackdropWithHiddenForeground(
				nullptr, RawActors, PrimaryTex,
				[]() -> TSharedPtr<UTexture2D> { return nullptr; });
			bPassed &= Check(Result == PrimaryTex &&
				CompVisible->IsVisible() && !CompVisible->IsHiddenInGame() &&
				CompHiddenInGame->IsVisible() && CompHiddenInGame->IsHiddenInGame(),
				"Failed offscreen backdrop pass must restore visibility and fall back to PrimaryTexture");
		}
	}

	// 10. UStaticMeshComponent::PrepareConvexCollision detached prepare, registration, simulation, and rollback
	{
		FPhysicsSystem PhysicsSystem;
		bPassed &= Check(PhysicsSystem.Init(), "FPhysicsSystem::Init must succeed for convex collision tests");

		UWorld* World = UWorld::CreateWorld(EWorldType::EditorPreview, false, FName("ConvexCollisionTestWorld"), &PhysicsSystem);
		bPassed &= Check(World != nullptr && World->GetPhysicsScene() != nullptr,
			"Headless UWorld::CreateWorld must initialize physics scene");
		if (World && World->GetPhysicsScene())
		{
			World->SetPreviewPhysicsEnabled(true);
			FPhysScene* Scene = World->GetPhysicsScene();

			auto CreateDeferredMovableActor = [&](const FTransform& Transform, UStaticMeshComponent*& OutComp) -> TUniquePtr<AActor>
			{
				TUniquePtr<AActor> Actor = World->CreateDeferredActor(AStaticMeshActor::StaticClass(), NAME_None, &Transform);
				auto* MeshActor = Cast<AStaticMeshActor>(Actor.get());
				OutComp = MeshActor ? MeshActor->GetStaticMeshComponent() : nullptr;
				if (OutComp)
					OutComp->SetMobility(EComponentMobility::Movable);
				return Actor;
			};

			FBodyInstance DynamicSettings;
			DynamicSettings.SetCollisionProfileName(FName("PhysicsActor"));
			DynamicSettings.bSimulatePhysics = true;
			DynamicSettings.bEnableGravity = true;
			DynamicSettings.CollisionEnabled = ECollisionEnabled::QueryAndPhysics;

			// 10a. Multi-hull detached prepare, atomic scene registration, simulation, and rollback
			{
				UStaticMeshComponent* Comp = nullptr;
				TUniquePtr<AActor> DeferredActor = CreateDeferredMovableActor(
					FTransform(FQuat::Identity(), FVector(0.0f, 0.0f, 200.0f), FVector(1.0f, 1.0f, 1.0f)), Comp);
				bPassed &= Check(Comp != nullptr, "Deferred AStaticMeshActor must have UStaticMeshComponent");

				if (Comp)
				{
					TArray<TArray<FVector>> Hulls;
					Hulls.Add(MakeBoxHull(FVector(-30.0f, -10.0f, -10.0f), FVector(-10.0f, 10.0f, 10.0f)));
					Hulls.Add(MakeBoxHull(FVector(10.0f, -10.0f, -10.0f), FVector(30.0f, 10.0f, 10.0f)));

					bPassed &= Check(Comp->PrepareConvexCollision(std::move(Hulls), DynamicSettings),
						"PrepareConvexCollision with 2 valid hulls on unregistered Movable component must succeed");
					bPassed &= Check(!Comp->IsRegistered() && Comp->GetBodyInstance().IsValidBodyInstance() &&
						!Comp->GetBodyInstance().IsInScene() && !Scene->IsRegisteredBody(&Comp->GetBodyInstance()),
						"Prepared convex body must be valid but detached from scene before AddToScene");

					auto* Dynamic = Comp->GetBodyInstance().GetActor()
						? Comp->GetBodyInstance().GetActor()->is<physx::PxRigidDynamic>()
						: nullptr;
					bPassed &= Check(Dynamic != nullptr && Dynamic->getNbShapes() == 2,
						"Prepared Movable convex body must be PxRigidDynamic with 2 convex shapes");

					physx::PxRaycastBuffer PreHit;
					bPassed &= Check(!Scene->GetPhysXScene()->raycast(
						physx::PxVec3(-20.0f, 0.0f, 250.0f), physx::PxVec3(0.0f, 0.0f, -1.0f), 100.0f, PreHit),
						"Detached prepared body must not be hit by PhysX scene queries before AddToScene");

					bPassed &= Check(Comp->GetBodyInstance().AddToScene() && Comp->GetBodyInstance().IsInScene() &&
						Scene->IsRegisteredBody(&Comp->GetBodyInstance()),
						"AddToScene must register prepared convex body into FPhysScene");

					physx::PxRigidActor* PreparedActor = Comp->GetBodyInstance().GetActor();
					World->FinishSpawningActor(std::move(DeferredActor));
					bPassed &= Check(Comp->IsRegistered() && Comp->IsPhysicsStateCreated() &&
						Comp->IsSimulatingPhysics() && Comp->GetBodyInstance().GetActor() == PreparedActor,
						"FinishSpawningActor must adopt prepared convex body without recreating PxRigidActor");

					FHitResult HitLeft, HitRight, HitGap;
					const bool bHitLeft = World->LineTraceSingleByChannel(HitLeft, FVector(-20.0f, 0.0f, 250.0f), FVector(-20.0f, 0.0f, 150.0f), ECC_Visibility);
					const bool bHitRight = World->LineTraceSingleByChannel(HitRight, FVector(20.0f, 0.0f, 250.0f), FVector(20.0f, 0.0f, 150.0f), ECC_Visibility);
					const bool bHitGap = World->LineTraceSingleByChannel(HitGap, FVector(0.0f, 0.0f, 250.0f), FVector(0.0f, 0.0f, 150.0f), ECC_Visibility);
					bPassed &= Check(bHitLeft && bHitRight && !bHitGap,
						"Registered 2-hull convex body must hit both hulls and miss the gap between them");

					const float InitialZ = Comp->GetWorldLocation().Z;
					Scene->Tick(1.0f / 30.0f);
					bPassed &= Check(Comp->GetWorldLocation().Z < InitialZ &&
						VecNearEqual(Comp->GetWorldScale3D(), FVector(1.0f, 1.0f, 1.0f), 1e-4f),
						"Simulated Movable convex body must fall under gravity while preserving scale");

					// Atomic rollback: destroying deferred actor before or after AddToScene cleans up scene state
					const size_t BodiesBefore = Scene->GetBodies().size();
					{
						UStaticMeshComponent* UnaddedComp = nullptr;
						TUniquePtr<AActor> UnaddedActor = CreateDeferredMovableActor(
							FTransform(FQuat::Identity(), FVector(300.0f, 0.0f, 200.0f)), UnaddedComp);
						TArray<TArray<FVector>> SingleHull;
						SingleHull.Add(MakeBoxHull(FVector(-10.0f, -10.0f, -10.0f), FVector(10.0f, 10.0f, 10.0f)));
						bPassed &= Check(UnaddedComp->PrepareConvexCollision(std::move(SingleHull), DynamicSettings),
							"Rollback actor 1 PrepareConvexCollision must succeed");
					}
					bPassed &= Check(Scene->GetBodies().size() == BodiesBefore,
						"Destroying unadded deferred actor must leave FPhysScene body count unchanged");

					{
						UStaticMeshComponent* AddedComp = nullptr;
						TUniquePtr<AActor> AddedActor = CreateDeferredMovableActor(
							FTransform(FQuat::Identity(), FVector(400.0f, 0.0f, 200.0f)), AddedComp);
						TArray<TArray<FVector>> SingleHull;
						SingleHull.Add(MakeBoxHull(FVector(-10.0f, -10.0f, -10.0f), FVector(10.0f, 10.0f, 10.0f)));
						bPassed &= Check(AddedComp->PrepareConvexCollision(std::move(SingleHull), DynamicSettings) &&
							AddedComp->GetBodyInstance().AddToScene() &&
							Scene->GetBodies().size() == BodiesBefore + 1,
							"Rollback actor 2 AddToScene must register body in FPhysScene");
						physx::PxRaycastBuffer TempHit;
						bPassed &= Check(Scene->GetPhysXScene()->raycast(
							physx::PxVec3(400.0f, 0.0f, 250.0f), physx::PxVec3(0.0f, 0.0f, -1.0f), 100.0f, TempHit),
							"Rollback actor 2 must be queryable in PhysX scene after AddToScene");
					}
					physx::PxRaycastBuffer AfterRollbackHit;
					bPassed &= Check(Scene->GetBodies().size() == BodiesBefore &&
						!Scene->GetPhysXScene()->raycast(
							physx::PxVec3(400.0f, 0.0f, 250.0f), physx::PxVec3(0.0f, 0.0f, -1.0f), 100.0f, AfterRollbackHit),
						"Destroying deferred actor after AddToScene must atomically remove body from FPhysScene");
				}
			}

			// 10b. Local bounds, world bounds, and PhysX body setup with non-uniform & negative scale
			{
				UStaticMeshComponent* Comp = nullptr;
				TUniquePtr<AActor> ScaledActor = CreateDeferredMovableActor(
					FTransform(FQuat::Identity(), FVector(0.0f, 500.0f, 100.0f), FVector(2.0f, 3.0f, 0.5f)), Comp);

				FBodyInstance Settings;
				Settings.CopyBodyInstancePropertiesFrom(DynamicSettings);
				Settings.bEnableGravity = false;

				const TArray<FVector> Hull1 = MakeBoxHull(FVector(-10.0f, -10.0f, -20.0f), FVector(0.0f, 10.0f, 20.0f));
				const TArray<FVector> Hull2 = MakeBoxHull(FVector(10.0f, -5.0f, -10.0f), FVector(20.0f, 15.0f, 10.0f));
				TArray<TArray<FVector>> Hulls;
				Hulls.Add(Hull1);
				Hulls.Add(Hull2);

				bPassed &= Check(Comp->PrepareConvexCollision(std::move(Hulls), Settings),
					"PrepareConvexCollision with non-uniform scale must succeed");

				const FBox LocalBounds = Comp->CalcLocalBounds();
				bPassed &= Check(VecNearEqual(LocalBounds.Min, FVector(-10.0f, -10.0f, -20.0f), 1e-3f) &&
					VecNearEqual(LocalBounds.Max, FVector(20.0f, 15.0f, 20.0f), 1e-3f),
					"CalcLocalBounds must match analytical union of convex hulls");

				const FBox WorldBounds = Comp->CalcBounds();
				bPassed &= Check(VecNearEqual(WorldBounds.Min, FVector(-20.0f, 470.0f, 90.0f), 1e-3f) &&
					VecNearEqual(WorldBounds.Max, FVector(40.0f, 545.0f, 110.0f), 1e-3f),
					"CalcBounds must match non-uniformly scaled and translated convex bounds");

				UBodySetup* Setup = Comp->GetBodySetup();
				bPassed &= Check(Setup != nullptr && Setup->AggGeom.ConvexElems.Num() == 2 &&
					Setup->AggGeom.ConvexElems[0].VertexData.Num() == 8 &&
					VecNearEqual(Setup->AggGeom.ConvexElems[0].VertexData[0], FVector(-20.0f, -30.0f, -10.0f), 1e-3f) &&
					VecNearEqual(Setup->AggGeom.ConvexElems[1].VertexData[6], FVector(40.0f, 45.0f, 5.0f), 1e-3f),
					"GetBodySetup must bake component world scale into FKConvexElem vertices");

				bPassed &= Check(VecNearEqual(Comp->GetBodyInstance().GetScale3D(), FVector(1.0f, 1.0f, 1.0f), 1e-4f),
					"BodyInstance scale must remain (1,1,1) when scale is baked into convex vertices");

				bPassed &= Check(Comp->GetBodyInstance().AddToScene(),
					"Scaled convex body AddToScene must succeed");
				World->FinishSpawningActor(std::move(ScaledActor));

				FHitResult HitScaled, HitGap, HitOut;
				const bool bHitScaled = World->LineTraceSingleByChannel(HitScaled, FVector(30.0f, 515.0f, 140.0f), FVector(30.0f, 515.0f, 60.0f), ECC_Visibility);
				const bool bHitGap = World->LineTraceSingleByChannel(HitGap, FVector(10.0f, 515.0f, 140.0f), FVector(10.0f, 515.0f, 60.0f), ECC_Visibility);
				const bool bHitOut = World->LineTraceSingleByChannel(HitOut, FVector(45.0f, 515.0f, 140.0f), FVector(45.0f, 515.0f, 60.0f), ECC_Visibility);
				bPassed &= Check(bHitScaled && !bHitGap && !bHitOut,
					"Scaled convex body scene queries must hit inside scaled hull and miss gap/outside");

				// Negative / mirrored scale
				UStaticMeshComponent* MirroredComp = nullptr;
				TUniquePtr<AActor> MirroredActor = CreateDeferredMovableActor(
					FTransform(FQuat::Identity(), FVector(0.0f, 1000.0f, 100.0f), FVector(-2.0f, 1.5f, 1.0f)), MirroredComp);
				TArray<TArray<FVector>> MirroredHulls;
				MirroredHulls.Add(MakeBoxHull(FVector(10.0f, -10.0f, -10.0f), FVector(20.0f, 10.0f, 10.0f)));
				bPassed &= Check(MirroredComp->PrepareConvexCollision(std::move(MirroredHulls), Settings) &&
					MirroredComp->GetBodyInstance().AddToScene(),
					"PrepareConvexCollision and AddToScene with negative scale must succeed");
				World->FinishSpawningActor(std::move(MirroredActor));

				FHitResult HitMirrored, HitUnmirrored;
				const bool bHitMirrored = World->LineTraceSingleByChannel(HitMirrored, FVector(-30.0f, 1000.0f, 140.0f), FVector(-30.0f, 1000.0f, 60.0f), ECC_Visibility);
				const bool bHitUnmirrored = World->LineTraceSingleByChannel(HitUnmirrored, FVector(30.0f, 1000.0f, 140.0f), FVector(30.0f, 1000.0f, 60.0f), ECC_Visibility);
				bPassed &= Check(bHitMirrored && !bHitUnmirrored,
					"Mirrored negative-scale convex body must hit mirrored side and miss unmirrored side");

				// NoCollision settings
				UStaticMeshComponent* NoCollComp = nullptr;
				TUniquePtr<AActor> NoCollActor = CreateDeferredMovableActor(
					FTransform(FQuat::Identity(), FVector(0.0f, 1500.0f, 100.0f), FVector(2.0f, 1.0f, 3.0f)), NoCollComp);
				FBodyInstance NoCollSettings;
				NoCollSettings.CollisionEnabled = ECollisionEnabled::NoCollision;
				TArray<TArray<FVector>> NoCollHulls;
				NoCollHulls.Add(MakeBoxHull(FVector(-5.0f, -5.0f, -5.0f), FVector(5.0f, 5.0f, 5.0f)));
				bPassed &= Check(NoCollComp->PrepareConvexCollision(std::move(NoCollHulls), NoCollSettings) &&
					!NoCollComp->GetBodyInstance().IsValidBodyInstance(),
					"PrepareConvexCollision with NoCollision must succeed without creating PhysX body");
				const FBox NoCollBounds = NoCollComp->CalcLocalBounds();
				UBodySetup* NoCollSetup = NoCollComp->GetBodySetup();
				bPassed &= Check(VecNearEqual(NoCollBounds.Min, FVector(-5.0f, -5.0f, -5.0f), 1e-3f) &&
					VecNearEqual(NoCollBounds.Max, FVector(5.0f, 5.0f, 5.0f), 1e-3f) &&
					NoCollSetup != nullptr && NoCollSetup->AggGeom.ConvexElems.Num() == 1 &&
					VecNearEqual(NoCollSetup->AggGeom.ConvexElems[0].VertexData[6], FVector(10.0f, 5.0f, 15.0f), 1e-3f),
					"NoCollision convex component must still report exact local bounds and scaled BodySetup");
			}

			// 10c. Invalid inputs fail safely without damaging existing state
			{
				const FTransform BaselineTransform(FQuat::Identity(), FVector(0.0f, 2000.0f, 100.0f));
				TUniquePtr<AActor> BaselineActor = World->CreateDeferredActor(AStaticMeshActor::StaticClass(), NAME_None, &BaselineTransform);
				auto* Comp = Cast<AStaticMeshActor>(BaselineActor.get())->GetStaticMeshComponent();
				Comp->SetMobility(EComponentMobility::Movable);
				Comp->SetCollisionProfileName(FName("BlockAll"));
				Comp->SetMassOverrideInKg(42.0f, true);
				Comp->SetUseDefaultCollision(true);
				const FBox BaselineBounds = Comp->CalcLocalBounds();

				FBodyInstance BadSettings;
				BadSettings.SetCollisionProfileName(FName("PhysicsActor"));
				BadSettings.MassInKgOverride = 99.0f;
				BadSettings.CollisionEnabled = ECollisionEnabled::QueryAndPhysics;

				auto VerifyBaselineIntact = [&](const char* Context)
				{
					const FBox CurrentBounds = Comp->CalcLocalBounds();
					bPassed &= Check(NearEqual(Comp->GetBodyInstance().MassInKgOverride, 42.0f) &&
						Comp->GetBodyInstance().CollisionProfileName == FName("BlockAll") &&
						Comp->UsesDefaultCollision() &&
						!Comp->GetBodyInstance().IsValidBodyInstance() &&
						VecNearEqual(CurrentBounds.Min, BaselineBounds.Min, 1e-3f) &&
						VecNearEqual(CurrentBounds.Max, BaselineBounds.Max, 1e-3f),
						Context);
				};

				// Empty hulls
				{
					TArray<TArray<FVector>> EmptyHulls;
					bPassed &= Check(!Comp->PrepareConvexCollision(std::move(EmptyHulls), BadSettings),
						"PrepareConvexCollision must reject empty hull list");
					VerifyBaselineIntact("Empty hull rejection must preserve baseline state");
				}

				// Single hull with < 4 vertices
				{
					TArray<TArray<FVector>> ThreeVertHulls;
					TArray<FVector>& Hull = ThreeVertHulls.Emplace_GetRef();
					Hull.Add(FVector(0.0f, 0.0f, 0.0f));
					Hull.Add(FVector(10.0f, 0.0f, 0.0f));
					Hull.Add(FVector(0.0f, 10.0f, 0.0f));
					bPassed &= Check(!Comp->PrepareConvexCollision(std::move(ThreeVertHulls), BadSettings),
						"PrepareConvexCollision must reject hull with fewer than 4 vertices");
					VerifyBaselineIntact("3-vertex hull rejection must preserve baseline state");
				}

				// Multi-hull where second hull has < 4 vertices
				{
					TArray<TArray<FVector>> MixedHulls;
					MixedHulls.Add(MakeBoxHull(FVector(-10.0f, -10.0f, -10.0f), FVector(10.0f, 10.0f, 10.0f)));
					TArray<FVector>& BadHull = MixedHulls.Emplace_GetRef();
					BadHull.Add(FVector(20.0f, 0.0f, 0.0f));
					BadHull.Add(FVector(30.0f, 0.0f, 0.0f));
					BadHull.Add(FVector(20.0f, 10.0f, 0.0f));
					bPassed &= Check(!Comp->PrepareConvexCollision(std::move(MixedHulls), BadSettings),
						"PrepareConvexCollision must reject multi-hull when any hull has fewer than 4 vertices");
					VerifyBaselineIntact("Mixed-validity hull rejection must preserve baseline state");
				}

				// Non-finite vertex hull (PhysX CreateConvexMesh fails -> rollback)
				{
					const float NaN = std::numeric_limits<float>::quiet_NaN();
					TArray<TArray<FVector>> InvalidVertexHulls;
					TArray<FVector>& InvalidHull = InvalidVertexHulls.Emplace_GetRef();
					InvalidHull.Add(FVector(NaN, 0.0f, 0.0f));
					InvalidHull.Add(FVector(10.0f, 0.0f, 0.0f));
					InvalidHull.Add(FVector(0.0f, 10.0f, 0.0f));
					InvalidHull.Add(FVector(0.0f, 0.0f, 10.0f));
					bPassed &= Check(!Comp->PrepareConvexCollision(std::move(InvalidVertexHulls), BadSettings),
						"PrepareConvexCollision must fail safely when hull contains non-finite vertex");
					VerifyBaselineIntact("Cooking failure must roll back baseline state");
				}

				// Already-prepared unregistered component must reject a second PrepareConvexCollision
				{
					FBodyInstance ValidSettings;
					ValidSettings.SetCollisionProfileName(FName("PhysicsActor"));
					ValidSettings.bSimulatePhysics = true;
					ValidSettings.bEnableGravity = false;
					ValidSettings.MassInKgOverride = 17.0f;
					ValidSettings.CollisionEnabled = ECollisionEnabled::QueryAndPhysics;

					TArray<TArray<FVector>> ValidHulls;
					ValidHulls.Add(MakeBoxHull(FVector(-12.0f, -12.0f, -12.0f), FVector(12.0f, 12.0f, 12.0f)));
					bPassed &= Check(Comp->PrepareConvexCollision(std::move(ValidHulls), ValidSettings),
						"Initial PrepareConvexCollision on valid component must succeed");

					physx::PxRigidActor* FirstActor = Comp->GetBodyInstance().GetActor();
					const FBox FirstBounds = Comp->CalcLocalBounds();
					FBodyInstance NoCollOverride;
					NoCollOverride.CollisionEnabled = ECollisionEnabled::NoCollision;
					NoCollOverride.MassInKgOverride = 88.0f;
					TArray<TArray<FVector>> SecondHulls;
					SecondHulls.Add(MakeBoxHull(FVector(-50.0f, -50.0f, -50.0f), FVector(50.0f, 50.0f, 50.0f)));
					bPassed &= Check(!Comp->PrepareConvexCollision(std::move(SecondHulls), NoCollOverride),
						"PrepareConvexCollision on already-prepared component must return false");
					bPassed &= Check(Comp->GetBodyInstance().GetActor() == FirstActor &&
						NearEqual(Comp->GetBodyInstance().MassInKgOverride, 17.0f) &&
						VecNearEqual(Comp->CalcLocalBounds().Max, FirstBounds.Max, 1e-3f),
						"Rejected second PrepareConvexCollision must not alter prepared actor, settings, or bounds");

					// Already-registered convex component must also reject PrepareConvexCollision
					bPassed &= Check(Comp->GetBodyInstance().AddToScene(),
						"Prepared component AddToScene must succeed before registered rejection test");
					World->FinishSpawningActor(std::move(BaselineActor));
					TArray<TArray<FVector>> ThirdHulls;
					ThirdHulls.Add(MakeBoxHull(FVector(-60.0f, -60.0f, -60.0f), FVector(60.0f, 60.0f, 60.0f)));
					bPassed &= Check(!Comp->PrepareConvexCollision(std::move(ThirdHulls), NoCollOverride) &&
						Comp->GetBodyInstance().GetActor() == FirstActor &&
						Comp->GetBodyInstance().IsInScene() &&
						NearEqual(Comp->GetBodyInstance().MassInKgOverride, 17.0f) &&
						VecNearEqual(Comp->CalcLocalBounds().Max, FirstBounds.Max, 1e-3f),
						"PrepareConvexCollision on registered convex component must fail without altering scene body");
				}

				// Already-registered normal static mesh component must reject PrepareConvexCollision
				{
					UStaticMesh* Mesh = NewObject<UStaticMesh>();
					Mesh->MeshData = MakeClosedCube(100.0f);
					Mesh->GetBodySetup()->FitBox(Mesh->MeshData, false);

					const FTransform MeshTransform(FQuat::Identity(), FVector(0.0f, 2500.0f, 100.0f));
					auto* MeshActor = World->SpawnActor<AStaticMeshActor>(NAME_None, &MeshTransform);
					UStaticMeshComponent* MeshComp = MeshActor ? MeshActor->GetStaticMeshComponent() : nullptr;
					bPassed &= Check(MeshComp != nullptr && MeshComp->TrySetStaticMeshWithCollision(Mesh, FName("BlockAll")),
						"Registered static mesh component setup must succeed");
					if (MeshComp)
					{
						physx::PxRigidActor* MeshBody = MeshComp->GetBodyInstance().GetActor();
						const FBox MeshBounds = MeshComp->CalcLocalBounds();
						TArray<TArray<FVector>> OverrideHulls;
						OverrideHulls.Add(MakeBoxHull(FVector(-10.0f, -10.0f, -10.0f), FVector(10.0f, 10.0f, 10.0f)));
						bPassed &= Check(!MeshComp->PrepareConvexCollision(std::move(OverrideHulls), BadSettings) &&
							MeshComp->GetBodyInstance().GetActor() == MeshBody &&
							MeshComp->GetBodyInstance().IsInScene() &&
							VecNearEqual(MeshComp->CalcLocalBounds().Max, MeshBounds.Max, 1e-3f),
							"PrepareConvexCollision on registered static mesh component must fail safely");
					}
					World->DestroyActor(MeshActor);
					delete Mesh;
				}
			}

			World->DestroyWorld();
		}
		delete World;
		PhysicsSystem.Shutdown();
	}

	// 11. UPhotoCuttableComponent integration tests
	{
		FPhysicsSystem PhysicsSystem;
		bPassed &= Check(PhysicsSystem.Init(), "FPhysicsSystem::Init must succeed for UPhotoCuttableComponent tests");

		UWorld* World = UWorld::CreateWorld(EWorldType::EditorPreview, false, FName("PhotoCuttableTestWorld"), &PhysicsSystem);
		bPassed &= Check(World != nullptr && World->GetPhysicsScene() != nullptr,
			"Headless UWorld::CreateWorld must initialize physics scene for UPhotoCuttableComponent tests");
		if (World && World->GetPhysicsScene())
		{
			World->SetPreviewPhysicsEnabled(true);

			auto ApplyCutToActor = [](AStaticMeshActor& Actor, UPhotoCuttableComponent& Cuttable,
				UStaticMeshComponent& TargetMesh, const FFrustumPlanes& Vol,
				EMeshSubtractResult ExpectedStatus, bool bExpectedSurfaceCut, const char* Label) -> bool
			{
				FPhotoCutSubtractionResult Sub;
				if (!Cuttable.SubtractPhotoVolume(Vol, Sub) ||
					Sub.Status != ExpectedStatus ||
					Sub.bUsedSurfaceCut != bExpectedSurfaceCut)
				{
					Check(false, Label);
					return false;
				}
				if (Sub.Status == EMeshSubtractResult::Removed)
				{
					Cuttable.CommitPhotoMesh(nullptr, nullptr, nullptr, true, Sub.bUsedSurfaceCut);
					return true;
				}
				TUniquePtr<UStaticMesh> RemMesh = PhotoCuttable::CreatePhotoMesh(
					&Actor, std::move(Sub.RemainingMesh), TArray<UMaterial*>{}, Sub.CutMaterialSlot);
				if (!RemMesh)
				{
					Check(false, Label);
					return false;
				}
				UStaticMeshComponent* Staged = Cuttable.StagePhotoMesh(*RemMesh, TargetMesh.GetTransform(), nullptr, nullptr);
				if (!Staged || !Staged->GetBodyInstance().AddToScene())
				{
					Cuttable.CancelStagedPhotoMesh(Staged);
					Check(false, Label);
					return false;
				}
				Cuttable.CommitPhotoMesh(Staged, std::move(RemMesh), std::move(Sub.RemainingSolid), true, Sub.bUsedSurfaceCut);
				return true;
			};

			// 11a. Target UStaticMeshComponent auto-discovery, explicit binding, and reflection check
			{
				const UClass* CuttableClass = UPhotoCuttableComponent::StaticClass();
				bPassed &= Check(CuttableClass != nullptr &&
					CuttableClass->FindPropertyByName("bCanBeCut") != nullptr &&
					CuttableClass->FindPropertyByName("bCanBeCaptured") != nullptr &&
					CuttableClass->FindPropertyByName("CutMode") != nullptr &&
					CuttableClass->FindPropertyByName("DebugCutHalfExtent") != nullptr &&
					CuttableClass->FindPropertyByName("bDebugShowCavity") != nullptr,
					"UPhotoCuttableComponent reflection must expose expected editor properties");

				const FEnumInfo* ModeEnum = TEnumInfo<EPhotoCutMode>::Get();
				bPassed &= Check(ModeEnum != nullptr &&
					ModeEnum->Entries.Num() == 3 &&
					ModeEnum->FindByName("Auto") != nullptr &&
					ModeEnum->FindByName("SolidOnly") != nullptr &&
					ModeEnum->FindByName("SurfaceOnly") != nullptr,
					"EPhotoCutMode reflection must expose Auto, SolidOnly, SurfaceOnly");

				const FTransform ActorTransform(FQuat::Identity(), FVector(0.0f, 0.0f, 0.0f));
				auto* StaticActor = World->SpawnActor<AStaticMeshActor>(NAME_None, &ActorTransform);
				auto* Cuttable = StaticActor
					? Cast<UPhotoCuttableComponent>(StaticActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, true))
					: nullptr;
				bPassed &= Check(StaticActor != nullptr && Cuttable != nullptr,
					"Spawning AStaticMeshActor and attaching UPhotoCuttableComponent must succeed");
				if (StaticActor && Cuttable)
				{
					bPassed &= Check(PhotoCuttable::Find(StaticActor) == Cuttable &&
						PhotoCuttable::FindMutable(StaticActor) == Cuttable,
						"PhotoCuttable::Find/FindMutable must locate attached UPhotoCuttableComponent");
					bPassed &= Check(Cuttable->GetTargetMeshComponent() == StaticActor->GetStaticMeshComponent() &&
						Cuttable->GetMesh() == StaticActor->GetStaticMeshComponent(),
						"UPhotoCuttableComponent must auto-discover AStaticMeshActor default mesh");
				}

				// Multi-mesh actor explicit binding + foreign actor rejection
				auto* MultiActor = World->SpawnActor<AActor>(NAME_None, &ActorTransform);
				auto* FirstMesh = MultiActor
					? Cast<UStaticMeshComponent>(MultiActor->AddComponent(UStaticMeshComponent::StaticClass(), FName("FirstMesh"), true))
					: nullptr;
				auto* SecondMesh = MultiActor
					? Cast<UStaticMeshComponent>(MultiActor->AddComponent(UStaticMeshComponent::StaticClass(), FName("SecondMesh"), true))
					: nullptr;
				auto* MultiCuttable = MultiActor
					? Cast<UPhotoCuttableComponent>(MultiActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, true))
					: nullptr;
				if (MultiActor && FirstMesh && SecondMesh && MultiCuttable && StaticActor)
				{
					bPassed &= Check(MultiCuttable->GetTargetMeshComponent() == FirstMesh,
						"Multi-mesh actor without explicit binding must default to root/first mesh");
					MultiCuttable->SetTargetMeshComponent(SecondMesh);
					bPassed &= Check(MultiCuttable->GetTargetMeshComponent() == SecondMesh &&
						MultiCuttable->GetMesh() == SecondMesh,
						"Explicit SetTargetMeshComponent must bind chosen owned mesh");
					MultiCuttable->SetTargetMeshComponent(StaticActor->GetStaticMeshComponent());
					bPassed &= Check(MultiCuttable->GetTargetMeshComponent() == SecondMesh,
						"SetTargetMeshComponent must reject foreign actor mesh component");
				}
				if (MultiActor)
					World->DestroyActor(MultiActor);
				if (StaticActor)
					World->DestroyActor(StaticActor);
			}

			// 11b. Static mesh solid cut, repeated cut, complete removal, UndoPhotoCut, DiscardOldestPhotoCut
			{
				UStaticMesh* CubeMesh = NewObject<UStaticMesh>();
				CubeMesh->MeshData = MakeClosedCube(100.0f);
				CubeMesh->GetBodySetup()->FitBox(CubeMesh->MeshData, false);

				const FTransform CubeTransform(FQuat::Identity(), FVector(0.0f, 0.0f, 100.0f));
				auto* CubeActor = World->SpawnActor<AStaticMeshActor>(NAME_None, &CubeTransform);
				UStaticMeshComponent* TargetMesh = CubeActor ? CubeActor->GetStaticMeshComponent() : nullptr;
				bPassed &= Check(CubeActor != nullptr && TargetMesh != nullptr &&
					TargetMesh->TrySetStaticMeshWithCollision(CubeMesh, FName("BlockAll")),
					"StaticMeshActor cube setup for 11b must succeed");
				auto* Cuttable = CubeActor
					? Cast<UPhotoCuttableComponent>(CubeActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, true))
					: nullptr;
				auto* CubeProt = CubeActor
					? Cast<UPhotoProtectionComponent>(CubeActor->AddComponent(UPhotoProtectionComponent::StaticClass(), NAME_None, true))
					: nullptr;
				if (CubeProt)
				{
					CubeProt->bBlockOverwrite = false;
				}
				bPassed &= Check(Cuttable != nullptr && CubeProt != nullptr,
					"Attaching UPhotoCuttableComponent and UPhotoProtectionComponent for 11b must succeed");

				if (CubeActor && TargetMesh && Cuttable && CubeProt)
				{
					const FFrustumPlanes OutsideVol = MakeBoxVolume(FVector(100.0f, -60.0f, 40.0f), FVector(200.0f, 60.0f, 160.0f));
					const FFrustumPlanes Cut1Vol = MakeBoxVolume(FVector(-60.0f, -60.0f, 40.0f), FVector(-10.0f, 60.0f, 160.0f));
					const FFrustumPlanes Cut2Vol = MakeBoxVolume(FVector(-20.0f, -60.0f, 40.0f), FVector(20.0f, 60.0f, 160.0f));
					const FFrustumPlanes Cut3Vol = MakeBoxVolume(FVector(-100.0f, -100.0f, 0.0f), FVector(100.0f, 100.0f, 200.0f));

					bool bInitFailed = false;
					bPassed &= Check(PhotoCuttable::CanCut(CubeActor) &&
						!Cuttable->IntersectsPhotoVolume(OutsideVol, &bInitFailed) && !bInitFailed,
						"Outside volume must not intersect cube");
					bPassed &= Check(Cuttable->IntersectsPhotoVolume(Cut1Vol, &bInitFailed) && !bInitFailed,
						"Cut1 volume must intersect cube");

					auto ApplyCut = [&](const FFrustumPlanes& Vol, EMeshSubtractResult ExpectedStatus, const char* Label) -> bool
					{
						return ApplyCutToActor(*CubeActor, *Cuttable, *TargetMesh, Vol, ExpectedStatus, false, Label);
					};

					auto TraceZ = [&](float X) -> bool
					{
						FHitResult Hit;
						return World->LineTraceSingleByChannel(Hit, FVector(X, 0.0f, 200.0f), FVector(X, 0.0f, 0.0f), ECC_Visibility);
					};

					bPassed &= Check(TraceZ(-30.0f) && TraceZ(0.0f) && TraceZ(35.0f),
						"Intact cube must hit at X=-30, 0, 35");

					// Cut 1: remove [-50, -10], leaving [-10, 50]
					bPassed &= Check(ApplyCut(Cut1Vol, EMeshSubtractResult::Subtracted, "Cut1 solid subtraction must succeed"),
						"Cut1 must succeed");
					bPassed &= Check(Cuttable->GetMesh() != TargetMesh && Cuttable->GetMesh()->IsShown(true) &&
						!TargetMesh->IsShown(true),
						"Cut1 must make replacement visible/shown even when root TargetMesh is hidden");
					bPassed &= Check(!TraceZ(-30.0f) && TraceZ(0.0f) && TraceZ(35.0f),
						"After Cut1, X=-30 must miss while X=0 and X=35 hit");

					// Cut 2: remove [-20, 20], leaving [20, 50]
					bPassed &= Check(ApplyCut(Cut2Vol, EMeshSubtractResult::Subtracted, "Cut2 repeated solid subtraction must succeed"),
						"Cut2 must succeed");
					bPassed &= Check(!TraceZ(-30.0f) && !TraceZ(0.0f) && TraceZ(35.0f),
						"After Cut2, X=-30 and X=0 must miss while X=35 hits");

					// Cut 3: remove everything remaining
					bPassed &= Check(ApplyCut(Cut3Vol, EMeshSubtractResult::Removed, "Cut3 full removal must return Removed"),
						"Cut3 must succeed");
					bPassed &= Check(Cuttable->IsCompletelyRemoved() &&
						!Cuttable->IntersectsPhotoVolume(Cut3Vol) &&
						!TraceZ(-30.0f) && !TraceZ(0.0f) && !TraceZ(35.0f),
						"After Cut3 removal, actor must be completely removed and miss all raycasts");

					// Undo 3 times
					Cuttable->UndoPhotoCut();
					bPassed &= Check(!Cuttable->IsCompletelyRemoved() && !TraceZ(-30.0f) && !TraceZ(0.0f) && TraceZ(35.0f),
						"Undo 1 must restore Cut2 state");
					Cuttable->UndoPhotoCut();
					bPassed &= Check(!TraceZ(-30.0f) && TraceZ(0.0f) && TraceZ(35.0f),
						"Undo 2 must restore Cut1 state");
					Cuttable->UndoPhotoCut();
					bPassed &= Check(Cuttable->GetMesh() == TargetMesh && TargetMesh->IsShown(true) &&
						TraceZ(-30.0f) && TraceZ(0.0f) && TraceZ(35.0f),
						"Undo 3 must restore intact cube");

					// Repeated cuts + DiscardOldestPhotoCut
					bPassed &= Check(ApplyCut(Cut1Vol, EMeshSubtractResult::Subtracted, "Re-Cut1 for discard test"),
						"Re-Cut1 must succeed");
					bPassed &= Check(ApplyCut(Cut2Vol, EMeshSubtractResult::Subtracted, "Re-Cut2 for discard test"),
						"Re-Cut2 must succeed");
					const int32 CompsBeforeDiscard = CubeActor->GetComponents().Num();
					bPassed &= Check(Cuttable->GetPhotoCutHistoryCount() == 2,
						"History count must be 2 before DiscardOldestPhotoCut");
					Cuttable->DiscardOldestPhotoCut();
					bPassed &= Check(Cuttable->GetPhotoCutHistoryCount() == 1 &&
						CubeActor->GetComponents().Num() == CompsBeforeDiscard,
						"Discarding oldest intact entry must leave 1 history entry");
					bPassed &= Check(ApplyCut(Cut3Vol, EMeshSubtractResult::Removed, "Re-Cut3 for discard test"),
						"Re-Cut3 must succeed");
					const int32 CompsBeforeDiscard2 = CubeActor->GetComponents().Num();
					Cuttable->DiscardOldestPhotoCut();
					bPassed &= Check(Cuttable->GetPhotoCutHistoryCount() == 1 &&
						CubeActor->GetComponents().Num() == CompsBeforeDiscard2 - 1,
						"DiscardOldestPhotoCut of cut component must destroy old component");
					Cuttable->UndoPhotoCut();
					bPassed &= Check(!TraceZ(-30.0f) && !TraceZ(0.0f) && TraceZ(35.0f) &&
						Cuttable->GetPhotoCutHistoryCount() == 0,
						"Remaining UndoPhotoCut after discard must restore kept boundary");
					Cuttable->UndoPhotoCut(); // no-op when empty
					bPassed &= Check(!TraceZ(-30.0f) && !TraceZ(0.0f) && TraceZ(35.0f),
						"UndoPhotoCut on empty history must be a safe no-op");
				}
				if (CubeActor)
					World->DestroyActor(CubeActor);
				delete CubeMesh;
			}

			// 11c. Dynamic (Movable) physical photo piece via UPhotoCuttableComponent + PrepareConvexCollision & atomic rollback
			{
				FPhysScene* Scene = World->GetPhysicsScene();
				FStaticMeshData LMeshData = ConcaveMeshFixtures::MakeLWallMesh();
				const FMeshCutSolidInitResult LInit = CreateMeshCutSolidFromClosedMesh(LMeshData);
				bPassed &= Check(LInit.IsValid() && GetMeshCutSolidCellCount(*LInit.Solid) >= 2,
					"L-wall fixture must produce multi-cell FMeshCutSolid");

				if (LInit.IsValid())
				{
					FBodyInstance DynamicSettings;
					DynamicSettings.SetCollisionProfileName(FName("PhysicsActor"));
					DynamicSettings.bSimulatePhysics = true;
					DynamicSettings.bEnableGravity = true;
					DynamicSettings.CollisionEnabled = ECollisionEnabled::QueryAndPhysics;

					const FTransform PieceActorTransform(FQuat::Identity(), FVector(1000.0f, 0.0f, 200.0f));
					TUniquePtr<AActor> DeferredPiece = World->CreateDeferredActor(AStaticMeshActor::StaticClass(), NAME_None, &PieceActorTransform);
					auto* PieceActor = Cast<AStaticMeshActor>(DeferredPiece.get());
					auto* PieceCuttable = PieceActor
						? Cast<UPhotoCuttableComponent>(PieceActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, false))
						: nullptr;
					UStaticMeshComponent* PieceRoot = PieceActor ? PieceActor->GetStaticMeshComponent() : nullptr;

					FPhotoPuzzlePiece PieceMeta;
					PieceMeta.bPhotoCaptureTarget = true;
					if (PieceCuttable)
						PieceCuttable->SetPhotoPieceCaptureMetadata(PieceMeta);

					TUniquePtr<UStaticMesh> PieceMesh = PhotoCuttable::CreatePhotoMesh(
						PieceActor, LMeshData, TArray<UMaterial*>{}, INDEX_NONE);
					bPassed &= Check(PieceActor != nullptr && PieceCuttable != nullptr && PieceRoot != nullptr && PieceMesh != nullptr,
						"Deferred dynamic photo piece setup must succeed");

					if (PieceActor && PieceCuttable && PieceRoot && PieceMesh)
					{
						bPassed &= Check(PieceCuttable->IsPlacedPhotoPiece() && PieceCuttable->bCanBeCaptured,
							"SetPhotoPieceCaptureMetadata must mark placed photo piece and capture eligibility");

						const FTransform MeshRelTransform(FQuat::Identity(), FVector::ZeroVector, FVector(1.0f, 1.0f, 1.0f));
						UStaticMeshComponent* Staged = PieceCuttable->StagePhotoMesh(
							*PieceMesh, MeshRelTransform, &DynamicSettings, LInit.Solid.get());
						bPassed &= Check(Staged == PieceRoot &&
							!Staged->IsRegistered() &&
							Staged->GetBodyInstance().IsValidBodyInstance() &&
							!Staged->GetBodyInstance().IsInScene() &&
							Staged->GetBodyInstance().GetActor() != nullptr &&
							Staged->GetBodyInstance().GetActor()->is<physx::PxRigidDynamic>() != nullptr,
							"Movable StagePhotoMesh on deferred AStaticMeshActor must prepare detached PxRigidDynamic on root");

						if (Staged)
						{
							physx::PxRaycastBuffer PreHit;
							bPassed &= Check(!Scene->GetPhysXScene()->raycast(
								physx::PxVec3(1050.0f, 50.0f, 350.0f), physx::PxVec3(0.0f, 0.0f, -1.0f), 200.0f, PreHit),
								"Detached dynamic piece must not be hit in PhysX scene before AddToScene");

							bPassed &= Check(Staged->GetBodyInstance().AddToScene(),
								"Dynamic piece AddToScene must succeed");
							physx::PxRigidActor* PreparedActor = Staged->GetBodyInstance().GetActor();
							PieceCuttable->CommitPhotoMesh(Staged, std::move(PieceMesh), LInit.Solid, false, false);
							World->FinishSpawningActor(std::move(DeferredPiece));

							bPassed &= Check(PieceRoot->IsRegistered() &&
								PieceRoot->IsShown(true) &&
								PieceCuttable->IsSimulatingPhysics() &&
								PieceRoot->GetBodyInstance().GetActor() == PreparedActor,
								"FinishSpawningActor must adopt prepared convex body and keep PieceRoot visible/simulating");

							FHitResult HitBody, HitArm, HitNotch;
							const bool bHitBody = World->LineTraceSingleByChannel(HitBody, FVector(1050.0f, 50.0f, 350.0f), FVector(1050.0f, 50.0f, 150.0f), ECC_Visibility);
							const bool bHitArm = World->LineTraceSingleByChannel(HitArm, FVector(1150.0f, 50.0f, 350.0f), FVector(1150.0f, 50.0f, 150.0f), ECC_Visibility);
							const bool bHitNotch = World->LineTraceSingleByChannel(HitNotch, FVector(1150.0f, 150.0f, 350.0f), FVector(1150.0f, 150.0f, 150.0f), ECC_Visibility);
							bPassed &= Check(bHitBody && bHitArm && !bHitNotch,
								"Dynamic L-wall convex hulls must hit L arms and miss concave notch");

							const float StartZ = PieceActor->GetActorLocation().Z;
							Scene->Tick(1.0f / 30.0f);
							bPassed &= Check(PieceActor->GetActorLocation().Z < StartZ,
								"Dynamic photo piece must fall under gravity when FPhysScene ticks");
						}

						// Atomic rollback of staged + scene-added dynamic piece
						const size_t BodiesBefore = Scene->GetBodies().size();
						{
							const FTransform RollbackTransform(FQuat::Identity(), FVector(2000.0f, 0.0f, 200.0f));
							TUniquePtr<AActor> RollbackDeferred = World->CreateDeferredActor(AStaticMeshActor::StaticClass(), NAME_None, &RollbackTransform);
							auto* RollbackActor = Cast<AStaticMeshActor>(RollbackDeferred.get());
							auto* RollbackCuttable = RollbackActor
								? Cast<UPhotoCuttableComponent>(RollbackActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, false))
								: nullptr;
							TUniquePtr<UStaticMesh> RollbackMesh = PhotoCuttable::CreatePhotoMesh(
								RollbackActor, LMeshData, TArray<UMaterial*>{}, INDEX_NONE);
							if (RollbackCuttable && RollbackMesh)
							{
								UStaticMeshComponent* StagedRollback = RollbackCuttable->StagePhotoMesh(
									*RollbackMesh, FTransform::Identity, &DynamicSettings, LInit.Solid.get());
								bPassed &= Check(StagedRollback != nullptr &&
									StagedRollback->GetBodyInstance().AddToScene() &&
									Scene->GetBodies().size() == BodiesBefore + 1,
									"Rollback test piece must register in FPhysScene before rollback");
								RollbackCuttable->CancelStagedPhotoMesh(StagedRollback);
							}
						}
						physx::PxRaycastBuffer RollbackHit;
						bPassed &= Check(Scene->GetBodies().size() == BodiesBefore &&
							!Scene->GetPhysXScene()->raycast(
								physx::PxVec3(2050.0f, 50.0f, 350.0f), physx::PxVec3(0.0f, 0.0f, -1.0f), 200.0f, RollbackHit),
							"CancelStagedPhotoMesh + destroying deferred actor must atomically roll back FPhysScene body");

						World->DestroyActor(PieceActor);
					}
				}
			}

			// 11d. CutMode::Auto (closed solid vs OpenOrNonManifold surface fallback), SolidOnly rejection, SurfaceOnly, NonPositiveVolume non-fallback
			{
				// 11d-1. Open quad: SolidOnly rejects, Auto falls back to surface cut, repeats surface cut, and undoes cleanly
				UStaticMesh* OpenMesh = NewObject<UStaticMesh>();
				OpenMesh->MeshData = MakeOpenQuad(100.0f);
				OpenMesh->UseRuntimeTriangleMeshCollision();
				OpenMesh->RebuildRenderData();

				const FTransform PlaneTransform(FQuat::Identity(), FVector(0.0f, -1000.0f, 100.0f));
				auto* PlaneActor = World->SpawnActor<AStaticMeshActor>(NAME_None, &PlaneTransform);
				UStaticMeshComponent* PlaneComp = PlaneActor ? PlaneActor->GetStaticMeshComponent() : nullptr;
				if (PlaneComp)
					PlaneComp->SetMobility(EComponentMobility::Static);
				bPassed &= Check(PlaneActor != nullptr && PlaneComp != nullptr &&
					PlaneComp->TrySetStaticMeshWithCollision(OpenMesh, FName("BlockAll")),
					"Open quad AStaticMeshActor setup for 11d must succeed");
				auto* PlaneCuttable = PlaneActor
					? Cast<UPhotoCuttableComponent>(PlaneActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, true))
					: nullptr;

				if (PlaneActor && PlaneComp && PlaneCuttable)
				{
					const FFrustumPlanes Hole1 = MakeBoxVolume(FVector(-60.0f, -1030.0f, 50.0f), FVector(-10.0f, -970.0f, 150.0f));
					const FFrustumPlanes Hole2 = MakeBoxVolume(FVector(10.0f, -1030.0f, 50.0f), FVector(60.0f, -970.0f, 150.0f));

					// SolidOnly must reject OpenOrNonManifold
					PlaneCuttable->CutMode = EPhotoCutMode::SolidOnly;
					bool bInitFailed = false;
					FString InitReason;
					bPassed &= Check(!PlaneCuttable->IntersectsPhotoVolume(Hole1, &bInitFailed, &InitReason) &&
						bInitFailed && !InitReason.empty(),
						"CutMode::SolidOnly must reject OpenOrNonManifold in IntersectsPhotoVolume");
					FPhotoCutSubtractionResult SolidOnlySub;
					bPassed &= Check(!PlaneCuttable->SubtractPhotoVolume(Hole1, SolidOnlySub) &&
						SolidOnlySub.Status == EMeshSubtractResult::UnsupportedMesh &&
						!SolidOnlySub.bUsedSurfaceCut,
						"CutMode::SolidOnly must fail with UnsupportedMesh without surface fallback");

					// Auto must fall back to surface cut on OpenOrNonManifold
					PlaneCuttable->CutMode = EPhotoCutMode::Auto;
					bInitFailed = false;
					bPassed &= Check(PlaneCuttable->IntersectsPhotoVolume(Hole1, &bInitFailed) && !bInitFailed,
						"CutMode::Auto must accept OpenOrNonManifold via surface fallback");

					auto ApplySurfaceCut = [&](const FFrustumPlanes& Vol, const char* Label) -> bool
					{
						return ApplyCutToActor(*PlaneActor, *PlaneCuttable, *PlaneComp, Vol, EMeshSubtractResult::Subtracted, true, Label);
					};

					auto TracePlane = [&](float X, float Y) -> bool
					{
						FHitResult Hit;
						return World->LineTraceSingleByChannel(Hit, FVector(X, Y, 200.0f), FVector(X, Y, 0.0f), ECC_Visibility);
					};

					bPassed &= Check(TracePlane(-35.0f, -1000.0f) && TracePlane(35.0f, -1000.0f) && TracePlane(0.0f, -1000.0f),
						"Intact open quad must hit at X=-35, 0, 35");

					bPassed &= Check(ApplySurfaceCut(Hole1, "Surface Cut 1 on open quad must succeed"),
						"Surface Cut 1 must succeed");
					bPassed &= Check(PlaneCuttable->IsSurfaceCutActive() && !PlaneCuttable->IsCompletelyRemoved() &&
						!TracePlane(-35.0f, -1000.0f) && TracePlane(35.0f, -1000.0f) && TracePlane(0.0f, -1000.0f),
						"After Surface Cut 1, X=-35 hole must miss while X=0 and X=35 hit");

					bPassed &= Check(ApplySurfaceCut(Hole2, "Repeated Surface Cut 2 on open quad must succeed"),
						"Surface Cut 2 must succeed");
					bPassed &= Check(PlaneCuttable->IsSurfaceCutActive() &&
						!TracePlane(-35.0f, -1000.0f) && !TracePlane(35.0f, -1000.0f) && TracePlane(0.0f, -1000.0f),
						"After Surface Cut 2, both holes must miss while X=0 hits");

					PlaneCuttable->UndoPhotoCut();
					bPassed &= Check(PlaneCuttable->IsSurfaceCutActive() &&
						!TracePlane(-35.0f, -1000.0f) && TracePlane(35.0f, -1000.0f) && TracePlane(0.0f, -1000.0f),
						"Undo 1 on surface cut must restore Hole1-only surface state");

					PlaneCuttable->UndoPhotoCut();
					bPassed &= Check(!PlaneCuttable->IsSurfaceCutActive() &&
						TracePlane(-35.0f, -1000.0f) && TracePlane(35.0f, -1000.0f) && TracePlane(0.0f, -1000.0f),
						"Undo 2 on surface cut must restore intact open quad");
				}
				if (PlaneActor)
					World->DestroyActor(PlaneActor);
				delete OpenMesh;

				// 11d-2. Closed cube: Auto uses solid cut; SurfaceOnly uses surface cut
				UStaticMesh* ClosedMesh = NewObject<UStaticMesh>();
				ClosedMesh->MeshData = MakeClosedCube(100.0f);
				ClosedMesh->GetBodySetup()->FitBox(ClosedMesh->MeshData, false);
				const FTransform SolidCheckTransform(FQuat::Identity(), FVector(0.0f, -2000.0f, 100.0f));
				auto* SolidCheckActor = World->SpawnActor<AStaticMeshActor>(NAME_None, &SolidCheckTransform);
				UStaticMeshComponent* SolidCheckComp = SolidCheckActor ? SolidCheckActor->GetStaticMeshComponent() : nullptr;
				auto* SolidCheckCuttable = SolidCheckActor
					? Cast<UPhotoCuttableComponent>(SolidCheckActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, true))
					: nullptr;
				if (SolidCheckActor && SolidCheckComp && SolidCheckCuttable &&
					SolidCheckComp->TrySetStaticMeshWithCollision(ClosedMesh, FName("BlockAll")))
				{
					const FFrustumPlanes HalfCut = MakeBoxVolume(FVector(-60.0f, -2060.0f, 40.0f), FVector(0.0f, -1940.0f, 160.0f));

					SolidCheckCuttable->CutMode = EPhotoCutMode::Auto;
					FPhotoCutSubtractionResult AutoSub;
					bPassed &= Check(SolidCheckCuttable->SubtractPhotoVolume(HalfCut, AutoSub) &&
						AutoSub.Status == EMeshSubtractResult::Subtracted &&
						!AutoSub.bUsedSurfaceCut && AutoSub.RemainingSolid != nullptr,
						"Closed cube in CutMode::Auto must use solid cut");

					SolidCheckCuttable->CutMode = EPhotoCutMode::SurfaceOnly;
					FPhotoCutSubtractionResult SurfaceOnlySub;
					bPassed &= Check(SolidCheckCuttable->SubtractPhotoVolume(HalfCut, SurfaceOnlySub) &&
						SurfaceOnlySub.Status == EMeshSubtractResult::Subtracted &&
						SurfaceOnlySub.bUsedSurfaceCut && SurfaceOnlySub.RemainingSolid == nullptr,
						"Closed cube in CutMode::SurfaceOnly must use surface cut");
				}
				if (SolidCheckActor)
					World->DestroyActor(SolidCheckActor);
				delete ClosedMesh;

				// 11d-3. Inverted-winding closed cube (NonPositiveVolume) must NOT fall back to surface cut in CutMode::Auto
				UStaticMesh* InvertedMesh = NewObject<UStaticMesh>();
				InvertedMesh->MeshData = MakeClosedCube(100.0f);
				for (int32 idx = 0; idx + 2 < InvertedMesh->MeshData.Indices.Num(); idx += 3)
					std::swap(InvertedMesh->MeshData.Indices[idx + 1], InvertedMesh->MeshData.Indices[idx + 2]);
				InvertedMesh->GetBodySetup()->FitBox(InvertedMesh->MeshData, false);
				const FTransform InvTransform(FQuat::Identity(), FVector(0.0f, -3000.0f, 100.0f));
				auto* InvActor = World->SpawnActor<AStaticMeshActor>(NAME_None, &InvTransform);
				UStaticMeshComponent* InvComp = InvActor ? InvActor->GetStaticMeshComponent() : nullptr;
				auto* InvCuttable = InvActor
					? Cast<UPhotoCuttableComponent>(InvActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, true))
					: nullptr;
				if (InvActor && InvComp && InvCuttable &&
					InvComp->TrySetStaticMeshWithCollision(InvertedMesh, FName("BlockAll")))
				{
					const FFrustumPlanes InvCut = MakeBoxVolume(FVector(-60.0f, -3060.0f, 40.0f), FVector(0.0f, -2940.0f, 160.0f));
					InvCuttable->CutMode = EPhotoCutMode::Auto;
					bool bInvInitFailed = false;
					FPhotoCutSubtractionResult InvSub;
					bPassed &= Check(!InvCuttable->IntersectsPhotoVolume(InvCut, &bInvInitFailed) && bInvInitFailed,
						"NonPositiveVolume mesh must fail solid init without surface fallback in IntersectsPhotoVolume");
					bPassed &= Check(!InvCuttable->SubtractPhotoVolume(InvCut, InvSub) && !InvSub.bUsedSurfaceCut,
						"NonPositiveVolume mesh must fail without surface fallback in SubtractPhotoVolume");
				}
				if (InvActor)
					World->DestroyActor(InvActor);
				delete InvertedMesh;
			}

			// 11e. Policy matrix (bCanBeCut, bCanBeCaptured, bPlacedPhotoPiece, bPhotoCaptureTarget, UPhotoProtectionComponent) & DebugCutHalfExtent/EndPlay
			{
				const FTransform PolicyTransform(FQuat::Identity(), FVector(0.0f, 3000.0f, 100.0f));

				// Plain AStaticMeshActor without UPhotoCuttableComponent
				auto* PlainActor = World->SpawnActor<AStaticMeshActor>(NAME_None, &PolicyTransform);
				if (PlainActor)
				{
					PlainActor->bPhotoCaptureTarget = false;
					bPassed &= Check(!PhotoCuttable::CanCut(PlainActor) &&
						!PhotoCuttable::IsCutBlockedByProtection(PlainActor) &&
						PhotoCuttable::ResolveCaptureAction(PlainActor) == PhotoCuttable::ECaptureAction::None,
						"Plain AStaticMeshActor without capture flag must neither cut nor capture");

					PlainActor->bPhotoCaptureTarget = true;
					bPassed &= Check(!PhotoCuttable::CanCut(PlainActor) &&
						PhotoCuttable::ResolveCaptureAction(PlainActor) == PhotoCuttable::ECaptureAction::CloneActor &&
						PhotoCuttable::CanCloneActor(PlainActor) &&
						!PhotoCuttable::CanCapturePiece(PlainActor),
						"Plain AStaticMeshActor with bPhotoCaptureTarget=true must resolve to CloneActor");

					auto* PlainProt = Cast<UPhotoProtectionComponent>(
						PlainActor->AddComponent(UPhotoProtectionComponent::StaticClass(), NAME_None, true));
					if (PlainProt)
					{
						PlainProt->bBlockCapture = true;
						bPassed &= Check(PhotoCuttable::ResolveCaptureAction(PlainActor) == PhotoCuttable::ECaptureAction::None,
							"Protected plain AStaticMeshActor with bBlockCapture must resolve to None");
						PlainProt->bBlockCapture = false;
						bPassed &= Check(PhotoCuttable::ResolveCaptureAction(PlainActor) == PhotoCuttable::ECaptureAction::CloneActor,
							"Plain AStaticMeshActor with bBlockCapture=false must resolve to CloneActor");
					}
					World->DestroyActor(PlainActor);
				}

				// AStaticMeshActor with UPhotoCuttableComponent + UPhotoProtectionComponent matrix
				auto* CuttableActor = World->SpawnActor<AStaticMeshActor>(NAME_None, &PolicyTransform);
				auto* CuttableComp = CuttableActor
					? Cast<UPhotoCuttableComponent>(CuttableActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, true))
					: nullptr;
				auto* ProtComp = CuttableActor
					? Cast<UPhotoProtectionComponent>(CuttableActor->AddComponent(UPhotoProtectionComponent::StaticClass(), NAME_None, true))
					: nullptr;
				if (CuttableActor && CuttableComp && ProtComp)
				{
					ProtComp->bBlockOverwrite = false;
					ProtComp->bBlockCapture = false;

					// bCanBeCut combinations
					CuttableComp->bCanBeCut = true;
					bPassed &= Check(PhotoCuttable::CanCut(CuttableActor) &&
						!PhotoCuttable::IsCutBlockedByProtection(CuttableActor),
						"bCanBeCut=true with bBlockOverwrite=false must allow cutting");

					ProtComp->bBlockOverwrite = true;
					bPassed &= Check(!PhotoCuttable::CanCut(CuttableActor) &&
						PhotoCuttable::IsCutBlockedByProtection(CuttableActor),
						"bCanBeCut=true with bBlockOverwrite=true must block cutting via protection");

					CuttableComp->bCanBeCut = false;
					bPassed &= Check(!PhotoCuttable::CanCut(CuttableActor) &&
						!PhotoCuttable::IsCutBlockedByProtection(CuttableActor),
						"bCanBeCut=false must not report cut as blocked by protection");

					ProtComp->bBlockOverwrite = false;
					bPassed &= Check(!PhotoCuttable::CanCut(CuttableActor),
						"bCanBeCut=false with bBlockOverwrite=false must disallow cutting");

					// Capture combinations (attached UPhotoCuttableComponent must never fall through to CloneActor)
					CuttableActor->bPhotoCaptureTarget = true;
					CuttableComp->bCanBeCaptured = false;
					CuttableComp->SetPlacedPhotoPiece(false);
					bPassed &= Check(PhotoCuttable::ResolveCaptureAction(CuttableActor) == PhotoCuttable::ECaptureAction::None,
						"Cuttable actor with bCanBeCaptured=false and bPlacedPhotoPiece=false must NOT fall back to CloneActor");

					CuttableComp->bCanBeCaptured = true;
					bPassed &= Check(PhotoCuttable::ResolveCaptureAction(CuttableActor) == PhotoCuttable::ECaptureAction::ExtractPiece &&
						PhotoCuttable::CanCapturePiece(CuttableActor),
						"Cuttable actor with bCanBeCaptured=true must resolve to ExtractPiece");

					CuttableComp->bCanBeCaptured = false;
					CuttableComp->SetPlacedPhotoPiece(true);
					bPassed &= Check(PhotoCuttable::ResolveCaptureAction(CuttableActor) == PhotoCuttable::ECaptureAction::ExtractPiece,
						"Cuttable actor with bPlacedPhotoPiece=true must resolve to ExtractPiece");

					ProtComp->bBlockCapture = true;
					bPassed &= Check(PhotoCuttable::ResolveCaptureAction(CuttableActor) == PhotoCuttable::ECaptureAction::None &&
						!CuttableComp->CanBeCapturedAsPiece(),
						"Protected cuttable actor with bBlockCapture=true must resolve to None");
				}
				if (CuttableActor)
					World->DestroyActor(CuttableActor);

				// DebugCutHalfExtent + bDebugShowCavity + EndPlay restoration
				UStaticMesh* DebugMesh = NewObject<UStaticMesh>();
				DebugMesh->MeshData = MakeClosedCube(100.0f);
				DebugMesh->GetBodySetup()->FitBox(DebugMesh->MeshData, false);

				const FTransform DebugTransform(FQuat::Identity(), FVector(0.0f, 4000.0f, 100.0f));
				auto* DebugActor = World->SpawnActor<AStaticMeshActor>(NAME_None, &DebugTransform);
				UStaticMeshComponent* DebugComp = DebugActor ? DebugActor->GetStaticMeshComponent() : nullptr;
				auto* DebugCuttable = DebugActor
					? Cast<UPhotoCuttableComponent>(DebugActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, true))
					: nullptr;
				if (DebugActor && DebugComp && DebugCuttable)
				{
					DebugComp->SetMobility(EComponentMobility::Movable);
					bPassed &= Check(DebugComp->TrySetStaticMeshWithCollision(DebugMesh, FName("BlockAll")),
						"DebugCutHalfExtent cube setup must succeed");

					DebugCuttable->DebugCutHalfExtent = FVector(25.0f, 25.0f, 60.0f);
					DebugCuttable->bDebugShowCavity = true;

					auto TraceDebugZ = [&](float X) -> bool
					{
						FHitResult Hit;
						return World->LineTraceSingleByChannel(Hit, FVector(X, 4000.0f, 200.0f), FVector(X, 4000.0f, 0.0f), ECC_Visibility);
					};

					bPassed &= Check(TraceDebugZ(0.0f) && TraceDebugZ(40.0f),
						"Before DebugCutHalfExtent BeginPlay, both center X=0 and rim X=40 must hit");

					DebugCuttable->BeginPlay();
					bPassed &= Check(DebugCuttable->HasDebugPhotoCut() &&
						DebugComp->GetStaticMesh() != DebugMesh &&
						DebugComp->GetMobility() == EComponentMobility::Static &&
						!TraceDebugZ(0.0f) && TraceDebugZ(40.0f),
						"After DebugCutHalfExtent BeginPlay, center cavity X=0 must miss while outer rim X=40 hits");

					DebugCuttable->EndPlay();
					bPassed &= Check(!DebugCuttable->HasDebugPhotoCut() &&
						DebugComp->GetStaticMesh() == DebugMesh &&
						DebugComp->GetMobility() == EComponentMobility::Movable &&
						DebugComp->GetCollisionProfileName() == FName("BlockAll") &&
						TraceDebugZ(0.0f) && TraceDebugZ(40.0f),
						"After EndPlay, original mesh, mobility, collision, and center hit must be restored");
				}
				if (DebugActor)
					World->DestroyActor(DebugActor);
				delete DebugMesh;
			}

			// 11f. End-to-end capture -> deferred spawn -> cut -> rewind without PhotoPuzzlePolicy.lua
			{
				UStaticMesh* SrcMesh = NewObject<UStaticMesh>();
				SrcMesh->MeshData = MakeClosedCube(100.0f);
				SrcMesh->GetBodySetup()->FitBox(SrcMesh->MeshData, false);

				const FTransform SrcTransform(FQuat::Identity(), FVector(0.0f, 5000.0f, 100.0f));
				auto* SrcActor = World->SpawnActor<AStaticMeshActor>(NAME_None, &SrcTransform);
				UStaticMeshComponent* SrcComp = SrcActor ? SrcActor->GetStaticMeshComponent() : nullptr;
				auto* SrcCuttable = SrcActor
					? Cast<UPhotoCuttableComponent>(SrcActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, true))
					: nullptr;
				bPassed &= Check(SrcActor != nullptr && SrcComp != nullptr && SrcCuttable != nullptr &&
					SrcComp->TrySetStaticMeshWithCollision(SrcMesh, FName("BlockAll")),
					"Source cuttable actor setup for 11f must succeed");

				if (SrcActor && SrcComp && SrcCuttable)
				{
					SrcCuttable->bCanBeCaptured = true;
					const FTransform CaptureAnchor(FQuat::Identity(), FVector(0.0f, 5000.0f, 100.0f));
					const FMatrix WorldToCaptureAnchor = CaptureAnchor.GetLocalMatrix().Inverse();
					const FFrustumPlanes CaptureVol = MakeBoxVolume(
						FVector(0.0f, 4940.0f, 40.0f), FVector(60.0f, 5060.0f, 160.0f));

					PhotoCaptureCameraMath::FPhotoCaptureCandidate Candidate;
					Candidate.SourceMesh = &SrcMesh->GetMeshData();
					Candidate.ExistingSolid = SrcCuttable->GetPhotoCutSolid();
					Candidate.InitialSolidResult = &SrcMesh->GetOrCreateInitialCutSolid();
					Candidate.LocalBounds = SrcComp->CalcLocalBounds();
					Candidate.MeshToWorld = SrcComp->GetWorldMatrix();
					Candidate.BoxToWorld = FTransform(SrcComp->GetWorldRotation(), SrcComp->GetWorldLocation(), SrcComp->GetWorldScale3D());
					Candidate.MeshInBox = FTransform::Identity;
					Candidate.Mobility = SrcComp->GetMobility();
					Candidate.Body = &SrcComp->GetBodyInstance();
					Candidate.bBodyValid = SrcComp->GetBodyInstance().IsValidBodyInstance();
					Candidate.bSimulatePhysics = false;
					Candidate.bPhotoCaptureTarget = SrcCuttable->bCanBeCaptured;
					Candidate.bEnforceCaptureTargetFlag = false;
					Candidate.bCanCapture = true;
					Candidate.bShownInGame = true;
					Candidate.bHasDebugCut = false;

					FPhotoPuzzlePiece Piece;
					FString ExtractErr;
					const auto ExtractStatus = PhotoCaptureCameraMath::ExtractPieceNonDestructive(
						Candidate, CaptureAnchor, WorldToCaptureAnchor, CaptureVol, Piece, &ExtractErr);
					bPassed &= Check(ExtractStatus == PhotoCaptureCameraMath::EPhotoExtractStatus::Extracted &&
						Piece.bPhotoCaptureTarget,
						"ExtractPieceNonDestructive from UPhotoCuttableComponent must extract half-cube piece");

					if (ExtractStatus == PhotoCaptureCameraMath::EPhotoExtractStatus::Extracted)
					{
						const FTransform PlacedAnchor(FQuat::Identity(), FVector(500.0f, 5000.0f, 100.0f));
						const FTransform PieceWorldPose(
							PlacedAnchor.Rotation * Piece.BoxInPhoto.Rotation,
							PlacedAnchor.Location + PlacedAnchor.Rotation.RotateVector(Piece.BoxInPhoto.Location),
							Piece.BoxInPhoto.Scale);

						TUniquePtr<AActor> DeferredPlaced = World->CreateDeferredActor(
							AStaticMeshActor::StaticClass(), NAME_None, &PieceWorldPose);
						auto* PlacedActor = Cast<AStaticMeshActor>(DeferredPlaced.get());
						auto* PlacedCuttable = PlacedActor
							? Cast<UPhotoCuttableComponent>(PlacedActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, false))
							: nullptr;
						TUniquePtr<UStaticMesh> PlacedMesh = PhotoCuttable::CreatePhotoMesh(
							PlacedActor, Piece.CapturedMesh, Piece.Materials, Piece.CutMaterialSlot);
						bPassed &= Check(PlacedActor != nullptr && PlacedCuttable != nullptr && PlacedMesh != nullptr,
							"Deferred placed photo piece actor and UPhotoCuttableComponent creation must succeed");

						if (PlacedActor && PlacedCuttable && PlacedMesh)
						{
							PlacedCuttable->SetPhotoPieceCaptureMetadata(Piece);
							PlacedCuttable->bCanBeCaptured = false;
							bPassed &= Check(PlacedCuttable->IsPlacedPhotoPiece() &&
								PlacedCuttable->CanBeCapturedAsPiece() &&
								PhotoCuttable::ResolveCaptureAction(PlacedActor) == PhotoCuttable::ECaptureAction::ExtractPiece,
								"Placed photo piece must remain capturable via bPlacedPhotoPiece without Lua policy");

							UStaticMeshComponent* Staged = PlacedCuttable->StagePhotoMesh(
								*PlacedMesh, FTransform::Identity, Piece.PhysicsSettings.get(), nullptr);
							bPassed &= Check(Staged != nullptr && Staged->GetBodyInstance().AddToScene(),
								"Staging and registering static placed photo piece must succeed");
							if (Staged)
							{
								PlacedCuttable->CommitPhotoMesh(Staged, std::move(PlacedMesh), Piece.CapturedSolid, false, false);
								World->FinishSpawningActor(std::move(DeferredPlaced));

								auto TracePlaced = [&](float X) -> bool
								{
									FHitResult Hit;
									return World->LineTraceSingleByChannel(
										Hit, FVector(X, 5000.0f, 220.0f), FVector(X, 5000.0f, 0.0f), ECC_Visibility);
								};
								bPassed &= Check(TracePlaced(525.0f) && !TracePlaced(475.0f),
									"Placed photo piece must hit at X=525 and miss outside piece at X=475");

								// Re-capture placed piece without Lua policy
								UStaticMeshComponent* PlacedComp = PlacedCuttable->GetMesh();
								PhotoCaptureCameraMath::FPhotoCaptureCandidate ReCap;
								ReCap.SourceMesh = &PlacedComp->GetStaticMesh()->GetMeshData();
								ReCap.ExistingSolid = PlacedCuttable->GetPhotoCutSolid();
								ReCap.LocalBounds = PlacedComp->CalcLocalBounds();
								ReCap.MeshToWorld = PlacedComp->GetWorldMatrix();
								ReCap.BoxToWorld = FTransform(PlacedComp->GetWorldRotation(), PlacedComp->GetWorldLocation(), PlacedComp->GetWorldScale3D());
								ReCap.MeshInBox = FTransform::Identity;
								ReCap.Mobility = PlacedComp->GetMobility();
								ReCap.Body = &PlacedComp->GetBodyInstance();
								ReCap.bBodyValid = PlacedComp->GetBodyInstance().IsValidBodyInstance();
								ReCap.bEnforceCaptureTargetFlag = false;
								ReCap.bCanCapture = true;
								ReCap.bShownInGame = true;
								FPhotoPuzzlePiece RePiece;
								const FFrustumPlanes ReVol = MakeBoxVolume(
									FVector(510.0f, 4940.0f, 40.0f), FVector(560.0f, 5060.0f, 160.0f));
								bPassed &= Check(PhotoCaptureCameraMath::ExtractPieceNonDestructive(
									ReCap, PlacedAnchor, PlacedAnchor.GetLocalMatrix().Inverse(), ReVol, RePiece) ==
									PhotoCaptureCameraMath::EPhotoExtractStatus::Extracted,
									"Re-extracting placed photo piece must succeed");

								// Cut and rewind the placed piece
								bPassed &= ApplyCutToActor(*PlacedActor, *PlacedCuttable, *PlacedComp, ReVol,
									EMeshSubtractResult::Subtracted, false,
									"Cutting placed photo piece must succeed");
								bPassed &= Check(!TracePlaced(525.0f),
									"After cutting placed photo piece at X=[510,560], ray at X=525 must miss");

								PlacedCuttable->UndoPhotoCut();
								bPassed &= Check(TracePlaced(525.0f),
									"After UndoPhotoCut on placed photo piece, ray at X=525 must hit again");
							}
							World->DestroyActor(PlacedActor);
						}
					}
				}
				if (SrcActor)
					World->DestroyActor(SrcActor);
				delete SrcMesh;

				// Verify PhotoPuzzlePolicy.lua has been removed from the repo
				fs::path SearchDir = fs::current_path();
				while (!SearchDir.empty() && !fs::exists(SearchDir / "MyProject" / "Content"))
				{
					fs::path Parent = SearchDir.parent_path();
					if (Parent == SearchDir)
						break;
					SearchDir = std::move(Parent);
				}
				if (fs::exists(SearchDir / "MyProject" / "Content"))
				{
					bPassed &= Check(!fs::exists(SearchDir / "MyProject" / "Content" / "Scripts" / "PhotoPuzzlePolicy.lua"),
						"PhotoPuzzlePolicy.lua must be deleted from MyProject/Content/Scripts");
				}
			}

			World->DestroyWorld();
		}
		delete World;

		// 11g. PIE EndPlay regression: UPhotoCuttableComponent::EndPlay destroys sibling result/history components
		// while AActor::EndPlay iterates over its component snapshot.
		UWorld* PieWorld = UWorld::CreateWorld(EWorldType::PIE, false, FName("PhotoCuttableEndPlayWorld"), &PhysicsSystem);
		bPassed &= Check(PieWorld != nullptr && PieWorld->GetPhysicsScene() != nullptr,
			"PIE UWorld::CreateWorld must succeed for EndPlay regression test");
		if (PieWorld && PieWorld->GetPhysicsScene())
		{
			UStaticMesh* PieCube = NewObject<UStaticMesh>();
			PieCube->MeshData = MakeClosedCube(100.0f);
			PieCube->GetBodySetup()->FitBox(PieCube->MeshData, false);

			const FTransform ActorPose(FQuat::Identity(), FVector(0.0f, 6000.0f, 100.0f));
			auto* PieActor = PieWorld->SpawnActor<AStaticMeshActor>(NAME_None, &ActorPose);
			UStaticMeshComponent* PieMeshComp = PieActor ? PieActor->GetStaticMeshComponent() : nullptr;
			auto* PieCuttable = PieActor
				? Cast<UPhotoCuttableComponent>(PieActor->AddComponent(UPhotoCuttableComponent::StaticClass(), NAME_None, true))
				: nullptr;
			if (PieMeshComp)
			{
				PieMeshComp->SetStaticMesh(PieCube);
				PieMeshComp->SetCollisionProfileName(FName("BlockAll"));
			}
			PieWorld->BeginPlay();
			PieWorld->Tick(1.0f / 60.0f);
			bPassed &= Check(PieActor != nullptr && PieMeshComp != nullptr && PieCuttable != nullptr &&
				PieMeshComp->IsPhysicsStateCreated(),
				"PIE EndPlay regression actor setup must succeed");

			if (PieActor && PieMeshComp && PieCuttable)
			{
				auto CutPie = [&](const FFrustumPlanes& Vol, const char* Label) -> bool
				{
					FPhotoCutSubtractionResult Sub;
					if (!PieCuttable->SubtractPhotoVolume(Vol, Sub) || Sub.Status != EMeshSubtractResult::Subtracted)
						return Check(false, Label);
					TUniquePtr<UStaticMesh> Rem = PhotoCuttable::CreatePhotoMesh(
						PieActor, std::move(Sub.RemainingMesh), TArray<UMaterial*>{}, Sub.CutMaterialSlot);
					if (!Rem)
						return Check(false, Label);
					UStaticMeshComponent* Staged = PieCuttable->StagePhotoMesh(*Rem, PieMeshComp->GetTransform(), nullptr, nullptr);
					if (!Staged || !Staged->GetBodyInstance().AddToScene())
					{
						PieCuttable->CancelStagedPhotoMesh(Staged);
						return Check(false, Label);
					}
					PieCuttable->CommitPhotoMesh(Staged, std::move(Rem), std::move(Sub.RemainingSolid), true, Sub.bUsedSurfaceCut);
					return true;
				};

				bPassed &= CutPie(MakeBoxVolume(FVector(25.0f, 5940.0f, 40.0f), FVector(60.0f, 6060.0f, 160.0f)),
					"First PIE cut before EndPlay regression must succeed");
				bPassed &= CutPie(MakeBoxVolume(FVector(0.0f, 5940.0f, 40.0f), FVector(25.0f, 6060.0f, 160.0f)),
					"Second PIE cut before EndPlay regression must succeed");
			}

			// Must not crash with use-after-free when AActor::EndPlay iterates past destroyed sibling components
			PieWorld->DestroyWorld();
			delete PieCube;
		}
		delete PieWorld;

		PhysicsSystem.Shutdown();
	}

	// 12. APortalActor backdrop foreground hiding & non-destructive capture (ADR 0006)
	{
		FPhysicsSystem PhysicsSystem;
		bPassed &= Check(PhysicsSystem.Init(), "FPhysicsSystem::Init must succeed for APortalActor tests");

		UWorld* World = UWorld::CreateWorld(EWorldType::EditorPreview, false, FName("PortalBackdropTestWorld"), &PhysicsSystem);
		bPassed &= Check(World != nullptr && World->GetPhysicsScene() != nullptr,
			"Headless UWorld::CreateWorld must succeed for APortalActor tests");
		if (World && World->GetPhysicsScene())
		{
			World->SetPreviewPhysicsEnabled(true);
			const FVector CamLoc(0.0f, 0.0f, 100.0f);
			const FRotator CamRot(0.0f, 0.0f, 0.0f);
			const float VFov = PhotoCaptureCameraMath::ComputeCroppedVerticalFovDeg(60.0f, 0.8f);
			const FMinimalViewInfo POV = PhotoCaptureCameraMath::BuildCaptureView(
				CamLoc, CamRot, 1.5f, 10.0f, 100000.0f, VFov);
			const FFrustumPlanes CaptureVol = PhotoCaptureCameraMath::BuildWorldCaptureVolume(POV, 600.0f);

			const FTransform InsideDefaultPose(FQuat::Identity(), FVector(300.0f, 0.0f, 100.0f));
			const FTransform InsideCapturablePose(FQuat::Identity(), FVector(350.0f, 40.0f, 100.0f));
			const FTransform OutsidePose(FQuat::Identity(), FVector(1200.0f, 0.0f, 100.0f));
			const FTransform ProtectedPose(FQuat::Identity(), FVector(320.0f, -40.0f, 100.0f));
			const FTransform EdgePose(FQuat::Identity(), FVector(670.0f, 0.0f, 100.0f));

			auto* PortalDefault = World->SpawnActor<APortalActor>(FName("PortalDefault"), &InsideDefaultPose);
			auto* PortalCapturable = World->SpawnActor<APortalActor>(FName("PortalCapturable"), &InsideCapturablePose);
			auto* PortalOutside = World->SpawnActor<APortalActor>(FName("PortalOutside"), &OutsidePose);
			auto* PortalProtected = World->SpawnActor<APortalActor>(FName("PortalProtected"), &ProtectedPose);
			auto* PortalEdgeMesh = World->SpawnActor<APortalActor>(FName("PortalEdgeMesh"), &EdgePose);

			bPassed &= Check(PortalDefault != nullptr && PortalCapturable != nullptr &&
				PortalOutside != nullptr && PortalProtected != nullptr && PortalEdgeMesh != nullptr,
				"Spawning APortalActor test actors must succeed");

			if (PortalDefault && PortalCapturable && PortalOutside && PortalProtected && PortalEdgeMesh)
			{
				bPassed &= Check(!PortalDefault->bPhotoCaptureTarget,
					"APortalActor::bPhotoCaptureTarget must default to false (ADR 0006)");

				PortalDefault->bRequiresPower = true;
				PortalDefault->SetPowerSourceState("PadA", true);

				PortalCapturable->bPhotoCaptureTarget = true;
				PortalOutside->bPhotoCaptureTarget = true;

				auto* Prot = Cast<UPhotoProtectionComponent>(
					PortalProtected->AddComponent(UPhotoProtectionComponent::StaticClass(), NAME_None, true));
				bPassed &= Check(Prot != nullptr && !PhotoProtection::CanCapture(PortalProtected),
					"APortalActor with default UPhotoProtectionComponent must be capture-protected");

				UStaticMesh* EdgeMesh = NewObject<UStaticMesh>();
				EdgeMesh->MeshData = MakeClosedCube(200.0f);
				EdgeMesh->GetBodySetup()->FitBox(EdgeMesh->MeshData, false);
				UStaticMeshComponent* Cut = PortalEdgeMesh->StagePhotoCut(*EdgeMesh);
				bPassed &= Check(Cut != nullptr && Cut->GetBodyInstance().AddToScene(),
					"Staging CutFrame on APortalActor for edge intersection test must succeed");
				if (Cut)
				{
					TUniquePtr<UStaticMesh> OwnedEdgeMesh(EdgeMesh);
					PortalEdgeMesh->CommitPhotoCut(Cut, std::move(OwnedEdgeMesh), CaptureVol);
				}
				else
				{
					delete EdgeMesh;
				}

				// 12a. Portal backdrop hiding classification & shared frustum helpers without cloning policy (ADR 0006)
				bPassed &= Check(PhotoBackdropCapture::ShouldHidePortalInBackdrop(*PortalDefault, CaptureVol),
					"APortalActor inside capture volume with bPhotoCaptureTarget=false must hide in backdrop (ADR 0006)");
				bPassed &= Check(PhotoBackdropCapture::ShouldHidePortalInBackdrop(*PortalCapturable, CaptureVol),
					"APortalActor inside capture volume with bPhotoCaptureTarget=true must hide in backdrop");
				bPassed &= Check(!PhotoBackdropCapture::ShouldHidePortalInBackdrop(*PortalOutside, CaptureVol),
					"APortalActor outside capture volume must not hide in backdrop");
				bPassed &= Check(!PhotoBackdropCapture::ShouldHidePortalInBackdrop(*PortalProtected, CaptureVol),
					"Protected APortalActor must not hide in backdrop");
				bPassed &= Check(PhotoBackdropCapture::ShouldHidePortalInBackdrop(*PortalEdgeMesh, CaptureVol),
					"Cut APortalActor whose CutFrame mesh intersects volume must hide in backdrop");
				bPassed &= Check(PhotoCaptureCameraMath::VolumeMayIntersectActorMeshes(CaptureVol, *PortalEdgeMesh, false) &&
					!PhotoCaptureCameraMath::IsPointInsideVolume(CaptureVol, PortalEdgeMesh->GetActorLocation(), 40.0f) &&
					PhotoCaptureCameraMath::IsPointInsideVolume(CaptureVol, PortalDefault->GetActorLocation(), 40.0f),
					"Shared PhotoCaptureCameraMath volume helpers must distinguish center-inside vs edge-mesh-intersecting portals");

				TArray<TWeakObjectPtr<AActor>> PortalForeground;
				APortalActor* CandidatePortals[] = {PortalDefault, PortalCapturable, PortalOutside, PortalProtected, PortalEdgeMesh};
				for (APortalActor* Portal : CandidatePortals)
				{
					if (PhotoBackdropCapture::ShouldHidePortalInBackdrop(*Portal, CaptureVol))
						PortalForeground.Add(Portal);
				}
				const TArray<AActor*> ResolvedPortals = PhotoBackdropCapture::CollectForegroundActors(World, PortalForeground);
				bPassed &= Check(ResolvedPortals.Num() == 3 &&
					ResolvedPortals.Find(PortalDefault) != INDEX_NONE &&
					ResolvedPortals.Find(PortalCapturable) != INDEX_NONE &&
					ResolvedPortals.Find(PortalEdgeMesh) != INDEX_NONE &&
					ResolvedPortals.Find(PortalOutside) == INDEX_NONE &&
					ResolvedPortals.Find(PortalProtected) == INDEX_NONE,
					"ShouldHidePortalInBackdrop + CollectForegroundActors must gather only unprotected in-volume portals for backdrop hiding");

				// 12b. FScopedHideForegroundActors / ResolveBackdropWithHiddenForeground hides portal primitives and restores exact visibility & operational state
				struct FPrimitiveSnapshot
				{
					UPrimitiveComponent* Comp = nullptr;
					bool bVisible = false;
					bool bHiddenInGame = false;
				};
				auto SnapshotPrimitives = [](AActor& Actor) -> TArray<FPrimitiveSnapshot>
				{
					TArray<FPrimitiveSnapshot> Out;
					for (UActorComponent* Comp : Actor.GetComponents())
					{
						if (auto* Prim = Cast<UPrimitiveComponent>(Comp))
							Out.Add({Prim, Prim->IsVisible(), Prim->IsHiddenInGame()});
					}
					return Out;
				};
				auto AllPrimitivesHidden = [](const AActor& Actor) -> bool
				{
					bool bHasAny = false;
					for (UActorComponent* Comp : Actor.GetComponents())
					{
						if (const auto* Prim = Cast<UPrimitiveComponent>(Comp))
						{
							bHasAny = true;
							if (Prim->IsVisible() || !Prim->IsHiddenInGame() || Prim->IsShown(true) || Prim->IsShown(false))
								return false;
						}
					}
					return bHasAny;
				};
				auto SnapshotMatches = [](const TArray<FPrimitiveSnapshot>& Snap) -> bool
				{
					for (const FPrimitiveSnapshot& Entry : Snap)
					{
						if (!Entry.Comp || Entry.Comp->IsVisible() != Entry.bVisible ||
							Entry.Comp->IsHiddenInGame() != Entry.bHiddenInGame)
						{
							return false;
						}
					}
					return !Snap.IsEmpty();
				};

				const TArray<FPrimitiveSnapshot> DefaultBefore = SnapshotPrimitives(*PortalDefault);
				const TArray<FPrimitiveSnapshot> CapturableBefore = SnapshotPrimitives(*PortalCapturable);
				const TArray<FPrimitiveSnapshot> EdgeBefore = SnapshotPrimitives(*PortalEdgeMesh);
				const bool bDefaultShownGameBefore = PortalDefault->IsVisualShown(true);
				const bool bDefaultShownEditorBefore = PortalDefault->IsVisualShown(false);
				const bool bDefaultOpBefore = PortalDefault->IsOperational();
				const bool bCapturableOpBefore = PortalCapturable->IsOperational();
				const bool bEdgeOpBefore = PortalEdgeMesh->IsOperational();

				bPassed &= Check(bDefaultShownGameBefore && bDefaultShownEditorBefore && bDefaultOpBefore &&
					bCapturableOpBefore && !bEdgeOpBefore && EdgeBefore.Num() >= 3,
					"Pre-backdrop portal visibility and operational state baseline must be valid");

				const TSharedPtr<UTexture2D> PrimaryTex(NewObject<UTexture2D>());
				const TSharedPtr<UTexture2D> BackdropTex(NewObject<UTexture2D>());
				bool bHiddenInBackdropPass = false;
				bool bOutsideStillShownInPass = false;
				const TSharedPtr<UTexture2D> ResolvedBackdrop = PhotoBackdropCapture::ResolveBackdropWithHiddenForeground(
					World, PortalForeground, PrimaryTex,
					[&]() -> TSharedPtr<UTexture2D>
					{
						bHiddenInBackdropPass =
							!PortalDefault->IsVisualShown(true) && !PortalDefault->IsVisualShown(false) &&
							!PortalCapturable->IsVisualShown(true) && !PortalCapturable->IsVisualShown(false) &&
							AllPrimitivesHidden(*PortalDefault) &&
							AllPrimitivesHidden(*PortalCapturable) &&
							AllPrimitivesHidden(*PortalEdgeMesh);
						bOutsideStillShownInPass = PortalOutside->IsVisualShown(true);
						return BackdropTex;
					});

				bPassed &= Check(ResolvedBackdrop == BackdropTex && bHiddenInBackdropPass && bOutsideStillShownInPass,
					"ResolveBackdropWithHiddenForeground must hide in-volume portal primitives during backdrop pass without hiding outside portals");
				bPassed &= Check(PortalDefault->IsVisualShown(true) == bDefaultShownGameBefore &&
					PortalDefault->IsVisualShown(false) == bDefaultShownEditorBefore &&
					PortalDefault->IsOperational() == bDefaultOpBefore &&
					PortalDefault->GetActivePowerCount() == 1 &&
					PortalCapturable->IsOperational() == bCapturableOpBefore &&
					PortalEdgeMesh->IsOperational() == bEdgeOpBefore &&
					SnapshotMatches(DefaultBefore) &&
					SnapshotMatches(CapturableBefore) &&
					SnapshotMatches(EdgeBefore),
					"Portal visibility, per-component flags, and operational state must be restored after backdrop pass");

				// Failed backdrop pass must still restore all portal component flags and operational state
				const TSharedPtr<UTexture2D> FallbackBackdrop = PhotoBackdropCapture::ResolveBackdropWithHiddenForeground(
					World, PortalForeground, PrimaryTex,
					[]() -> TSharedPtr<UTexture2D> { return nullptr; });
				bPassed &= Check(FallbackBackdrop == PrimaryTex &&
					PortalDefault->IsVisualShown(true) &&
					PortalDefault->IsOperational() == bDefaultOpBefore &&
					SnapshotMatches(DefaultBefore) &&
					SnapshotMatches(CapturableBefore) &&
					SnapshotMatches(EdgeBefore),
					"Failed backdrop pass must still restore portal visibility and operational state");
			}

			World->DestroyWorld();
		}
		delete World;
		PhysicsSystem.Shutdown();
	}

	if (!bPassed)
		return 1;

	std::cout << "All PhotoCaptureCamera tests passed.\n";
	return 0;
}
