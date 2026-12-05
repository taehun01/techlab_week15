#include "EnginePCH.h"
#include "Engine/PhotoCapture.h"
#include "Gameplay/PhotoPuzzle/PhotoAsset.h"
#include "Render/GeometryGenerator.h"
#include "Render/ImageLoader.h"
#include "Render/SceneView.h"
#include "Render/StaticMeshClipping.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace
{
namespace fs = std::filesystem;

bool Check(bool bPassed, const char* Message)
{
	if (!bPassed)
		std::cerr << "[FAIL] " << Message << '\n';
	return bPassed;
}

bool NearEqual(float A, float B, float Eps = 1e-4f)
{
	return std::abs(A - B) <= Eps;
}

bool VecNearEqual(const FVector& A, const FVector& B, float Eps = 1e-4f)
{
	return NearEqual(A.X, B.X, Eps) && NearEqual(A.Y, B.Y, Eps) && NearEqual(A.Z, B.Z, Eps);
}

bool QuatNearEqual(const FQuat& A, const FQuat& B, float Eps = 1e-3f)
{
	const float Dot = std::abs(A.X * B.X + A.Y * B.Y + A.Z * B.Z + A.W * B.W);
	return Dot >= 1.0f - Eps;
}

FStaticMeshData MakeClosedCube(float Size = 100.0f)
{
	TUniquePtr<FStaticMeshData> Cube = FGeometryGenerator::CreateCube(Size, FVector4(1, 1, 1, 1));
	Cube->MaterialSlots.Add({"First"});
	Cube->MaterialSlots.Add({"Second"});
	Cube->Sections.Add({0, 18, 0});
	Cube->Sections.Add({18, 18, 1});
	return std::move(*Cube);
}

FStaticMeshData MakeSimpleQuad()
{
	FStaticMeshData Mesh;
	Mesh.Vertices.Add({FVector(1000.0f, -500.0f, 500.0f), FVector(-1, 0, 0), FVector4(1, 0, 0, 1), FVector2(0, 0), FVector4(1, 1, 1, 1)});
	Mesh.Vertices.Add({FVector(1000.0f, 500.0f, 500.0f), FVector(-1, 0, 0), FVector4(1, 0, 0, 1), FVector2(1, 0), FVector4(1, 1, 1, 1)});
	Mesh.Vertices.Add({FVector(1000.0f, 500.0f, -500.0f), FVector(-1, 0, 0), FVector4(1, 0, 0, 1), FVector2(1, 1), FVector4(1, 1, 1, 1)});
	Mesh.Vertices.Add({FVector(1000.0f, -500.0f, -500.0f), FVector(-1, 0, 0), FVector4(1, 0, 0, 1), FVector2(0, 1), FVector4(1, 1, 1, 1)});
	Mesh.Indices = {0, 1, 2, 0, 2, 3};
	Mesh.Sections.Add({0, 6, 0});
	Mesh.MaterialSlots.Add({"Backdrop"});
	Mesh.AABB = FBox(FVector(1000.0f, -500.0f, -500.0f), FVector(1000.0f, 500.0f, 500.0f));
	return Mesh;
}

bool PointInsideFrustum(const FFrustumPlanes& Volume, const FVector& P, float Eps = 1e-3f)
{
	for (int32 i = 0; i < 6; ++i)
	{
		const float Dist = FVector::Dot(Volume.Planes[i].Normal, P) + Volume.Planes[i].Distance;
		if (Dist < -Eps)
			return false;
	}
	return true;
}
}

