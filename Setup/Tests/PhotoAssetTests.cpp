#include "EnginePCH.h"
#include "ConcaveMeshFixtures.h"
#include "Core/SlicingStats.h"
#include "Core/StatOverlay.h"
#include "Engine/PhotoCapture.h"
#include "Gameplay/PhotoPuzzle/PhotoAsset.h"
#include "Render/GeometryGenerator.h"
#include "Render/ImageLoader.h"
#include "Render/SceneView.h"
#include "Render/StaticMeshClipping.h"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>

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
		Original.FrozenLight.bEnabled = true;
		Original.FrozenLight.PhotoToShadowClip = Ortho(600.0f, 1.0f, 2.0f, 1500.0f);
		TArray<uint16>& Depth = Original.FrozenLight.BakedShadowDepth;
		constexpr int32 Size = FFrozenPhotoLightData::ShadowMapSize;
		Depth.SetNum(Size * Size);
		for (int32 Index = 0; Index < Depth.Num(); ++Index)
			Depth[Index] = static_cast<uint16>(Index);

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

		std::ifstream AssetFile(FilePath, std::ios::binary);
		const FString AssetJson{std::istreambuf_iterator<char>(AssetFile), std::istreambuf_iterator<char>()};
		AssetFile.close();
		int32 ShadowFiles = 0;
		for (const auto& Entry : fs::directory_iterator(TempDir))
		{
			const auto FileName = Entry.path().filename().string();
			if (FileName.starts_with("Sample_Shadow_") && Entry.path().extension() == ".bin" && Entry.is_regular_file())
			{
				++ShadowFiles;
				bPassed &= Check(Entry.file_size() == Depth.Num() * sizeof(uint16) && AssetJson.find(FileName) != FString::npos,
					"The depth file must contain 16-bit texels and be referenced by its file name");
			}
		}
		bPassed &= Check(ShadowFiles == 1 && AssetJson.find("\"DepthFile\"") != FString::npos &&
			AssetJson.find("\"Depth16Hex\"") == FString::npos, "Disk photo assets must store shadow depth separately");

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
		const TArray<uint16>& LoadedDepth = Loaded.FrozenLight.BakedShadowDepth;
		bPassed &= Check(Loaded.FrozenLight.bEnabled && LoadedDepth.Num() == Depth.Num() &&
			std::memcmp(LoadedDepth.GetData(), Depth.GetData(), Depth.Num() * sizeof(uint16)) == 0,
			"Frozen shadow depth must survive an asset round trip");
		for (int32 Row = 0; Row < 4; ++Row)
			for (int32 Column = 0; Column < 4; ++Column)
				bPassed &= Check(NearEqual(Loaded.FrozenLight.PhotoToShadowClip.M[Row][Column],
					Original.FrozenLight.PhotoToShadowClip.M[Row][Column]),
					"Frozen shadow transform must survive an asset round trip");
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

		const fs::path LegacyFilePath = TempDir / "LegacyShadow.kphoto";
		for (const int32 LegacySize : {2048, 512})
		{
			Depth.SetNum(LegacySize * LegacySize);
			Depth[Depth.Num() - 1] = 12345;
			FPhotoAssetData LegacyLoaded;
			bPassed &= Check(PhotoAsset::SaveToFile(Original, LegacyFilePath.string(), &Err) &&
				PhotoAsset::LoadFromFile(LegacyFilePath.string(), LegacyLoaded, &Err) &&
				LegacyLoaded.FrozenLight.BakedShadowDepth.Num() == Depth.Num() &&
				LegacyLoaded.FrozenLight.BakedShadowDepth[Depth.Num() - 1] == 12345,
				"512x512 and 2048x2048 shadow depth files must remain readable");
		}

		TArray<uint8> InlineBytes;
		FPhotoAssetData InlineLoaded;
		bPassed &= Check(PhotoAsset::SaveToBytes(Original, InlineBytes, &Err) &&
			PhotoAsset::LoadFromBytes(InlineBytes, InlineLoaded, {}, &Err) &&
			InlineLoaded.FrozenLight.BakedShadowDepth.Num() == Depth.Num() &&
			InlineLoaded.FrozenLight.BakedShadowDepth[Depth.Num() - 1] == 12345,
			"Embedded 512x512 shadow depth must remain readable");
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
		bPassed &= Check(!AiAsset.FrozenLight.bEnabled && AiAsset.FrozenLight.BakedShadowDepth.IsEmpty(),
			"Legacy photos without frozen shadow data must keep the existing lighting fallback");
		bPassed &= Check(AiAsset.CapturedActors.IsEmpty(), "Version 1 photos must load with no captured actors");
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
		const char* BadActor = R"({"Version": 2, "CapturedActors": [{"Kind": "UnsupportedActor"}]})";
		TArray<uint8> ActorBytes;
		ActorBytes.SetNum(static_cast<int32>(strlen(BadActor)));
		memcpy(ActorBytes.GetData(), BadActor, ActorBytes.Num());
		bPassed &= Check(!PhotoAsset::LoadFromBytes(ActorBytes, Dummy, {}, &Err) && !Err.empty(),
			"Unknown captured actor types must fail to load cleanly");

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

	// 9. Concave through-pipe .kphoto round-trip, hole/material preservation, and re-cut equivalence (#63)
	{
		const FStaticMeshData Pipe = ConcaveMeshFixtures::MakeThroughPipeMesh();
		const FMeshCutSolidInitResult PipeInit = CreateMeshCutSolidFromClosedMesh(Pipe);
		bPassed &= Check(PipeInit.IsValid() && PipeInit.Solid != nullptr,
			"MakeThroughPipeMesh must initialize a valid concave FMeshCutSolid");

		const FPlane CutXPos[] = {
			{{1, 0, 0}, 0.0f}, {{-1, 0, 0}, 150.0f},
			{{0, 1, 0}, 150.0f}, {{0, -1, 0}, 150.0f},
			{{0, 0, 1}, 50.0f}, {{0, 0, -1}, 250.0f}
		};
		std::shared_ptr<const FMeshCutSolid> RemSolid;
		FStaticMeshData RemMesh;
		int32 RemSlot = INDEX_NONE;
		FMeshCutIntersection PipeCap;
		bPassed &= Check(PipeInit.IsValid() &&
			SubtractVolumeFromMeshCutSolid(*PipeInit.Solid, CutXPos, 0.001f, RemSolid, RemMesh, RemSlot, &PipeCap) ==
			EMeshSubtractResult::Subtracted && PipeCap.Solid != nullptr &&
			ConcaveMeshFixtures::IsClosed(PipeCap.Mesh, true),
			"Capturing half of a through-pipe must yield a closed concave intersection piece");

		FPhotoAssetData PipeAsset;
		PipeAsset.Aspect = 1.5f;
		PipeAsset.NearClip = 10.0f;
		PipeAsset.CaptureMaxDepth = 2000.0f;
		PipeAsset.PhotoToClip = PhotoAsset::BuildDefaultPhotoToClip(PipeAsset.Aspect, PipeAsset.NearClip);
		PipeAsset.VolumeInPhoto = PhotoAsset::BuildDefaultPhotoVolume(PipeAsset.PhotoToClip, PipeAsset.NearClip, PipeAsset.CaptureMaxDepth);
		FPhotoPuzzlePiece& Piece = PipeAsset.Pieces.Emplace_GetRef();
		Piece.BoxInPhoto = FTransform(FRotator(0, 0, 0), FVector(400.0f, 0.0f, 0.0f), FVector(1.0f, 1.0f, 1.0f));
		Piece.BoxExtent = FVector(100.0f, 100.0f, 100.0f);
		Piece.Mobility = EComponentMobility::Static;
		Piece.CapturedSolid = PipeCap.Solid;
		Piece.CapturedMesh = PipeCap.Mesh;
		Piece.CutMaterialSlot = PipeCap.CutMaterialSlot;

		const fs::path PipeFile = TempDir / "ConcavePipe.kphoto";
		FString Err;
		bPassed &= Check(PhotoAsset::SaveToFile(PipeAsset, PipeFile.string(), &Err),
			"Saving concave through-pipe .kphoto must succeed");
		FPhotoAssetData LoadedPipe;
		bPassed &= Check(PhotoAsset::LoadFromFile(PipeFile.string(), LoadedPipe, &Err) &&
			LoadedPipe.Pieces.Num() == 1 && LoadedPipe.Pieces[0].CapturedSolid != nullptr,
			"Reloading concave through-pipe .kphoto must restore FMeshCutSolid");

		if (LoadedPipe.Pieces.Num() == 1 && LoadedPipe.Pieces[0].CapturedSolid)
		{
			const FPhotoPuzzlePiece& LP = LoadedPipe.Pieces[0];
			const double PreVol = ConcaveMeshFixtures::ComputeMeshVolume(PipeCap.Mesh);
			const double PostVol = ConcaveMeshFixtures::ComputeMeshVolume(LP.CapturedMesh);
			bPassed &= Check(ConcaveMeshFixtures::IsClosed(LP.CapturedMesh, true) &&
				LP.CapturedMesh.MaterialSlots.Num() == PipeCap.Mesh.MaterialSlots.Num() &&
				LP.CapturedMesh.MaterialSlots.Num() >= 3 &&
				LP.CapturedMesh.MaterialSlots[0].Name == "PipeOuter" &&
				LP.CapturedMesh.MaterialSlots[1].Name == "PipeInner" &&
				LP.CutMaterialSlot == PipeCap.CutMaterialSlot &&
				NearEqual(static_cast<float>(PostVol), static_cast<float>(PreVol), 1.0f),
				"Reloaded pipe piece must preserve closed surface, material slots, cut slot, and volume");

			const FPlane HoleProbe[] = {
				{{1, 0, 0}, -5.0f}, {{-1, 0, 0}, 40.0f},
				{{0, 1, 0}, 40.0f}, {{0, -1, 0}, 40.0f},
				{{0, 0, 1}, -10.0f}, {{0, 0, -1}, 190.0f}
			};
			bPassed &= Check(!MeshCutSolidIntersectsVolume(*LP.CapturedSolid, HoleProbe, 0.001f),
				"Reloaded pipe piece solid must preserve the through-hole");

			const FPlane OrthogonalYCut[] = {
				{{1, 0, 0}, 150.0f}, {{-1, 0, 0}, 150.0f},
				{{0, 1, 0}, 0.0f}, {{0, -1, 0}, 150.0f},
				{{0, 0, 1}, 50.0f}, {{0, 0, -1}, 250.0f}
			};
			std::shared_ptr<const FMeshCutSolid> PreRem, PostRem;
			FStaticMeshData PreRemMesh, PostRemMesh;
			int32 PreRemSlot = INDEX_NONE, PostRemSlot = INDEX_NONE;
			FMeshCutIntersection PreInter, PostInter;
			const auto PreRes = SubtractVolumeFromMeshCutSolid(*PipeCap.Solid, OrthogonalYCut, 0.001f,
				PreRem, PreRemMesh, PreRemSlot, &PreInter);
			const auto PostRes = SubtractVolumeFromMeshCutSolid(*LP.CapturedSolid, OrthogonalYCut, 0.001f,
				PostRem, PostRemMesh, PostRemSlot, &PostInter);
			bPassed &= Check(PreRes == EMeshSubtractResult::Subtracted && PostRes == EMeshSubtractResult::Subtracted &&
				ConcaveMeshFixtures::IsClosed(PostRemMesh, true) &&
				ConcaveMeshFixtures::IsClosed(PostInter.Mesh, true) &&
				NearEqual(static_cast<float>(ConcaveMeshFixtures::ComputeMeshVolume(PostRemMesh)),
					static_cast<float>(ConcaveMeshFixtures::ComputeMeshVolume(PreRemMesh)), 1.0f) &&
				NearEqual(static_cast<float>(ConcaveMeshFixtures::ComputeMeshVolume(PostInter.Mesh)),
					static_cast<float>(ConcaveMeshFixtures::ComputeMeshVolume(PreInter.Mesh)), 1.0f) &&
				!MeshCutSolidIntersectsVolume(*PostRem, HoleProbe, 0.001f),
				"Re-cutting reloaded concave pipe piece must yield equivalent intersection, remainder, and hole");
		}
	}

	// 10. Concave CapturedMesh fallback without Solid (#63)
	{
		FPhotoAssetData ConcaveFallback;
		ConcaveFallback.PhotoToClip = PhotoAsset::BuildDefaultPhotoToClip(1.5f);
		ConcaveFallback.VolumeInPhoto = PhotoAsset::BuildDefaultPhotoVolume(ConcaveFallback.PhotoToClip, 10.0f, 2000.0f);
		FPhotoPuzzlePiece& Piece = ConcaveFallback.Pieces.Emplace_GetRef();
		Piece.CapturedMesh = ConcaveMeshFixtures::MakeThroughPipeMesh();

		TArray<uint8> Bytes;
		FString Err;
		bPassed &= Check(PhotoAsset::SaveToBytes(ConcaveFallback, Bytes, &Err),
			"SaveToBytes with concave CapturedMesh fallback must succeed");
		FPhotoAssetData Reloaded;
		bPassed &= Check(PhotoAsset::LoadFromBytes(Bytes, Reloaded, {}, &Err) &&
			Reloaded.Pieces.Num() == 1 && Reloaded.Pieces[0].CapturedSolid != nullptr,
			"Loading concave CapturedMesh without Solid must auto-create concave FMeshCutSolid");

		if (Reloaded.Pieces.Num() == 1 && Reloaded.Pieces[0].CapturedSolid)
		{
			const FPlane HoleProbe[] = {
				{{1, 0, 0}, 40.0f}, {{-1, 0, 0}, 40.0f},
				{{0, 1, 0}, 40.0f}, {{0, -1, 0}, 40.0f},
				{{0, 0, 1}, -10.0f}, {{0, 0, -1}, 190.0f}
			};
			bPassed &= Check(!MeshCutSolidIntersectsVolume(*Reloaded.Pieces[0].CapturedSolid, HoleProbe, 0.001f),
				"Concave CapturedMesh fallback solid must preserve internal hole");
		}
	}

	// 11. Existing .kphoto assets regression (#63)
	{
		fs::path PhotoPuzzleDir;
		for (fs::path Cur = fs::current_path(); !Cur.empty(); Cur = Cur.parent_path())
		{
			const fs::path Candidate = Cur / "MyProject" / "Content" / "PhotoPuzzle";
			if (fs::exists(Candidate) && fs::is_directory(Candidate))
			{
				PhotoPuzzleDir = Candidate;
				break;
			}
			if (Cur == Cur.parent_path())
				break;
		}
		bPassed &= Check(!PhotoPuzzleDir.empty(), "Could not locate MyProject/Content/PhotoPuzzle for regression check");
		if (!PhotoPuzzleDir.empty())
		{
			int32 LoadedCount = 0;
			for (const auto& Entry : fs::recursive_directory_iterator(PhotoPuzzleDir))
			{
				if (!Entry.is_regular_file() || Entry.path().extension() != ".kphoto")
					continue;
				FPhotoAssetData Existing;
				FString Err;
				const bool bOk = PhotoAsset::LoadFromFile(Entry.path().string(), Existing, &Err);
				bPassed &= Check(bOk, "Existing .kphoto asset must load without regression");
				for (const FPhotoPuzzlePiece& Piece : Existing.Pieces)
				{
					bPassed &= Check(Piece.CapturedSolid != nullptr && !Piece.CapturedMesh.Vertices.IsEmpty() &&
						!Piece.CapturedMesh.Indices.IsEmpty(),
						"Every piece in existing .kphoto assets must have valid CapturedSolid and CapturedMesh");
				}
				++LoadedCount;
			}
			bPassed &= Check(LoadedCount >= 1, "Expected at least one existing .kphoto file in MyProject/Content/PhotoPuzzle");
		}
	}

	// 12. stat slicing command & FSlicingStats frame budget / event persistence (#65)
	{
		FString StatMsg;
		bPassed &= Check(!FStatOverlay::IsEnabled(EStatFlags::Slicing),
			"EStatFlags::Slicing must start disabled");
		bPassed &= Check(FStatOverlay::ExecCommand("stat slicing", StatMsg) &&
			FStatOverlay::IsEnabled(EStatFlags::Slicing),
			"stat slicing command must enable EStatFlags::Slicing");
		bPassed &= Check(FStatOverlay::ExecCommand("stat slicing", StatMsg) &&
			!FStatOverlay::IsEnabled(EStatFlags::Slicing),
			"stat slicing command must toggle EStatFlags::Slicing off");

		FSlicingStats::Reset();
		FSlicingStats::BeginFrame(); // Frame 1 (capture callback)
		FSlicingEventRecord Pending;
		Pending.EventId = FSlicingStats::AllocateEventId();
		Pending.Kind = ESlicingEventKind::Capture;
		Pending.CaptureCallbackFrame = {true, FSlicingStats::GetCurrentFrameId(), 0.0, false, false};
		FSlicingTargetRecord Target;
		Target.TargetName = "ThroughPipe_Static";
		Target.Mode = ESlicingTargetMode::FirstDecompose;
		Target.InputTriangles = 32;
		Target.CellsBefore = 4;
		Target.CellsAfter = 6;
		Target.IntersectionCells = 2;
		Target.DecomposeMs = 1.25;
		Target.CellCutMs = 0.40;
		Target.BoundaryBuildMs = 0.35;
		Pending.Targets.Add(Target);
		FSlicingStats::SetPendingCaptureEvent(std::move(Pending));
		FSlicingStats::EndFrame(18.5); // Exceeds 16.7ms budget

		FSlicingStats::BeginFrame(); // Frame 2 (apply)
		FSlicingEventRecord Consumed;
		bPassed &= Check(FSlicingStats::ConsumePendingCaptureEvent(Consumed) &&
			Consumed.CaptureCallbackFrame.bFrameCompleted &&
			Consumed.CaptureCallbackFrame.bBudgetExceeded &&
			NearEqual(static_cast<float>(Consumed.CaptureCallbackFrame.FrameMs), 18.5f, 1e-3f),
			"Pending capture event must record Frame 1 budget exceeded when Frame 1 finishes");
		Consumed.ApplyFrame = {true, FSlicingStats::GetCurrentFrameId(), 0.0, false, false};
		Consumed.Targets[0].BufferPrepMs = 0.25;
		Consumed.Targets[0].PhysicsCookRegMs = 0.75;
		Consumed.EventElapsedMs = 21.0;
		FSlicingStats::RecordEvent(std::move(Consumed));
		FSlicingStats::EndFrame(12.0); // Within 16.7ms budget

		// Subsequent idle frames must keep last event intact
		FSlicingStats::BeginFrame();
		FSlicingStats::EndFrame(8.0);

		const FSlicingEventRecord& Last = FSlicingStats::GetLastEvent();
		bPassed &= Check(Last.EventId == 1 && Last.Kind == ESlicingEventKind::Capture && Last.bSucceeded &&
			Last.CaptureCallbackFrame.FrameId == 1 && Last.CaptureCallbackFrame.bBudgetExceeded &&
			Last.ApplyFrame.FrameId == 2 && !Last.ApplyFrame.bBudgetExceeded &&
			NearEqual(static_cast<float>(Last.ApplyFrame.FrameMs), 12.0f, 1e-3f) &&
			NearEqual(static_cast<float>(Last.EventElapsedMs), 21.0f, 1e-3f) &&
			NearEqual(static_cast<float>(Last.TotalDecomposeMs), 1.25f, 1e-3f) &&
			NearEqual(static_cast<float>(Last.TotalPhysicsCookRegMs), 0.75f, 1e-3f) &&
			Last.Targets.Num() == 1 && Last.Targets[0].CellsBefore == 4 && Last.Targets[0].CellsAfter == 6,
			"FSlicingStats must track capture/apply frame budgets separately from event elapsed time and persist across frames");
		FSlicingStats::Reset();
	}

	// 10. .kphoto v3 round-trip (CapturedActors 6 kinds + RequiredPlacementRoll) and v2 backward compatibility
	{
		FPhotoAssetData V3;
		V3.Aspect = 1.5f;
		V3.NearClip = 10.0f;
		V3.CaptureMaxDepth = 1500.0f;
		V3.PhotoToClip = PhotoAsset::BuildDefaultPhotoToClip(1.5f, 10.0f, 100000.0f);
		V3.VolumeInPhoto = PhotoAsset::BuildDefaultPhotoVolume(V3.PhotoToClip, 10.0f, 1500.0f);
		V3.RequiredPlacementRoll = -90.0f;

		// 1) StaticMesh
		{
			FPhotoCapturedActor& A = V3.CapturedActors.Emplace_GetRef();
			A.Kind = ECapturedActorKind::StaticMesh;
			A.ActorInPhoto = FTransform(FRotator(0.0f, 45.0f, 0.0f).Quaternion(), FVector(200.0f, 10.0f, 0.0f), FVector(1.5f, 1.0f, 0.5f));
			A.MeshPath = "Cube";
			A.Materials.Add(nullptr);
			A.RenderStyle = EMaterialRenderStyle::PixelArt;
			A.bUseTriangleMeshCollision = true;
			A.CollisionProfile = FName("NoCollision");
			A.bPhotoCaptureTarget = false;
		}
		// 2) Battery
		{
			FPhotoCapturedActor& A = V3.CapturedActors.Emplace_GetRef();
			A.Kind = ECapturedActorKind::Battery;
			A.ActorInPhoto = FTransform(FQuat::Identity(), FVector(250.0f, 0.0f, 20.0f), FVector(1.0f, 1.0f, 1.0f));
			A.bGrayscaleBattery = true;
		}
		// 3) PhotoPickup
		{
			FPhotoCapturedActor& A = V3.CapturedActors.Emplace_GetRef();
			A.Kind = ECapturedActorKind::PhotoPickup;
			A.ActorInPhoto = FTransform(FQuat::Identity(), FVector(300.0f, -20.0f, 0.0f), FVector(1.0f, 1.0f, 1.0f));
			A.PickupPhotoTitle = "Inner Photo";
			A.PickupPhotoAssetPath = "Content/PhotoPuzzle/VF/VF_00/Z13_SourceRoomInnerPhoto.kphoto";
		}
		// 4) PowerPad
		{
			FPhotoCapturedActor& A = V3.CapturedActors.Emplace_GetRef();
			A.Kind = ECapturedActorKind::PowerPad;
			A.ActorInPhoto = FTransform(FQuat::Identity(), FVector(350.0f, 0.0f, 0.0f), FVector(1.0f, 1.0f, 1.0f));
			A.PoweredTargetNames.Add("Portal_1");
			A.PoweredTargetNames.Add("TV_1");
			A.RequiredBatteryCount = 2;
			A.BatteryDetectionRadius = 90.0f;
			A.BatteryDetectionHeight = 110.0f;
		}
		// 5) TV
		{
			FPhotoCapturedActor& A = V3.CapturedActors.Emplace_GetRef();
			A.Kind = ECapturedActorKind::TV;
			A.ActorInPhoto = FTransform(FQuat::Identity(), FVector(400.0f, 0.0f, 0.0f), FVector(1.0f, 1.0f, 1.0f));
			A.bUseModernTV = true;
			A.bRequiresPower = false;
			A.SourcePowerTargetName = "TV_1";
		}
		// 6) Portal
		{
			FPhotoCapturedActor& A = V3.CapturedActors.Emplace_GetRef();
			A.Kind = ECapturedActorKind::Portal;
			A.ActorInPhoto = FTransform(FQuat::Identity(), FVector(450.0f, 0.0f, 0.0f), FVector(1.0f, 1.0f, 1.0f));
			A.DestinationCameraName = FName("Cam_Next");
			A.NextMapPath = "Content/Scenes/VF_01_AharonStudio.scene";
			A.bRequiresPower = true;
			A.RequiredPowerSources = 2;
			A.SourcePowerTargetName = "Portal_1";
			A.bGrayscaleFrame = true;
			A.bShowLockScreen = true;
		}

		FPhotoCapturedActor& Repeat = V3.CapturedActors.Emplace_GetRef();
		Repeat.Kind = ECapturedActorKind::PhotoPickup;
		Repeat.bRepeatContainingPhoto = true;

		TArray<uint8> Bytes;
		FString Err;
		bPassed &= Check(PhotoAsset::SaveToBytes(V3, Bytes, &Err), "v3 SaveToBytes with CapturedActors must succeed");

		FPhotoAssetData Loaded;
		bPassed &= Check(PhotoAsset::LoadFromBytes(Bytes, Loaded, {}, &Err), "v3 LoadFromBytes must succeed");
		bPassed &= Check(Loaded.RequiredPlacementRoll.has_value() && NearEqual(*Loaded.RequiredPlacementRoll, -90.0f),
			"v3 RequiredPlacementRoll must round-trip");
		bPassed &= Check(Loaded.CapturedActors.Num() == 7, "v3 must round-trip every captured actor");
		if (Loaded.CapturedActors.Num() == 7)
		{
			bPassed &= Check(Loaded.CapturedActors[0].Kind == ECapturedActorKind::StaticMesh &&
				Loaded.CapturedActors[0].MeshPath == "Cube" &&
				Loaded.CapturedActors[0].Materials.Num() == 1 && !Loaded.CapturedActors[0].Materials[0] &&
				Loaded.CapturedActors[0].RenderStyle == EMaterialRenderStyle::PixelArt &&
				VecNearEqual(Loaded.CapturedActors[0].ActorInPhoto.Location, V3.CapturedActors[0].ActorInPhoto.Location) &&
				QuatNearEqual(Loaded.CapturedActors[0].ActorInPhoto.Rotation, V3.CapturedActors[0].ActorInPhoto.Rotation) &&
				VecNearEqual(Loaded.CapturedActors[0].ActorInPhoto.Scale, V3.CapturedActors[0].ActorInPhoto.Scale) &&
				Loaded.CapturedActors[0].bUseTriangleMeshCollision &&
				Loaded.CapturedActors[0].CollisionProfile == FName("NoCollision") &&
				!Loaded.CapturedActors[0].bPhotoCaptureTarget,
				"StaticMesh CapturedActor must round-trip");
			bPassed &= Check(Loaded.CapturedActors[1].Kind == ECapturedActorKind::Battery &&
				Loaded.CapturedActors[1].bGrayscaleBattery,
				"Battery CapturedActor must round-trip");
			bPassed &= Check(Loaded.CapturedActors[2].Kind == ECapturedActorKind::PhotoPickup &&
				Loaded.CapturedActors[2].PickupPhotoTitle == "Inner Photo" &&
				Loaded.CapturedActors[2].PickupPhotoAssetPath == "Content/PhotoPuzzle/VF/VF_00/Z13_SourceRoomInnerPhoto.kphoto" &&
				!Loaded.CapturedActors[2].bRepeatContainingPhoto &&
				Loaded.CapturedActors[6].Kind == ECapturedActorKind::PhotoPickup &&
				Loaded.CapturedActors[6].PickupPhotoAssetPath.empty() && Loaded.CapturedActors[6].bRepeatContainingPhoto,
				"Linked and repeat-mode PhotoPickup actors must round-trip");
			bPassed &= Check(Loaded.CapturedActors[3].Kind == ECapturedActorKind::PowerPad &&
				Loaded.CapturedActors[3].PoweredTargetNames.Num() == 2 &&
				Loaded.CapturedActors[3].PoweredTargetNames[0] == Loaded.CapturedActors[5].SourcePowerTargetName &&
				Loaded.CapturedActors[3].PoweredTargetNames[1] == Loaded.CapturedActors[4].SourcePowerTargetName &&
				Loaded.CapturedActors[3].RequiredBatteryCount == 2 &&
				NearEqual(Loaded.CapturedActors[3].BatteryDetectionRadius, 90.0f) &&
				NearEqual(Loaded.CapturedActors[3].BatteryDetectionHeight, 110.0f),
				"PowerPad CapturedActor must round-trip");
			bPassed &= Check(Loaded.CapturedActors[4].Kind == ECapturedActorKind::TV &&
				Loaded.CapturedActors[4].bUseModernTV &&
				!Loaded.CapturedActors[4].bRequiresPower &&
				Loaded.CapturedActors[4].SourcePowerTargetName == "TV_1",
				"TV CapturedActor must round-trip");
			bPassed &= Check(Loaded.CapturedActors[5].Kind == ECapturedActorKind::Portal &&
				Loaded.CapturedActors[5].DestinationCameraName == FName("Cam_Next") &&
				Loaded.CapturedActors[5].NextMapPath == "Content/Scenes/VF_01_AharonStudio.scene" &&
				Loaded.CapturedActors[5].bRequiresPower &&
				Loaded.CapturedActors[5].RequiredPowerSources == 2 &&
				Loaded.CapturedActors[5].SourcePowerTargetName == "Portal_1" &&
				Loaded.CapturedActors[5].bGrayscaleFrame &&
				Loaded.CapturedActors[5].bShowLockScreen,
				"Portal CapturedActor must round-trip");
		}

		// v2 backward compatibility (no CapturedActors or RequiredPlacementRoll)
		const char* V2Json = R"json({"Version": 2, "Aspect": 1.5, "Pieces": []})json";
		TArray<uint8> V2Bytes;
		V2Bytes.SetNum(static_cast<int32>(strlen(V2Json)));
		memcpy(V2Bytes.GetData(), V2Json, V2Bytes.Num());
		FPhotoAssetData V2Loaded;
		bPassed &= Check(PhotoAsset::LoadFromBytes(V2Bytes, V2Loaded, {}, &Err) &&
			V2Loaded.Version == 2 && !V2Loaded.RequiredPlacementRoll.has_value() && V2Loaded.CapturedActors.IsEmpty(),
			"v2 .kphoto without CapturedActors or RequiredPlacementRoll must remain backward compatible");

		const char* V2ActorsJson = R"json({"Version": 2, "CapturedActors": [{
			"Kind": "Battery", "RenderStyle": 4,
			"ActorInPhoto": {
				"Location": {"X": 200, "Y": 0, "Z": 20},
				"Rotation": {"Pitch": 0, "Yaw": 0, "Roll": 0},
				"Scale": {"X": 1, "Y": 1, "Z": 1}
			}
		}]})json";
		V2Bytes.SetNum(static_cast<int32>(strlen(V2ActorsJson)));
		memcpy(V2Bytes.GetData(), V2ActorsJson, V2Bytes.Num());
		bPassed &= Check(PhotoAsset::LoadFromBytes(V2Bytes, V2Loaded, {}, &Err) &&
			V2Loaded.Version == 2 && V2Loaded.CapturedActors.Num() == 1 &&
			V2Loaded.CapturedActors[0].RenderStyle == EMaterialRenderStyle::PixelArt,
			"v2 CapturedActors with numeric render styles must remain readable");
	}

	fs::remove_all(TempDir, Ec);
	return bPassed ? 0 : 1;
}
