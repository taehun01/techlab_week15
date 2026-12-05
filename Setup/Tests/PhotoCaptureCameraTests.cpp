#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoAsset.h"
#include "Gameplay/PhotoPuzzle/PhotoBackdropCapture.h"
#include "Gameplay/PhotoPuzzle/PhotoCaptureCameraMath.h"
#include "Gameplay/PhotoPuzzle/PhotoProtection.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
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

			// 10a. Multi-hull detached prepare, atomic scene registration, simulation, and rollback
			{
				const FTransform SpawnTransform(FQuat::Identity(), FVector(0.0f, 0.0f, 200.0f), FVector(1.0f, 1.0f, 1.0f));
				TUniquePtr<AActor> DeferredActor = World->CreateDeferredActor(AStaticMeshActor::StaticClass(), NAME_None, &SpawnTransform);
				auto* MeshActor = Cast<AStaticMeshActor>(DeferredActor.get());
				UStaticMeshComponent* Comp = MeshActor ? MeshActor->GetStaticMeshComponent() : nullptr;
				bPassed &= Check(Comp != nullptr, "Deferred AStaticMeshActor must have UStaticMeshComponent");

				if (Comp)
				{
					Comp->SetMobility(EComponentMobility::Movable);
					FBodyInstance Settings;
					Settings.SetCollisionProfileName(FName("PhysicsActor"));
					Settings.bSimulatePhysics = true;
					Settings.bEnableGravity = true;
					Settings.CollisionEnabled = ECollisionEnabled::QueryAndPhysics;

					TArray<TArray<FVector>> Hulls;
					Hulls.Add(MakeBoxHull(FVector(-30.0f, -10.0f, -10.0f), FVector(-10.0f, 10.0f, 10.0f)));
					Hulls.Add(MakeBoxHull(FVector(10.0f, -10.0f, -10.0f), FVector(30.0f, 10.0f, 10.0f)));

					bPassed &= Check(Comp->PrepareConvexCollision(std::move(Hulls), Settings),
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
						const FTransform RollbackTransform(FQuat::Identity(), FVector(300.0f, 0.0f, 200.0f));
						TUniquePtr<AActor> UnaddedActor = World->CreateDeferredActor(AStaticMeshActor::StaticClass(), NAME_None, &RollbackTransform);
						auto* UnaddedComp = Cast<AStaticMeshActor>(UnaddedActor.get())->GetStaticMeshComponent();
						UnaddedComp->SetMobility(EComponentMobility::Movable);
						TArray<TArray<FVector>> SingleHull;
						SingleHull.Add(MakeBoxHull(FVector(-10.0f, -10.0f, -10.0f), FVector(10.0f, 10.0f, 10.0f)));
						bPassed &= Check(UnaddedComp->PrepareConvexCollision(std::move(SingleHull), Settings),
							"Rollback actor 1 PrepareConvexCollision must succeed");
					}
					bPassed &= Check(Scene->GetBodies().size() == BodiesBefore,
						"Destroying unadded deferred actor must leave FPhysScene body count unchanged");

					{
						const FTransform RollbackTransform(FQuat::Identity(), FVector(400.0f, 0.0f, 200.0f));
						TUniquePtr<AActor> AddedActor = World->CreateDeferredActor(AStaticMeshActor::StaticClass(), NAME_None, &RollbackTransform);
						auto* AddedComp = Cast<AStaticMeshActor>(AddedActor.get())->GetStaticMeshComponent();
						AddedComp->SetMobility(EComponentMobility::Movable);
						TArray<TArray<FVector>> SingleHull;
						SingleHull.Add(MakeBoxHull(FVector(-10.0f, -10.0f, -10.0f), FVector(10.0f, 10.0f, 10.0f)));
						bPassed &= Check(AddedComp->PrepareConvexCollision(std::move(SingleHull), Settings) &&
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
				const FTransform ScaledTransform(FQuat::Identity(), FVector(0.0f, 500.0f, 100.0f), FVector(2.0f, 3.0f, 0.5f));
				TUniquePtr<AActor> ScaledActor = World->CreateDeferredActor(AStaticMeshActor::StaticClass(), NAME_None, &ScaledTransform);
				auto* Comp = Cast<AStaticMeshActor>(ScaledActor.get())->GetStaticMeshComponent();
				Comp->SetMobility(EComponentMobility::Movable);

				FBodyInstance Settings;
				Settings.SetCollisionProfileName(FName("PhysicsActor"));
				Settings.bSimulatePhysics = true;
				Settings.bEnableGravity = false;
				Settings.CollisionEnabled = ECollisionEnabled::QueryAndPhysics;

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
				const FTransform MirroredTransform(FQuat::Identity(), FVector(0.0f, 1000.0f, 100.0f), FVector(-2.0f, 1.5f, 1.0f));
				TUniquePtr<AActor> MirroredActor = World->CreateDeferredActor(AStaticMeshActor::StaticClass(), NAME_None, &MirroredTransform);
				auto* MirroredComp = Cast<AStaticMeshActor>(MirroredActor.get())->GetStaticMeshComponent();
				MirroredComp->SetMobility(EComponentMobility::Movable);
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
				const FTransform NoCollTransform(FQuat::Identity(), FVector(0.0f, 1500.0f, 100.0f), FVector(2.0f, 1.0f, 3.0f));
				TUniquePtr<AActor> NoCollActor = World->CreateDeferredActor(AStaticMeshActor::StaticClass(), NAME_None, &NoCollTransform);
				auto* NoCollComp = Cast<AStaticMeshActor>(NoCollActor.get())->GetStaticMeshComponent();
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

	if (!bPassed)
		return 1;

	std::cout << "All PhotoCaptureCamera tests passed.\n";
	return 0;
}