int main()
{
	bool bPassed = true;
	const fs::path TempDir = fs::temp_directory_path() / "KurisuPhotoAssetTests";
	std::error_code Ec;
	fs::remove_all(TempDir, Ec);
	fs::create_directories(TempDir, Ec);

	// 1. Path normalization & derivation
	{
		bPassed &= Check(PhotoAsset::NormalizeAssetPath(" .\\Content\\PhotoPuzzle\\Bridge.kphoto ") == "Content/PhotoPuzzle/Bridge.kphoto",
			"NormalizeAssetPath should trim whitespace, strip ./, and convert slashes");
		bPassed &= Check(PhotoAsset::DeriveThumbnailPath("Content/PhotoPuzzle/Bridge.kphoto") == "Content/PhotoPuzzle/Bridge.png",
			"DeriveThumbnailPath should replace .kphoto with .png");
		bPassed &= Check(PhotoAsset::DeriveBackdropTexturePath("Content/PhotoPuzzle/Bridge.kphoto") == "Content/PhotoPuzzle/Bridge_Backdrop.png",
			"DeriveBackdropTexturePath should append _Backdrop.png");
	}

	// 2. Multi-cell FMeshCutSolid creation, serialization, mesh rebuild, and repeat cut
	std::shared_ptr<const FMeshCutSolid> CutSolid;
	FStaticMeshData CutMesh;
	int32 CutSlot = INDEX_NONE;
	{
		const FStaticMeshData Cube = MakeClosedCube(100.0f);
		const FPlane CutPlanes[6] = {
			{{1, 0, 0}, 0.0f}, {{-1, 0, 0}, 60.0f},
			{{0, 1, 0}, 0.0f}, {{0, -1, 0}, 60.0f},
			{{0, 0, 1}, 60.0f}, {{0, 0, -1}, 60.0f}
		};
		const auto Res = SubtractVolumeFromMeshCutSolid(Cube, nullptr, CutPlanes, 0.001f, CutSolid, CutMesh, CutSlot);
		bPassed &= Check(Res == EMeshSubtractResult::Subtracted && CutSolid && CutSlot == 2,
			"Initial corner subtraction should yield multi-cell FMeshCutSolid with CutMaterialSlot=2");
	}

	// 3. Full FPhotoAssetData round-trip (including FBodyInstance, transforms, frustum, backdrop, and solid)
	{
		FPhotoAssetData Original;
		Original.Aspect = 0.75f;
		Original.NearClip = 12.0f;
		Original.CaptureMaxDepth = 1500.0f;
		Original.bIncludeBackdrop = true;
		Original.ThumbnailPath = "Content/Test/Sample.png";
		Original.BackdropTexturePath = "Content/Test/Sample_Backdrop.png";
		Original.PhotoToClip = PhotoAsset::BuildDefaultPhotoToClip(Original.Aspect, Original.NearClip);
		Original.VolumeInPhoto = PhotoAsset::BuildDefaultPhotoVolume(Original.PhotoToClip, Original.NearClip, Original.CaptureMaxDepth);
		Original.BackdropMesh = MakeSimpleQuad();

		FPhotoPuzzlePiece& Piece = Original.Pieces.Emplace_GetRef();
		Piece.BoxInPhoto = FTransform(FRotator(5.0f, -15.0f, 10.0f), FVector(320.0f, -20.0f, 15.0f), FVector(1.5f, 1.0f, 0.5f));
		Piece.MeshInBox = FTransform(FRotator(0.0f, 0.0f, 0.0f), FVector(0.0f, 2.0f, -3.0f), FVector(1.0f, 1.0f, 1.0f));
		Piece.CapturedMeshInPhoto = Piece.MeshInBox.GetLocalMatrix() * Piece.BoxInPhoto.GetLocalMatrix();
		Piece.BoxExtent = FVector(45.0f, 55.0f, 65.0f);
		Piece.Mobility = EComponentMobility::Movable;
		Piece.bPhotoCaptureTarget = false;
		Piece.CapturedSolid = CutSolid;
		Piece.CapturedMesh = CutMesh;
		Piece.CutMaterialSlot = CutSlot;

		auto Body = std::make_shared<FBodyInstance>();
		Body->bSimulatePhysics = true;
		Body->CollisionEnabled = ECollisionEnabled::QueryAndPhysics;
		Body->MassInKgOverride = 42.5f;
		Body->LinearDamping = 0.25f;
		Body->ObjectType = ECC_PhysicsBody;
		Body->bNotifyRigidBodyCollision = true;
		Piece.PhysicsSettings = Body;

		const fs::path FilePath = TempDir / "Sample.kphoto";
		FString Err;
		bPassed &= Check(PhotoAsset::SaveToFile(Original, FilePath.string(), &Err), "SaveToFile should succeed");

		FPhotoAssetData Loaded;
		bPassed &= Check(PhotoAsset::LoadFromFile(FilePath.string(), Loaded, &Err), "LoadFromFile should succeed");

		FPhotoAssetMetadata Meta;
		bPassed &= Check(PhotoAsset::ReadMetadataFromFile(FilePath.string(), Meta, &Err) &&
			Meta.Version == FPhotoAssetData::CurrentVersion &&
			NearEqual(Meta.Aspect, 0.75f) && Meta.bIncludeBackdrop &&
			Meta.ThumbnailPath == "Content/Test/Sample.png" &&
			Meta.BackdropTexturePath == "Content/Test/Sample_Backdrop.png",
			"ReadMetadataFromFile must match saved metadata");
		bPassed &= Check(Loaded.Version == FPhotoAssetData::CurrentVersion, "Loaded Version must match CurrentVersion");
		bPassed &= Check(NearEqual(Loaded.Aspect, 0.75f) && NearEqual(Loaded.NearClip, 12.0f) &&
			NearEqual(Loaded.CaptureMaxDepth, 1500.0f) && Loaded.bIncludeBackdrop,
			"Loaded header fields must match original");
		bPassed &= Check(Loaded.ThumbnailPath == "Content/Test/Sample.png" &&
			Loaded.BackdropTexturePath == "Content/Test/Sample_Backdrop.png",
			"Loaded texture paths must match original");

		for (int32 i = 0; i < 6; ++i)
		{
			bPassed &= Check(VecNearEqual(Loaded.VolumeInPhoto.Planes[i].Normal, Original.VolumeInPhoto.Planes[i].Normal) &&
				NearEqual(Loaded.VolumeInPhoto.Planes[i].Distance, Original.VolumeInPhoto.Planes[i].Distance),
				"Loaded VolumeInPhoto planes must match original");
		}
		for (int32 r = 0; r < 4; ++r)
			for (int32 c = 0; c < 4; ++c)
				bPassed &= Check(NearEqual(Loaded.PhotoToClip.M[r][c], Original.PhotoToClip.M[r][c]),
					"Loaded PhotoToClip matrix must match original");

		bPassed &= Check(Loaded.BackdropMesh.Vertices.Num() == 4 && Loaded.BackdropMesh.Indices.Num() == 6,
			"Loaded BackdropMesh must match original");
		bPassed &= Check(Loaded.Pieces.Num() == 1, "Loaded Pieces count must be 1");

		if (Loaded.Pieces.Num() == 1)
		{
			const FPhotoPuzzlePiece& LP = Loaded.Pieces[0];
			bPassed &= Check(VecNearEqual(LP.BoxInPhoto.Location, Piece.BoxInPhoto.Location) &&
				QuatNearEqual(LP.BoxInPhoto.Rotation, Piece.BoxInPhoto.Rotation) &&
				VecNearEqual(LP.BoxInPhoto.Scale, Piece.BoxInPhoto.Scale),
				"Loaded BoxInPhoto must match original");
			bPassed &= Check(VecNearEqual(LP.MeshInBox.Location, Piece.MeshInBox.Location) &&
				VecNearEqual(LP.BoxExtent, Piece.BoxExtent),
				"Loaded MeshInBox and BoxExtent must match original");
			bPassed &= Check(LP.Mobility == EComponentMobility::Movable && !LP.bPhotoCaptureTarget,
				"Loaded Mobility and bPhotoCaptureTarget must match original");
			bPassed &= Check(LP.PhysicsSettings != nullptr && LP.PhysicsSettings->bSimulatePhysics &&
				NearEqual(LP.PhysicsSettings->MassInKgOverride, 42.5f) &&
				NearEqual(LP.PhysicsSettings->LinearDamping, 0.25f) &&
				LP.PhysicsSettings->CollisionEnabled == ECollisionEnabled::QueryAndPhysics &&
				LP.PhysicsSettings->ObjectType == ECC_PhysicsBody &&
				LP.PhysicsSettings->bNotifyRigidBodyCollision,
				"Loaded FBodyInstance settings must match original");
			bPassed &= Check(LP.CapturedSolid != nullptr && LP.CutMaterialSlot == CutSlot &&
				LP.CapturedMesh.Vertices.Num() == CutMesh.Vertices.Num() &&
				LP.CapturedMesh.Indices.Num() == CutMesh.Indices.Num(),
				"Loaded piece must rebuild CapturedMesh and CutMaterialSlot from FMeshCutSolid");

			// Repeat cut using deserialized FMeshCutSolid
			std::shared_ptr<const FMeshCutSolid> SecondSolid;
			FStaticMeshData SecondMesh;
			int32 SecondSlot = INDEX_NONE;
			// Cut negative X half [-50..0] to avoid overlap with first cut [0..50]
			const FPlane NegXPlanes[6] = {
				{{-1, 0, 0}, 0.0f}, {{1, 0, 0}, 60.0f},
				{{0, -1, 0}, 0.0f}, {{0, 1, 0}, 60.0f},
				{{0, 0, 1}, 60.0f}, {{0, 0, -1}, 60.0f}
			};
			const auto Res2 = SubtractVolumeFromMeshCutSolid(LP.CapturedMesh, LP.CapturedSolid.get(),
				NegXPlanes, 0.001f, SecondSolid, SecondMesh, SecondSlot);
			bPassed &= Check(Res2 == EMeshSubtractResult::Subtracted && SecondSolid && SecondMesh.Validate(Err),
				"Deserialized FMeshCutSolid must support subsequent repeat subtraction");
		}
	}

	// 4. Minimal AI-generated .kphoto fallback (SourceMeshPath: "Cube", omitting Solid/Volume/PhotoToClip/ThumbnailPath)
	{
		const char* MinimalJson = R"json({
  "Version": 1,
  "Aspect": 1.5,
  "Pieces": [
    {
      "BoxInPhoto": {
        "Location": { "X": 575.0, "Y": 0.0, "Z": -14.0 },
        "Rotation": { "Pitch": 0.0, "Yaw": 0.0, "Roll": 0.0 },
        "Scale": { "X": 8.9, "Y": 2.0, "Z": 0.3 }
      },
      "SourceMeshPath": "Cube"
    }
  ]
})json";
		const fs::path AiPath = TempDir / "AiBridge.kphoto";
		{
			std::ofstream Out(AiPath, std::ios::binary);
			Out << MinimalJson;
		}
		FPhotoAssetData AiAsset;
		FString Err;
		bPassed &= Check(PhotoAsset::LoadFromFile(AiPath.string(), AiAsset, &Err),
			"Minimal AI .kphoto with SourceMeshPath=\"Cube\" should load cleanly");
		FPhotoAssetMetadata AiMeta;
		bPassed &= Check(PhotoAsset::ReadMetadataFromFile(AiPath.string(), AiMeta, &Err) &&
			NearEqual(AiMeta.Aspect, 1.5f) && !AiMeta.bIncludeBackdrop &&
			fs::path(AiMeta.ThumbnailPath).filename() == "AiBridge.png",
			"ReadMetadataFromFile must auto-derive ThumbnailPath for minimal AI .kphoto");
		bPassed &= Check(fs::path(AiAsset.ThumbnailPath).filename() == "AiBridge.png",
			"Omitted ThumbnailPath should auto-derive from .kphoto path");
		bPassed &= Check(PointInsideFrustum(AiAsset.VolumeInPhoto, FVector(300.0f, 0.0f, 0.0f)) &&
			!PointInsideFrustum(AiAsset.VolumeInPhoto, FVector(5.0f, 0.0f, 0.0f)) &&
			!PointInsideFrustum(AiAsset.VolumeInPhoto, FVector(2500.0f, 0.0f, 0.0f)),
			"Auto-generated VolumeInPhoto must bound near/far depth and lateral frustum planes");
		bPassed &= Check(AiAsset.Pieces.Num() == 1 && AiAsset.Pieces[0].CapturedSolid != nullptr &&
			AiAsset.Pieces[0].CapturedMesh.Vertices.Num() == 24 &&
			AiAsset.Pieces[0].CapturedMesh.Indices.Num() == 36 &&
			AiAsset.Pieces[0].CapturedMesh.Validate(Err),
			"Fallback SourceMeshPath=\"Cube\" must populate valid CapturedMesh and FMeshCutSolid");
	}

	// 5. CapturedMesh fallback (without Solid and without SourceMeshPath)
	{
		FPhotoAssetData MeshOnly;
		MeshOnly.PhotoToClip = PhotoAsset::BuildDefaultPhotoToClip(1.5f);
		MeshOnly.VolumeInPhoto = PhotoAsset::BuildDefaultPhotoVolume(MeshOnly.PhotoToClip, 10.0f, 2000.0f);
		FPhotoPuzzlePiece& Piece = MeshOnly.Pieces.Emplace_GetRef();
		Piece.CapturedMesh = MakeClosedCube(100.0f);

		TArray<uint8> Bytes;
		FString Err;
		bPassed &= Check(PhotoAsset::SaveToBytes(MeshOnly, Bytes, &Err), "SaveToBytes with CapturedMesh fallback should succeed");
		FPhotoAssetData Reloaded;
		bPassed &= Check(PhotoAsset::LoadFromBytes(Bytes, Reloaded, {}, &Err), "LoadFromBytes with CapturedMesh should succeed");
		bPassed &= Check(Reloaded.Pieces.Num() == 1 && Reloaded.Pieces[0].CapturedSolid != nullptr,
			"Loading CapturedMesh without Solid must auto-create FMeshCutSolid");
	}

	// 6. Negative / invalid inputs
	{
		FPhotoAssetData Dummy;
		FString Err;
		const char* BadJson = "{ not valid json";
		TArray<uint8> BadBytes;
		BadBytes.SetNum(static_cast<int32>(strlen(BadJson)));
		memcpy(BadBytes.GetData(), BadJson, BadBytes.Num());
		bPassed &= Check(!PhotoAsset::LoadFromBytes(BadBytes, Dummy, {}, &Err) && !Err.empty(),
			"Invalid JSON must fail cleanly with error message");

		Err.clear();
		const char* BadVersion = R"({"Version": 99, "Pieces": []})";
		TArray<uint8> VerBytes;
		VerBytes.SetNum(static_cast<int32>(strlen(BadVersion)));
		memcpy(VerBytes.GetData(), BadVersion, VerBytes.Num());
		bPassed &= Check(!PhotoAsset::LoadFromBytes(VerBytes, Dummy, {}, &Err) && !Err.empty(),
			"Unsupported Version must fail cleanly with error message");

		Err.clear();
		const char* MissingGeom = R"({"Version": 1, "Pieces": [{"BoxExtent": {"X":10,"Y":10,"Z":10}}]})";
		TArray<uint8> MissingBytes;
		MissingBytes.SetNum(static_cast<int32>(strlen(MissingGeom)));
		memcpy(MissingBytes.GetData(), MissingGeom, MissingBytes.Num());
		bPassed &= Check(!PhotoAsset::LoadFromBytes(MissingBytes, Dummy, {}, &Err) && !Err.empty(),
			"Piece without Solid/CapturedMesh/SourceMeshPath must fail cleanly");

		Err.clear();
		FPhotoAssetMetadata MissingMeta;
		bPassed &= Check(!PhotoAsset::ReadMetadataFromFile((TempDir / "DoesNotExist.kphoto").string(), MissingMeta, &Err) && !Err.empty(),
			"ReadMetadataFromFile on missing file must fail with non-empty error");
	}

	// 7. Synchronous atomic PNG save + readback
	{
		constexpr uint32 W = 4;
		constexpr uint32 H = 3;
		const uint8 Pixels[W * H * 4] = {
			255,  10,  20, 128,    0, 200,  50, 255,   30,  40, 220,  90,  240, 240,  10, 200,
			 12,  34,  56, 255,   78,  90, 112, 255,  134, 156, 178, 255,  190, 212, 234, 255,
			200, 100,  50,  10,   60, 160, 210, 255,  255, 255, 255, 255,    0,   0,   0, 255
		};
		const fs::path ThumbPng = TempDir / "Bridge.png";
		const fs::path BackdropPng = TempDir / "Bridge_Backdrop.png";
		bPassed &= Check(FPhotoCapture::SaveRgbaPixelsToPng(ThumbPng, W, H, Pixels, 0, true),
			"SaveRgbaPixelsToPng should write thumbnail PNG");
		bPassed &= Check(FPhotoCapture::SaveRgbaPixelsToPng(BackdropPng, W, H, Pixels, 0, true),
			"SaveRgbaPixelsToPng should write backdrop PNG");

		const FImageData ReadThumb = ImageLoader::Load(ThumbPng.string());
		const FImageData ReadBg = ImageLoader::Load(BackdropPng.string());
		bPassed &= Check(ReadThumb.IsValid() && ReadThumb.Width == W && ReadThumb.Height == H &&
			ReadThumb.Format == DXGI_FORMAT_R8G8B8A8_UNORM &&
			ReadBg.IsValid() && ReadBg.Width == W && ReadBg.Height == H,
			"ImageLoader::Load must read saved PNGs with matching dimensions");
		if (ReadThumb.IsValid() && ReadThumb.Pixels.Num() == static_cast<int32>(W * H * 4))
		{
			bPassed &= Check(ReadThumb.Pixels[0] == 255 && ReadThumb.Pixels[1] == 10 &&
				ReadThumb.Pixels[2] == 20 && ReadThumb.Pixels[3] == 255,
				"First pixel RGBA must match (with opaque alpha forced)");
			bPassed &= Check(ReadThumb.Pixels[4] == 0 && ReadThumb.Pixels[5] == 200 &&
				ReadThumb.Pixels[6] == 50 && ReadThumb.Pixels[7] == 255,
				"Second pixel RGBA must match");
		}
	}

	// 8. Standalone bake view & output metadata/backdrop seams (#54)
	{
		FPhotoAssetData Asset;
		Asset.Aspect = 1.5f;
		Asset.NearClip = 10.0f;
		Asset.CaptureMaxDepth = 2000.0f;
		Asset.bIncludeBackdrop = false;
		Asset.PhotoToClip = PhotoAsset::BuildDefaultPhotoToClip(Asset.Aspect, Asset.NearClip, 100000.0f);
		Asset.BackdropTexturePath = "Content/PhotoPuzzle/Stale_Backdrop.png";
		Asset.BackdropMesh = MakeSimpleQuad();

		FSceneView PreviewView;
		bPassed &= Check(PhotoAsset::BuildPreviewSceneView(Asset, 1024, 683, PreviewView),
			"BuildPreviewSceneView should succeed for valid asset and dimensions");
		bPassed &= Check(VecNearEqual(PreviewView.ViewLocation, FVector::ZeroVector) &&
			VecNearEqual(PreviewView.ViewForward, FVector(1.0f, 0.0f, 0.0f)) &&
			PreviewView.bGameView && PreviewView.bIsPerspective && !PreviewView.bIsWireframe,
			"BuildPreviewSceneView must configure photo-local origin game perspective view");
		bPassed &= Check(NearEqual(PreviewView.FieldOfView, 49.5835f, 1e-2f),
			"BuildPreviewSceneView must extract cropped VFOV (49.5835 deg) from PhotoToClip");
		for (int32 r = 0; r < 4; ++r)
			for (int32 c = 0; c < 4; ++c)
				bPassed &= Check(NearEqual(PreviewView.ViewProjectionMatrix.M[r][c], Asset.PhotoToClip.M[r][c]),
					"BuildPreviewSceneView ViewProjectionMatrix must match Asset.PhotoToClip");

		bPassed &= Check(!PhotoAsset::BuildPreviewSceneView(Asset, 0, 683, PreviewView),
			"BuildPreviewSceneView must reject zero width");

		// Degenerate/zero PhotoToClip fallback
		FPhotoAssetData FallbackAsset;
		FallbackAsset.Aspect = 0.75f;
		FallbackAsset.NearClip = 12.0f;
		FallbackAsset.CaptureMaxDepth = 1500.0f;
		FallbackAsset.PhotoToClip = FMatrix(); // zero matrix
		FSceneView FallbackView;
		bPassed &= Check(PhotoAsset::BuildPreviewSceneView(FallbackAsset, 750, 1000, FallbackView) &&
			NearEqual(FallbackView.AspectRatio, 0.75f) &&
			NearEqual(FallbackView.FieldOfView, 49.5835f, 1e-2f),
			"BuildPreviewSceneView must fall back cleanly when PhotoToClip is zero");

		// bIncludeBackdrop == false clears stale backdrop path/mesh and sets ThumbnailPath
		bPassed &= Check(PhotoAsset::ApplyStandaloneBakeOutputs(Asset, "Content/PhotoPuzzle/TestNoBg.kphoto"),
			"ApplyStandaloneBakeOutputs should succeed for valid asset path");
		bPassed &= Check(Asset.ThumbnailPath == "Content/PhotoPuzzle/TestNoBg.png" &&
			Asset.BackdropTexturePath.empty() && Asset.BackdropMesh.Vertices.IsEmpty(),
			"ApplyStandaloneBakeOutputs with bIncludeBackdrop=false must set ThumbnailPath and clear backdrop outputs");

		// bIncludeBackdrop == true populates BackdropTexturePath and BackdropMesh quad
		Asset.bIncludeBackdrop = true;
		bPassed &= Check(PhotoAsset::ApplyStandaloneBakeOutputs(Asset, "Content/PhotoPuzzle/TestWithBg.kphoto"),
			"ApplyStandaloneBakeOutputs with bIncludeBackdrop=true should succeed");
		bPassed &= Check(Asset.ThumbnailPath == "Content/PhotoPuzzle/TestWithBg.png" &&
			Asset.BackdropTexturePath == "Content/PhotoPuzzle/TestWithBg_Backdrop.png" &&
			Asset.BackdropMesh.Vertices.Num() == 4 && Asset.BackdropMesh.Indices.Num() == 6,
			"ApplyStandaloneBakeOutputs with bIncludeBackdrop=true must set both PNG paths and build backdrop quad");
	}

	fs::remove_all(TempDir, Ec);
	return bPassed ? 0 : 1;
}
