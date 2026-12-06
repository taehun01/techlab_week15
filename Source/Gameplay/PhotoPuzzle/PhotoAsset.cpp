#include "EnginePCH.h"
#include "Gameplay/PhotoPuzzle/PhotoAsset.h"

#include "Asset/AssetManager.h"
#include "Camera/PlayerCameraManager.h"
#include "Core/Misc/Paths.h"
#include "Render/GeometryGenerator.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/SceneView.h"
#include "Render/StaticMeshClipping.h"
#include "Serialization/Formatter/JsonArchiveInputFormatter.h"
#include "Serialization/Formatter/JsonArchiveOutputFormatter.h"
#include "Serialization/MathSerialization.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/StructuredArchive.h"
#include "Serialization/StructuredArchiveSlots.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <system_error>

namespace
{
namespace fs = std::filesystem;

void SetError(FString* OutError, const FString& Message)
{
	if (OutError)
		*OutError = Message;
}

bool IsFiniteVec2(const FVector2& V)
{
	return std::isfinite(V.X) && std::isfinite(V.Y);
}

bool IsFiniteVec3(const FVector& V)
{
	return std::isfinite(V.X) && std::isfinite(V.Y) && std::isfinite(V.Z);
}

bool IsFiniteVec4(const FVector4& V)
{
	return std::isfinite(V.X) && std::isfinite(V.Y) && std::isfinite(V.Z) && std::isfinite(V.W);
}

bool IsFiniteTransform(const FTransform& T)
{
	return IsFiniteVec3(T.Location) && IsFiniteVec3(T.Scale) &&
		std::isfinite(T.Rotation.X) && std::isfinite(T.Rotation.Y) &&
		std::isfinite(T.Rotation.Z) && std::isfinite(T.Rotation.W);
}

bool IsFiniteMatrix(const FMatrix& M)
{
	for (int32 r = 0; r < 4; ++r)
		for (int32 c = 0; c < 4; ++c)
			if (!std::isfinite(M.M[r][c]))
				return false;
	return true;
}

const char* MobilityToString(EComponentMobility Mobility)
{
	switch (Mobility)
	{
	case EComponentMobility::Static:
		return "Static";
	case EComponentMobility::Stationary:
		return "Stationary";
	case EComponentMobility::Movable:
		return "Movable";
	default:
		return "Static";
	}
}

bool StringToMobility(const FString& Str, EComponentMobility& OutMobility)
{
	if (Str == "Static")
	{
		OutMobility = EComponentMobility::Static;
		return true;
	}
	if (Str == "Stationary")
	{
		OutMobility = EComponentMobility::Stationary;
		return true;
	}
	if (Str == "Movable")
	{
		OutMobility = EComponentMobility::Movable;
		return true;
	}
	return false;
}

const char* CapturedActorKindToString(ECapturedActorKind Kind)
{
	switch (Kind)
	{
	case ECapturedActorKind::StaticMesh:  return "StaticMesh";
	case ECapturedActorKind::Battery:     return "Battery";
	case ECapturedActorKind::PowerPad:    return "PowerPad";
	case ECapturedActorKind::TV:          return "TV";
	case ECapturedActorKind::Portal:      return "Portal";
	case ECapturedActorKind::PhotoPickup: return "PhotoPickup";
	default:                              return "StaticMesh";
	}
}

bool StringToCapturedActorKind(const FString& Str, ECapturedActorKind& OutKind)
{
	if (Str == "StaticMesh")  { OutKind = ECapturedActorKind::StaticMesh; return true; }
	if (Str == "Battery")     { OutKind = ECapturedActorKind::Battery; return true; }
	if (Str == "PowerPad")    { OutKind = ECapturedActorKind::PowerPad; return true; }
	if (Str == "TV")          { OutKind = ECapturedActorKind::TV; return true; }
	if (Str == "Portal")      { OutKind = ECapturedActorKind::Portal; return true; }
	if (Str == "PhotoPickup") { OutKind = ECapturedActorKind::PhotoPickup; return true; }
	return false;
}

const char* RenderStyleToString(EMaterialRenderStyle Style)
{
	switch (Style)
	{
	case EMaterialRenderStyle::Grayscale: return "Grayscale";
	case EMaterialRenderStyle::Painterly: return "Painterly";
	case EMaterialRenderStyle::Sketch:    return "Sketch";
	case EMaterialRenderStyle::PixelArt:  return "PixelArt";
	default:                              return "Default";
	}
}

bool StringToRenderStyle(const FString& Str, EMaterialRenderStyle& OutStyle)
{
	if (Str == "Default")   { OutStyle = EMaterialRenderStyle::Default; return true; }
	if (Str == "Grayscale") { OutStyle = EMaterialRenderStyle::Grayscale; return true; }
	if (Str == "Painterly") { OutStyle = EMaterialRenderStyle::Painterly; return true; }
	if (Str == "Sketch")    { OutStyle = EMaterialRenderStyle::Sketch; return true; }
	if (Str == "PixelArt")  { OutStyle = EMaterialRenderStyle::PixelArt; return true; }
	return false;
}

bool SerializeCapturedActor(FStructuredArchive::FRecord ActorRec, FPhotoCapturedActor& Actor, bool bSaving, FString* OutError,
	FJsonArchiveInputFormatter* V2Formatter = nullptr)
{
	FString KindStr = bSaving ? FString(CapturedActorKindToString(Actor.Kind)) : FString();
	ActorRec << SA_VALUE("Kind", KindStr);
	if (!bSaving && !StringToCapturedActorKind(KindStr, Actor.Kind))
	{
		SetError(OutError, "Invalid CapturedActor Kind in .kphoto: " + KindStr);
		return false;
	}

	auto TransformSlot = ActorRec.TryEnterField("ActorInPhoto", bSaving);
	if (!TransformSlot)
	{
		SetError(OutError, "Missing CapturedActor ActorInPhoto in .kphoto");
		return false;
	}
	TransformSlot.GetValue() << Actor.ActorInPhoto;
	if (!IsFiniteTransform(Actor.ActorInPhoto))
	{
		SetError(OutError, "Invalid CapturedActor ActorInPhoto transform in .kphoto");
		return false;
	}

	ActorRec << SA_VALUE("bPhotoCaptureTarget", Actor.bPhotoCaptureTarget);

	// v2 작업 중 저장됐던 숫자 스타일을 읽되, v3에는 원격 스키마의 이름을 저장한다.
	const FJsonObject* LegacyStyle = V2Formatter ? V2Formatter->FindField("RenderStyle") : nullptr;
	FString StyleStr = bSaving ? FString(RenderStyleToString(Actor.RenderStyle)) : FString();
	if (auto StyleSlot = ActorRec.TryEnterField("RenderStyle", bSaving && Actor.RenderStyle != EMaterialRenderStyle::Default))
	{
		if (LegacyStyle && LegacyStyle->is_number_integer())
		{
			int64 StyleIndex = -1;
			StyleSlot.GetValue() << StyleIndex;
			if (StyleIndex < 0 || StyleIndex > static_cast<int64>(EMaterialRenderStyle::PixelArt))
			{
				SetError(OutError, "Invalid numeric CapturedActor RenderStyle in .kphoto");
				return false;
			}
			Actor.RenderStyle = static_cast<EMaterialRenderStyle>(StyleIndex);
		}
		else
		{
			StyleSlot.GetValue() << StyleStr;
			if (!bSaving && !StringToRenderStyle(StyleStr, Actor.RenderStyle))
			{
				SetError(OutError, "Invalid CapturedActor RenderStyle in .kphoto: " + StyleStr);
				return false;
			}
		}
	}

	if (Actor.Kind == ECapturedActorKind::StaticMesh)
	{
		if (bSaving)
			Actor.MeshPath = PhotoAsset::NormalizeAssetPath(Actor.MeshPath);
		if (auto MeshSlot = ActorRec.TryEnterField("MeshPath", bSaving))
			MeshSlot.GetValue() << Actor.MeshPath;
		if (!bSaving)
			Actor.MeshPath = PhotoAsset::NormalizeAssetPath(Actor.MeshPath);
		if (Actor.MeshPath.empty())
		{
			SetError(OutError, "Missing static CapturedActor MeshPath in .kphoto");
			return false;
		}

		if (auto MatsField = ActorRec.TryEnterField("Materials", bSaving && !Actor.Materials.IsEmpty()))
		{
			int32 MatCount = Actor.Materials.Num();
			FStructuredArchive::FArray MatsArr = MatsField.GetValue().EnterArray(MatCount);
			if (!bSaving)
			{
				if (MatCount < 0)
				{
					SetError(OutError, "Invalid CapturedActor Materials array length");
					return false;
				}
				Actor.Materials.SetNum(MatCount);
			}
			for (int32 m = 0; m < MatCount; ++m)
			{
				UMaterial* MatPtr = bSaving ? Actor.Materials[m] : nullptr;
				UMaterial::SerializeMaterialReference(MatsArr.EnterElement(), MatPtr);
				if (!bSaving)
					Actor.Materials[m] = MatPtr;
			}
		}

		if (auto TriSlot = ActorRec.TryEnterField("bUseTriangleMeshCollision", bSaving))
			TriSlot.GetValue() << Actor.bUseTriangleMeshCollision;

		FString ProfileStr = bSaving ? Actor.CollisionProfile.ToString() : FString();
		if (auto ProfSlot = ActorRec.TryEnterField("CollisionProfile", bSaving && !Actor.CollisionProfile.IsNone()))
		{
			ProfSlot.GetValue() << ProfileStr;
			if (!bSaving)
				Actor.CollisionProfile = ProfileStr.empty() ? FName("BlockAll") : FName(ProfileStr);
		}
	}
	else if (Actor.Kind == ECapturedActorKind::Battery)
	{
		if (auto GraySlot = ActorRec.TryEnterField("bGrayscaleBattery", bSaving))
			GraySlot.GetValue() << Actor.bGrayscaleBattery;
	}
	else if (Actor.Kind == ECapturedActorKind::PhotoPickup)
	{
		if (auto TitleSlot = ActorRec.TryEnterField("PickupPhotoTitle", bSaving && !Actor.PickupPhotoTitle.empty()))
			TitleSlot.GetValue() << Actor.PickupPhotoTitle;

		FString AssetPath = bSaving ? PhotoAsset::NormalizeAssetPath(Actor.PickupPhotoAssetPath) : FString();
		if (auto PathSlot = ActorRec.TryEnterField("PickupPhotoAssetPath", bSaving && !AssetPath.empty()))
		{
			PathSlot.GetValue() << AssetPath;
			if (!bSaving)
				Actor.PickupPhotoAssetPath = PhotoAsset::NormalizeAssetPath(AssetPath);
		}

		if (auto RepeatSlot = ActorRec.TryEnterField("bRepeatContainingPhoto", bSaving))
			RepeatSlot.GetValue() << Actor.bRepeatContainingPhoto;
		if (!Actor.bRepeatContainingPhoto && Actor.PickupPhotoAssetPath.empty())
		{
			SetError(OutError, "Captured PhotoPickup needs an asset path or repeat mode in .kphoto");
			return false;
		}
	}
	else if (Actor.Kind == ECapturedActorKind::PowerPad)
	{
		if (auto TargetsField = ActorRec.TryEnterField("PoweredTargetNames", bSaving && !Actor.PoweredTargetNames.IsEmpty()))
		{
			int32 TargetCount = Actor.PoweredTargetNames.Num();
			FStructuredArchive::FArray TargetsArr = TargetsField.GetValue().EnterArray(TargetCount);
			if (!bSaving)
			{
				if (TargetCount < 0)
				{
					SetError(OutError, "Invalid PoweredTargetNames array length");
					return false;
				}
				Actor.PoweredTargetNames.SetNum(TargetCount);
			}
			for (int32 t = 0; t < TargetCount; ++t)
				TargetsArr.EnterElement() << Actor.PoweredTargetNames[t];
		}

		if (auto BatCountSlot = ActorRec.TryEnterField("RequiredBatteryCount", bSaving))
			BatCountSlot.GetValue() << Actor.RequiredBatteryCount;
		if (auto RadSlot = ActorRec.TryEnterField("BatteryDetectionRadius", bSaving))
			RadSlot.GetValue() << Actor.BatteryDetectionRadius;
		if (auto HeightSlot = ActorRec.TryEnterField("BatteryDetectionHeight", bSaving))
			HeightSlot.GetValue() << Actor.BatteryDetectionHeight;

		if (!std::isfinite(Actor.BatteryDetectionRadius) || !std::isfinite(Actor.BatteryDetectionHeight))
		{
			SetError(OutError, "Invalid PowerPad detection dimensions in .kphoto");
			return false;
		}
	}
	else if (Actor.Kind == ECapturedActorKind::TV)
	{
		if (auto ModernSlot = ActorRec.TryEnterField("bUseModernTV", bSaving))
			ModernSlot.GetValue() << Actor.bUseModernTV;
		if (auto ReqSlot = ActorRec.TryEnterField("bRequiresPower", bSaving))
			ReqSlot.GetValue() << Actor.bRequiresPower;
		if (auto SrcNameSlot = ActorRec.TryEnterField("SourcePowerTargetName", bSaving && !Actor.SourcePowerTargetName.empty()))
			SrcNameSlot.GetValue() << Actor.SourcePowerTargetName;
	}
	else if (Actor.Kind == ECapturedActorKind::Portal)
	{
		FString DestCamStr = bSaving ? Actor.DestinationCameraName.ToString() : FString();
		if (auto DestSlot = ActorRec.TryEnterField("DestinationCameraName", bSaving && !Actor.DestinationCameraName.IsNone()))
		{
			DestSlot.GetValue() << DestCamStr;
			if (!bSaving && !DestCamStr.empty())
				Actor.DestinationCameraName = FName(DestCamStr);
		}
		if (auto MapSlot = ActorRec.TryEnterField("NextMapPath", bSaving && !Actor.NextMapPath.empty()))
			MapSlot.GetValue() << Actor.NextMapPath;
		if (auto ReqSlot = ActorRec.TryEnterField("bRequiresPower", bSaving))
			ReqSlot.GetValue() << Actor.bRequiresPower;
		if (auto SrcCountSlot = ActorRec.TryEnterField("RequiredPowerSources", bSaving))
			SrcCountSlot.GetValue() << Actor.RequiredPowerSources;
		if (auto GraySlot = ActorRec.TryEnterField("bGrayscaleFrame", bSaving))
			GraySlot.GetValue() << Actor.bGrayscaleFrame;
		if (auto LockSlot = ActorRec.TryEnterField("bShowLockScreen", bSaving))
			LockSlot.GetValue() << Actor.bShowLockScreen;
		if (auto SrcNameSlot = ActorRec.TryEnterField("SourcePowerTargetName", bSaving && !Actor.SourcePowerTargetName.empty()))
			SrcNameSlot.GetValue() << Actor.SourcePowerTargetName;
	}

	return true;
}

bool SerializeMatrix(FStructuredArchive::FSlot Slot, FMatrix& Matrix)
{
	FArchive& Ar = Slot.GetUnderlyingArchive();
	int32 Count = 16;
	FStructuredArchive::FArray Arr = Slot.EnterArray(Count);
	if (Ar.IsLoading() && Count != 16)
		return false;
	for (int32 r = 0; r < 4; ++r)
		for (int32 c = 0; c < 4; ++c)
			Arr.EnterElement() << Matrix.M[r][c];
	return !Ar.IsLoading() || (!Ar.IsError() && IsFiniteMatrix(Matrix));
}

// 그림자 투영 행렬과 깊이 파일 이름 또는 내장 깊이 데이터를 직렬화한다.
bool SerializeFrozenShadow(FStructuredArchive::FSlot Slot, FMatrix& PhotoToShadowClip, TArray<uint16>& Depth,
	FString& DepthFile)
{
	FArchive& Ar = Slot.GetUnderlyingArchive();
	FStructuredArchive::FRecord Record = Slot.EnterRecord();
	if (!SerializeMatrix(Record.EnterField("PhotoToShadowClip"), PhotoToShadowClip))
		return false;

	if (auto FileSlot = Record.TryEnterField("DepthFile", !DepthFile.empty()))
	{
		FileSlot.GetValue() << DepthFile;
		return !Ar.IsError() && !DepthFile.empty();
	}

	FString Hex;
	if (Ar.IsSaving())
	{
		constexpr char Digits[] = "0123456789abcdef";
		Hex.reserve(Depth.Num() * 4);
		for (uint16 Value : Depth)
			for (int32 Shift = 12; Shift >= 0; Shift -= 4)
				Hex.push_back(Digits[(Value >> Shift) & 0xf]);
	}
	Record << SA_VALUE("Depth16Hex", Hex);
	if (Ar.IsLoading())
	{
		const int64 TexelCount = static_cast<int64>(Hex.size() / 4);
		if (Hex.size() % 4 != 0 || !FFrozenPhotoLightData::GetShadowMapSize(TexelCount))
			return false;
		Depth.SetNum(static_cast<int32>(TexelCount));
		for (int32 Index = 0; Index < Depth.Num(); ++Index)
		{
			uint16 Value = 0;
			for (int32 DigitIndex = 0; DigitIndex < 4; ++DigitIndex)
			{
				const char Digit = Hex[Index * 4 + DigitIndex];
				const int32 Nibble = Digit >= '0' && Digit <= '9' ? Digit - '0' : Digit - 'a' + 10;
				if (Nibble < 0 || Nibble > 15 || (Digit > '9' && Digit < 'a'))
					return false;
				Value = static_cast<uint16>((Value << 4) | Nibble);
			}
			Depth[Index] = Value;
		}
	}
	return !Ar.IsError();
}

// .kphoto와 같은 폴더의 16비트 그림자 깊이 파일을 읽는다.
bool ReadFrozenShadowDepth(const FString& SourceAssetPath, const FString& DepthFile, TArray<uint16>& OutDepth)
{
	const fs::path AssetPath = PhotoAsset::ResolveDiskPath(SourceAssetPath);
	const fs::path FileName = FPaths::FromUtf8(DepthFile);
	if (AssetPath.empty() || FileName != FileName.filename() || FileName.extension() != L".bin" ||
		DepthFile.find(':') != FString::npos || DepthFile.find('\0') != FString::npos)
		return false;

	std::ifstream File(AssetPath.parent_path() / FileName, std::ios::binary | std::ios::ate);
	if (!File)
		return false;
	const std::streamsize ByteCount = File.tellg();
	constexpr std::streamsize BytesPerTexel = sizeof(uint16);
	const int64 TexelCount = ByteCount / BytesPerTexel;
	if (ByteCount % BytesPerTexel != 0 || !FFrozenPhotoLightData::GetShadowMapSize(TexelCount))
		return false;

	OutDepth.SetNum(static_cast<int32>(TexelCount));
	File.seekg(0, std::ios::beg);
	return static_cast<bool>(File.read(reinterpret_cast<char*>(OutDepth.GetData()), ByteCount));
}

// 깊이값이 바뀌면 새 파일 이름을 만들어 이전 .kphoto의 그림자 참조를 보존한다.
fs::path MakeFrozenShadowFileName(const fs::path& AssetPath, const TArray<uint16>& Depth)
{
	uint64 Hash = 14695981039346656037ull;
	const auto* Bytes = reinterpret_cast<const uint8*>(Depth.GetData());
	const size_t ByteCount = Depth.Num() * sizeof(uint16);
	for (size_t Index = 0; Index < ByteCount; ++Index)
	{
		Hash ^= Bytes[Index];
		Hash *= 1099511628211ull;
	}

	fs::path FileName = AssetPath.stem();
	FileName += L"_Shadow_" + std::to_wstring(Hash) + L".bin";
	return FileName;
}

// 임시 파일을 모두 쓴 뒤 대상 경로에 반영한다.
bool WritePhotoFileAtomically(const fs::path& Path, const void* Data, std::streamsize Size)
{
	fs::path TempPath = Path;
	TempPath += L"." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetCurrentThreadId()) + L".tmp";
	std::ofstream File(TempPath, std::ios::binary | std::ios::trunc);
	if (!File)
		return false;

	File.write(static_cast<const char*>(Data), Size);
	File.close();
	if (File && MoveFileExW(TempPath.c_str(), Path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
		return true;

	std::error_code Ec;
	fs::remove(TempPath, Ec);
	return false;
}

bool SerializeFrustumPlanes(FStructuredArchive::FSlot Slot, FFrustumPlanes& Volume)
{
	FArchive& Ar = Slot.GetUnderlyingArchive();
	int32 Count = 6;
	FStructuredArchive::FArray Arr = Slot.EnterArray(Count);
	if (Ar.IsLoading() && Count != 6)
		return false;
	for (int32 i = 0; i < 6; ++i)
	{
		FStructuredArchive::FRecord Rec = Arr.EnterElement().EnterRecord();
		Rec << SA_VALUE("Normal", Volume.Planes[i].Normal);
		Rec << SA_VALUE("Distance", Volume.Planes[i].Distance);
		if (Ar.IsLoading() && (!IsFiniteVec3(Volume.Planes[i].Normal) || !std::isfinite(Volume.Planes[i].Distance)))
			return false;
	}
	return !Ar.IsError();
}

void SerializeStaticMeshData(FStructuredArchive::FSlot Slot, FStaticMeshData& Mesh)
{
	FArchive& Ar = Slot.GetUnderlyingArchive();
	FStructuredArchive::FRecord Rec = Slot.EnterRecord();

	int32 VertexCount = Mesh.Vertices.Num();
	FStructuredArchive::FArray VertArr = Rec.EnterArray("Vertices", VertexCount);
	if (Ar.IsLoading() && VertexCount >= 0)
		Mesh.Vertices.SetNum(VertexCount);
	for (int32 i = 0; i < VertexCount; ++i)
	{
		FVertex& V = Mesh.Vertices[i];
		FStructuredArchive::FRecord VRec = VertArr.EnterElement().EnterRecord();
		VRec << SA_VALUE("Position", V.Position);
		VRec << SA_VALUE("Normal", V.Normal);
		VRec << SA_VALUE("Tangent", V.Tangent);
		VRec << SA_VALUE("UV", V.UV);
		VRec << SA_VALUE("Color", V.Color);
	}

	int32 IndexCount = Mesh.Indices.Num();
	FStructuredArchive::FArray IdxArr = Rec.EnterArray("Indices", IndexCount);
	if (Ar.IsLoading() && IndexCount >= 0)
		Mesh.Indices.SetNum(IndexCount);
	for (int32 i = 0; i < IndexCount; ++i)
		IdxArr.EnterElement() << Mesh.Indices[i];

	int32 SectionCount = Mesh.Sections.Num();
	FStructuredArchive::FArray SecArr = Rec.EnterArray("Sections", SectionCount);
	if (Ar.IsLoading() && SectionCount >= 0)
		Mesh.Sections.SetNum(SectionCount);
	for (int32 i = 0; i < SectionCount; ++i)
	{
		FStaticMeshSection& Sec = Mesh.Sections[i];
		FStructuredArchive::FRecord SecRec = SecArr.EnterElement().EnterRecord();
		SecRec << SA_VALUE("StartIndex", Sec.StartIndex);
		SecRec << SA_VALUE("IndexCount", Sec.IndexCount);
		SecRec << SA_VALUE("MaterialSlotIndex", Sec.MaterialSlotIndex);
	}

	int32 SlotCount = Mesh.MaterialSlots.Num();
	FStructuredArchive::FArray MatArr = Rec.EnterArray("MaterialSlots", SlotCount);
	if (Ar.IsLoading() && SlotCount >= 0)
		Mesh.MaterialSlots.SetNum(SlotCount);
	for (int32 i = 0; i < SlotCount; ++i)
	{
		FStaticMaterialSlot& MatSlot = Mesh.MaterialSlots[i];
		FStructuredArchive::FRecord MatRec = MatArr.EnterElement().EnterRecord();
		MatRec << SA_VALUE("Name", MatSlot.Name);
		MatRec << SA_VALUE("BaseColor", MatSlot.BaseColor);
		MatRec << SA_VALUE("DiffuseTexturePath", MatSlot.DiffuseTexturePath);
		MatRec << SA_VALUE("NormalTexturePath", MatSlot.NormalTexturePath);
	}

	if (auto AabbSlot = Rec.TryEnterField("AABB", Ar.IsSaving() && !Mesh.Vertices.IsEmpty()))
	{
		FStructuredArchive::FRecord BoxRec = AabbSlot.GetValue().EnterRecord();
		BoxRec << SA_VALUE("Min", Mesh.AABB.Min);
		BoxRec << SA_VALUE("Max", Mesh.AABB.Max);
	}
	else if (Ar.IsLoading() && !Mesh.Vertices.IsEmpty())
	{
		FVector MinP = Mesh.Vertices[0].Position;
		FVector MaxP = Mesh.Vertices[0].Position;
		for (const FVertex& V : Mesh.Vertices)
		{
			MinP.X = std::min(MinP.X, V.Position.X);
			MinP.Y = std::min(MinP.Y, V.Position.Y);
			MinP.Z = std::min(MinP.Z, V.Position.Z);
			MaxP.X = std::max(MaxP.X, V.Position.X);
			MaxP.Y = std::max(MaxP.Y, V.Position.Y);
			MaxP.Z = std::max(MaxP.Z, V.Position.Z);
		}
		Mesh.AABB = FBox(MinP, MaxP);
	}
}

bool ValidateLoadedStaticMeshData(const FStaticMeshData& Mesh, FString* OutError)
{
	for (const FVertex& V : Mesh.Vertices)
	{
		if (!IsFiniteVec3(V.Position) || !IsFiniteVec3(V.Normal) || !IsFiniteVec4(V.Tangent) ||
			!IsFiniteVec2(V.UV) || !IsFiniteVec4(V.Color))
		{
			SetError(OutError, "Static mesh contains non-finite vertex attributes");
			return false;
		}
	}
	FString ValidationError;
	if (!Mesh.Validate(ValidationError))
	{
		SetError(OutError, ValidationError);
		return false;
	}
	return true;
}

void EnsureMeshSectionsAndSlots(FStaticMeshData& Mesh)
{
	if (Mesh.MaterialSlots.IsEmpty())
		Mesh.MaterialSlots.Add({"Default"});
	if (Mesh.Sections.IsEmpty() && !Mesh.Indices.IsEmpty())
		Mesh.Sections.Add({0, static_cast<uint32>(Mesh.Indices.Num()), 0});
}

bool DefaultResolveMeshSource(const FString& MeshPath, FStaticMeshData& OutMesh)
{
	const FString Normalized = PhotoAsset::NormalizeAssetPath(MeshPath);
	if (Normalized.empty())
		return false;

	if (const UStaticMesh* LoadedMesh = UAssetManager::GetAssetByPath<UStaticMesh>(Normalized))
	{
		OutMesh = LoadedMesh->GetMeshData();
		EnsureMeshSectionsAndSlots(OutMesh);
		return true;
	}

	if (Normalized == "Cube")
	{
		if (TUniquePtr<FStaticMeshData> Cube = FGeometryGenerator::CreateCube(100.0f, FVector4(1.0f, 1.0f, 1.0f, 1.0f)))
		{
			OutMesh = std::move(*Cube);
			EnsureMeshSectionsAndSlots(OutMesh);
			return true;
		}
	}
	return false;
}

bool ReadFileBytes(const FString& AssetPath, TArray<uint8>& OutBytes, FString* OutError)
{
	OutBytes.Reset();
	const fs::path DiskPath = PhotoAsset::ResolveDiskPath(AssetPath);
	if (DiskPath.empty())
	{
		SetError(OutError, "Empty asset path");
		return false;
	}

	std::ifstream File(DiskPath, std::ios::binary | std::ios::ate);
	if (!File.is_open())
	{
		SetError(OutError, "Could not open .kphoto file: " + AssetPath);
		return false;
	}

	const std::streamsize Size = File.tellg();
	if (Size <= 0)
	{
		SetError(OutError, ".kphoto file is empty: " + AssetPath);
		return false;
	}

	OutBytes.SetNum(static_cast<int32>(Size));
	File.seekg(0, std::ios::beg);
	if (!File.read(reinterpret_cast<char*>(OutBytes.GetData()), Size))
	{
		OutBytes.Reset();
		SetError(OutError, "Failed to read .kphoto file: " + AssetPath);
		return false;
	}
	return true;
}
}

namespace PhotoAsset
{
FString NormalizeAssetPath(const FString& Path)
{
	FString Result = Path;
	const auto IsSpace = [](unsigned char C) { return C == ' ' || C == '\t' || C == '\r' || C == '\n'; };
	while (!Result.empty() && IsSpace(static_cast<unsigned char>(Result.front())))
		Result.erase(Result.begin());
	while (!Result.empty() && IsSpace(static_cast<unsigned char>(Result.back())))
		Result.pop_back();

	std::replace(Result.begin(), Result.end(), '\\', '/');
	while (Result.rfind("./", 0) == 0)
		Result.erase(0, 2);

	if (Result.empty())
		return Result;

	const fs::path InputFs = FPaths::FromUtf8(Result);
	if (InputFs.is_absolute() && FPaths::HasProject())
	{
		std::error_code Ec;
		const fs::path ProjRoot = fs::weakly_canonical(FPaths::ProjectDir(), Ec);
		const fs::path AbsNorm = fs::weakly_canonical(InputFs, Ec);
		if (!ProjRoot.empty() && !AbsNorm.empty())
		{
			const fs::path Rel = AbsNorm.lexically_relative(ProjRoot);
			const FString RelUtf8 = FPaths::ToUtf8(Rel);
			if (!RelUtf8.empty() && RelUtf8 != "." && RelUtf8.rfind("..", 0) != 0)
			{
				Result = RelUtf8;
				std::replace(Result.begin(), Result.end(), '\\', '/');
			}
		}
	}

	return Result;
}

FString DeriveThumbnailPath(const FString& PhotoAssetPath)
{
	const FString Normalized = NormalizeAssetPath(PhotoAssetPath);
	if (Normalized.empty())
		return {};
	fs::path P = FPaths::FromUtf8(Normalized);
	P.replace_extension(L".png");
	FString Out = FPaths::ToUtf8(P);
	std::replace(Out.begin(), Out.end(), '\\', '/');
	return Out;
}

FString DeriveBackdropTexturePath(const FString& PhotoAssetPath)
{
	const FString Normalized = NormalizeAssetPath(PhotoAssetPath);
	if (Normalized.empty())
		return {};
	fs::path P = FPaths::FromUtf8(Normalized);
	const fs::path Stem = P.stem();
	fs::path FileName = Stem;
	FileName += L"_Backdrop.png";
	P.replace_filename(FileName);
	FString Out = FPaths::ToUtf8(P);
	std::replace(Out.begin(), Out.end(), '\\', '/');
	return Out;
}

std::filesystem::path ResolveDiskPath(const FString& AssetPath)
{
	const FString Normalized = NormalizeAssetPath(AssetPath);
	if (Normalized.empty())
		return {};
	fs::path Path = FPaths::FromUtf8(Normalized);
	if (Path.is_relative() && FPaths::HasProject())
		return FPaths::ProjectDir() / Path;
	return Path;
}

float ComputeDefaultPhotoVerticalFovDeg(float PlayerCameraVFovDeg, float FrameHeightFraction)
{
	const float ClampedFov = std::clamp(PlayerCameraVFovDeg, 5.0f, 170.0f);
	const float ClampedFraction = std::clamp(FrameHeightFraction, 0.05f, 1.0f);
	const float HalfRad = FMath::DegreesToRadians(ClampedFov) * 0.5f;
	const float CroppedHalfRad = std::atan(ClampedFraction * std::tan(HalfRad));
	return FMath::RadiansToDegrees(2.0f * CroppedHalfRad);
}

FMatrix BuildDefaultPhotoToClip(float Aspect, float NearClip, float FarClip, float VerticalFovDeg)
{
	FMinimalViewInfo POV;
	POV.Location = FVector::ZeroVector;
	POV.Rotation = FRotator(0.0f, 0.0f, 0.0f);
	POV.FOV = VerticalFovDeg > 0.0f ? VerticalFovDeg : ComputeDefaultPhotoVerticalFovDeg();
	POV.AspectRatio = std::max(Aspect, 0.01f);
	POV.NearClip = std::max(NearClip, 0.1f);
	POV.FarClip = std::max(FarClip, POV.NearClip + 1.0f);
	POV.bIsOrthogonal = false;
	return POV.CalculateViewMatrix() * POV.CalculateProjectionMatrix();
}

FFrustumPlanes BuildDefaultPhotoVolume(const FMatrix& PhotoToClip, float NearClip, float CaptureMaxDepth)
{
	FFrustumPlanes Volume = ExtractFrustumPlanes(PhotoToClip);
	Volume.Planes[4] = {XAxisVector, -NearClip};
	Volume.Planes[5] = {-XAxisVector, CaptureMaxDepth};
	return Volume;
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
	FFrustumPlanes Local{};
	for (int32 Index = 0; Index < 6; ++Index)
		Local.Planes[Index] = ToLocalPlane(Volume.Planes[Index], LocalToWorld);
	return Local;
}

FStaticMeshData BuildBackdropMeshData(const FMatrix& PhotoToClip, const FVector& LocalForward, float FarDepth)
{
	FStaticMeshData Data;
	const FMatrix ClipToPhoto = PhotoToClip.Inverse();
	const FVector Forward = LocalForward.GetSafeNormal();
	if (Forward.SizeSquared() <= SMALL_NUMBER || FarDepth <= KINDA_SMALL_NUMBER)
		return Data;

	const FVector2 NdcCorners[4] = {
		FVector2(-1.0f,  1.0f), // TL (0, 0)
		FVector2( 1.0f,  1.0f), // TR (1, 0)
		FVector2( 1.0f, -1.0f), // BR (1, 1)
		FVector2(-1.0f, -1.0f), // BL (0, 1)
	};
	const FVector2 UvCorners[4] = {
		FVector2(0.0f, 0.0f),
		FVector2(1.0f, 0.0f),
		FVector2(1.0f, 1.0f),
		FVector2(0.0f, 1.0f),
	};

	FVector FarPts[4];
	for (int32 i = 0; i < 4; ++i)
	{
		const FVector4 Unproj = ClipToPhoto.TransformFVector4(FVector4(NdcCorners[i].X, NdcCorners[i].Y, 0.5f, 1.0f));
		if (std::abs(Unproj.W) <= KINDA_SMALL_NUMBER)
			return Data;
		const FVector RayPoint(Unproj.X / Unproj.W, Unproj.Y / Unproj.W, Unproj.Z / Unproj.W);
		const float Depth = FVector::Dot(Forward, RayPoint);
		if (Depth <= KINDA_SMALL_NUMBER)
			return Data;
		FarPts[i] = RayPoint * (FarDepth / Depth);
	}

	const FVector Normal = FVector::Cross(FarPts[1] - FarPts[0], FarPts[2] - FarPts[0]).GetSafeNormal();
	for (int32 i = 0; i < 4; ++i)
	{
		FVertex V;
		V.Position = FarPts[i];
		V.Normal = Normal;
		V.UV = UvCorners[i];
		V.Color = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
		Data.Vertices.Add(V);
	}
	// Far 면 (카메라 쪽에서 바라봤을 때 D3D11 CW 와인딩)
	Data.Indices.Add(0); Data.Indices.Add(1); Data.Indices.Add(2);
	Data.Indices.Add(0); Data.Indices.Add(2); Data.Indices.Add(3);

	FStaticMeshSection Section;
	Section.StartIndex = 0;
	Section.IndexCount = static_cast<uint32>(Data.Indices.Num());
	Section.MaterialSlotIndex = 0;
	Data.Sections.Add(Section);

	FStaticMaterialSlot Slot;
	Slot.BaseColor = FVector4(1.0f, 1.0f, 1.0f, 1.0f);
	Data.MaterialSlots.Add(Slot);

	FVector MinP = Data.Vertices[0].Position;
	FVector MaxP = Data.Vertices[0].Position;
	for (const FVertex& V : Data.Vertices)
	{
		MinP.X = std::min(MinP.X, V.Position.X); MinP.Y = std::min(MinP.Y, V.Position.Y); MinP.Z = std::min(MinP.Z, V.Position.Z);
		MaxP.X = std::max(MaxP.X, V.Position.X); MaxP.Y = std::max(MaxP.Y, V.Position.Y); MaxP.Z = std::max(MaxP.Z, V.Position.Z);
	}
	Data.AABB = FBox(MinP, MaxP);
	return Data;
}

namespace
{
bool HasUsablePhotoToClip(const FMatrix& Matrix)
{
	if (!IsFiniteMatrix(Matrix) || std::abs(Matrix.M[2][1]) <= KINDA_SMALL_NUMBER)
		return false;
	const float Det = Matrix.Determinant();
	return std::isfinite(Det) && std::abs(Det) > SMALL_NUMBER;
}

void ResolveStandaloneCameraParams(
	const FPhotoAssetData& Asset,
	float FallbackAspect,
	float& OutSafeNear,
	float& OutSafeFar,
	FMatrix& OutProjection)
{
	OutSafeNear = std::max(Asset.NearClip, 0.5f);
	OutSafeFar = std::max(100000.0f, Asset.CaptureMaxDepth * 2.0f);
	const float SafeAspect = std::isfinite(FallbackAspect) ? std::clamp(FallbackAspect, 0.25f, 4.0f) : 1.5f;
	OutProjection = HasUsablePhotoToClip(Asset.PhotoToClip)
		? Asset.PhotoToClip
		: BuildDefaultPhotoToClip(SafeAspect, OutSafeNear, OutSafeFar);
}
}

bool BuildPreviewSceneView(const FPhotoAssetData& Asset, uint32 Width, uint32 Height, FSceneView& OutView)
{
	if (Width == 0 || Height == 0)
		return false;

	const float ExactAspect = static_cast<float>(Width) / static_cast<float>(Height);
	float SafeNear = 0.0f;
	float SafeFar = 0.0f;
	FMatrix Projection;
	ResolveStandaloneCameraParams(Asset, ExactAspect, SafeNear, SafeFar, Projection);
	const float ExtractedFovDeg = FMath::RadiansToDegrees(2.0f * std::atan(1.0f / std::abs(Projection.M[2][1])));

	OutView = FSceneView{};
	OutView.ViewIndex = 0;
	OutView.bGameView = true;
	OutView.bIsPerspective = true;
	OutView.bIsWireframe = false;
	OutView.ViewRect = FRect{0.0f, 0.0f, static_cast<float>(Width), static_cast<float>(Height)};
	OutView.ViewLocation = FVector::ZeroVector;
	OutView.ViewRotation = FRotator(0.0f, 0.0f, 0.0f);
	OutView.ViewForward = XAxisVector;
	OutView.ViewMatrix = FMatrix::Identity;
	OutView.ProjectionMatrix = Projection;
	OutView.ViewProjectionMatrix = Projection;
	OutView.FieldOfView = std::clamp(ExtractedFovDeg, 5.0f, 170.0f);
	OutView.AspectRatio = ExactAspect;
	OutView.NearClip = SafeNear;
	OutView.FarClip = SafeFar;
	OutView.Frustum = ExtractFrustumPlanes(OutView.ViewProjectionMatrix);
	OutView.FrustumCorners = GenerateFrustumCorners(OutView.ViewProjectionMatrix.Inverse());
	return true;
}

bool ApplyStandaloneBakeOutputs(FPhotoAssetData& InOutAsset, const FString& AssetPath)
{
	const FString NormalizedPath = NormalizeAssetPath(AssetPath);
	if (NormalizedPath.empty())
		return false;

	float SafeNear = 0.0f;
	float SafeFar = 0.0f;
	ResolveStandaloneCameraParams(InOutAsset, InOutAsset.Aspect, SafeNear, SafeFar, InOutAsset.PhotoToClip);

	InOutAsset.ThumbnailPath = DeriveThumbnailPath(NormalizedPath);
	if (InOutAsset.bIncludeBackdrop)
	{
		InOutAsset.BackdropTexturePath = DeriveBackdropTexturePath(NormalizedPath);
		const float BackdropDepth = std::min(std::max(InOutAsset.CaptureMaxDepth * 4.5f, 8000.0f), SafeFar * 0.5f);
		InOutAsset.BackdropMesh = BuildBackdropMeshData(InOutAsset.PhotoToClip, XAxisVector, BackdropDepth);
	}
	else
	{
		InOutAsset.BackdropTexturePath.clear();
		InOutAsset.BackdropMesh = FStaticMeshData{};
	}
	return true;
}

// 깊이 파일 이름을 받으면 .kphoto에 참조를 쓰고, 이름이 없으면 깊이를 내장한다.
static bool SerializePhotoAssetBytes(const FPhotoAssetData& Asset, TArray<uint8>& OutBytes, FString* OutError,
	const FString& ShadowDepthFile)
{
	OutBytes.Reset();
	if (Asset.Aspect <= 0.0f || !std::isfinite(Asset.Aspect) ||
		Asset.NearClip <= 0.0f || !std::isfinite(Asset.NearClip) ||
		Asset.CaptureMaxDepth <= Asset.NearClip || !std::isfinite(Asset.CaptureMaxDepth))
	{
		SetError(OutError, "Invalid camera/frustum parameters in FPhotoAssetData");
		return false;
	}
	if (!IsFiniteMatrix(Asset.PhotoToClip))
	{
		SetError(OutError, "PhotoToClip contains non-finite values");
		return false;
	}

	FMemoryWriter Writer(OutBytes);
	Writer.SetIsPersistent(true);
	{
		FJsonArchiveOutputFormatter Formatter(Writer);
		FStructuredArchive Ar(Formatter);
		FStructuredArchive::FRecord Root = Ar.Open().EnterRecord();

		int32 Version = FPhotoAssetData::CurrentVersion;
		float Aspect = Asset.Aspect;
		float NearClip = Asset.NearClip;
		float CaptureMaxDepth = Asset.CaptureMaxDepth;
		bool bIncludeBackdrop = Asset.bIncludeBackdrop;
		FString ThumbnailPath = NormalizeAssetPath(Asset.ThumbnailPath);
		FString BackdropTexturePath = NormalizeAssetPath(Asset.BackdropTexturePath);
		FMatrix PhotoToClip = Asset.PhotoToClip;
		FFrustumPlanes VolumeInPhoto = Asset.VolumeInPhoto;

		Root << SA_VALUE("Version", Version);
		Root << SA_VALUE("Aspect", Aspect);
		Root << SA_VALUE("NearClip", NearClip);
		Root << SA_VALUE("CaptureMaxDepth", CaptureMaxDepth);
		Root << SA_VALUE("bIncludeBackdrop", bIncludeBackdrop);
		Root << SA_VALUE("ThumbnailPath", ThumbnailPath);
		if (auto BgTexSlot = Root.TryEnterField("BackdropTexturePath", !BackdropTexturePath.empty()))
			BgTexSlot.GetValue() << BackdropTexturePath;

		if (!SerializeMatrix(Root.EnterField("PhotoToClip"), PhotoToClip))
		{
			SetError(OutError, "Failed to serialize PhotoToClip");
			return false;
		}
		if (!SerializeFrustumPlanes(Root.EnterField("VolumeInPhoto"), VolumeInPhoto))
		{
			SetError(OutError, "Failed to serialize VolumeInPhoto");
			return false;
		}

		const bool bHasBackdropMesh = !Asset.BackdropMesh.Vertices.IsEmpty() && !Asset.BackdropMesh.Indices.IsEmpty();
		if (auto BgMeshSlot = Root.TryEnterField("BackdropMesh", bHasBackdropMesh))
		{
			FStaticMeshData BackdropCopy = Asset.BackdropMesh;
			SerializeStaticMeshData(BgMeshSlot.GetValue(), BackdropCopy);
		}

		if (auto LightSlot = Root.TryEnterField("FrozenLight", Asset.FrozenLight.bEnabled))
		{
			FStructuredArchive::FRecord LightRec = LightSlot.GetValue().EnterRecord();
			FVector Dir = Asset.FrozenLight.LocalDirectionalDirection;
			FVector Color = Asset.FrozenLight.DirectionalColor;
			float Intensity = Asset.FrozenLight.DirectionalIntensity;
			FVector4 Ambient = Asset.FrozenLight.AmbientColorIntensity;
			LightRec << SA_VALUE("LocalDirectionalDirection", Dir);
			LightRec << SA_VALUE("DirectionalColor", Color);
			LightRec << SA_VALUE("DirectionalIntensity", Intensity);
			LightRec << SA_VALUE("AmbientColorIntensity", Ambient);
			const bool bHasShadow = FFrozenPhotoLightData::GetShadowMapSize(Asset.FrozenLight.BakedShadowDepth.Num()) != 0;
			if (auto ShadowSlot = LightRec.TryEnterField("Shadow", bHasShadow))
			{
				FMatrix PhotoToShadowClip = Asset.FrozenLight.PhotoToShadowClip;
				FString DepthFile = ShadowDepthFile;
				TArray<uint16> InlineDepth;
				if (DepthFile.empty())
					InlineDepth = Asset.FrozenLight.BakedShadowDepth;
				if (!SerializeFrozenShadow(ShadowSlot.GetValue(), PhotoToShadowClip, InlineDepth, DepthFile))
				{
					SetError(OutError, "Photo asset has invalid frozen shadow");
					return false;
				}
			}
		}

		if (auto RollSlot = Root.TryEnterField("RequiredPlacementRoll", Asset.RequiredPlacementRoll.has_value()))
		{
			float RollVal = *Asset.RequiredPlacementRoll;
			RollSlot.GetValue() << RollVal;
		}

		int32 PieceCount = Asset.Pieces.Num();
		FStructuredArchive::FArray PiecesArr = Root.EnterArray("Pieces", PieceCount);
		for (int32 i = 0; i < PieceCount; ++i)
		{
			const FPhotoPuzzlePiece& Piece = Asset.Pieces[i];
			FStructuredArchive::FRecord PieceRec = PiecesArr.EnterElement().EnterRecord();

			FTransform BoxInPhoto = Piece.BoxInPhoto;
			FTransform MeshInBox = Piece.MeshInBox;
			FMatrix CapturedMeshInPhoto = Piece.CapturedMeshInPhoto == FMatrix()
				? (MeshInBox.GetLocalMatrix() * BoxInPhoto.GetLocalMatrix())
				: Piece.CapturedMeshInPhoto;
			FVector BoxExtent = Piece.BoxExtent;
			FString Mobility = MobilityToString(Piece.Mobility);
			bool bPhotoCaptureTarget = Piece.bPhotoCaptureTarget;

			PieceRec << SA_VALUE("BoxInPhoto", BoxInPhoto);
			PieceRec << SA_VALUE("MeshInBox", MeshInBox);
			if (!SerializeMatrix(PieceRec.EnterField("CapturedMeshInPhoto"), CapturedMeshInPhoto))
			{
				SetError(OutError, "Failed to serialize piece CapturedMeshInPhoto");
				return false;
			}
			PieceRec << SA_VALUE("BoxExtent", BoxExtent);
			PieceRec << SA_VALUE("Mobility", Mobility);
			PieceRec << SA_VALUE("bPhotoCaptureTarget", bPhotoCaptureTarget);

			if (auto PhysSlot = PieceRec.TryEnterField("PhysicsSettings", Piece.PhysicsSettings != nullptr))
			{
				FBodyInstance Copy;
				Copy.CopyBodyInstancePropertiesFrom(*Piece.PhysicsSettings);
				FBodyInstance::StaticStruct()->SerializeTaggedProperties(PhysSlot.GetValue(), &Copy);
			}

			int32 MatCount = Piece.Materials.Num();
			FStructuredArchive::FArray MatsArr = PieceRec.EnterArray("Materials", MatCount);
			for (int32 m = 0; m < MatCount; ++m)
			{
				UMaterial* MatPtr = Piece.Materials[m];
				UMaterial::SerializeMaterialReference(MatsArr.EnterElement(), MatPtr);
			}

			FString SourceMeshPath = NormalizeAssetPath(Piece.SourceMeshPath);
			if (auto SrcSlot = PieceRec.TryEnterField("SourceMeshPath", !SourceMeshPath.empty()))
				SrcSlot.GetValue() << SourceMeshPath;

			if (auto SolidSlot = PieceRec.TryEnterField("Solid", Piece.CapturedSolid != nullptr))
			{
				std::shared_ptr<const FMeshCutSolid> SolidPtr = Piece.CapturedSolid;
				if (!SerializeMeshCutSolid(SolidSlot.GetValue(), SolidPtr))
				{
					SetError(OutError, "Failed to serialize piece FMeshCutSolid");
					return false;
				}
			}
			else if (auto MeshSlot = PieceRec.TryEnterField("CapturedMesh",
				!Piece.CapturedSolid && !Piece.CapturedMesh.Vertices.IsEmpty()))
			{
				FStaticMeshData MeshCopy = Piece.CapturedMesh;
				SerializeStaticMeshData(MeshSlot.GetValue(), MeshCopy);
			}
		}

		if (auto ActorsField = Root.TryEnterField("CapturedActors", !Asset.CapturedActors.IsEmpty()))
		{
			int32 ActorCount = Asset.CapturedActors.Num();
			FStructuredArchive::FArray ActorsArr = ActorsField.GetValue().EnterArray(ActorCount);
			for (int32 i = 0; i < ActorCount; ++i)
			{
				FPhotoCapturedActor ActorCopy = Asset.CapturedActors[i];
				if (!SerializeCapturedActor(ActorsArr.EnterElement().EnterRecord(), ActorCopy, true, OutError))
					return false;
			}
		}

		Ar.Close();
	}

	if (Writer.IsError())
	{
		SetError(OutError, "JSON writer reported an error");
		return false;
	}
	return true;
}

// 별도 파일 없이 다시 읽을 수 있도록 사진 데이터를 메모리에 직렬화한다.
bool SaveToBytes(const FPhotoAssetData& Asset, TArray<uint8>& OutBytes, FString* OutError)
{
	return SerializePhotoAssetBytes(Asset, OutBytes, OutError, {});
}

bool LoadFromBytes(const TArray<uint8>& Bytes, FPhotoAssetData& OutAsset, const FString& SourceAssetPath,
	FString* OutError, const FMeshSourceResolver& MeshResolver)
{
	if (Bytes.IsEmpty())
	{
		SetError(OutError, "Empty .kphoto data");
		return false;
	}

	try
	{
		FMemoryReader Reader(Bytes, true);
		FJsonArchiveInputFormatter Formatter(Reader);
		if (Reader.IsError())
		{
			SetError(OutError, "Invalid JSON syntax in .kphoto data");
			return false;
		}

		FStructuredArchive Ar(Formatter);
		FStructuredArchive::FRecord Root = Ar.Open().EnterRecord();

		FPhotoAssetData Loaded;
		Loaded.Version = 0;
		Root << SA_VALUE("Version", Loaded.Version);
		if (Loaded.Version < 1 || Loaded.Version > FPhotoAssetData::CurrentVersion)
		{
			SetError(OutError, "Unsupported .kphoto version");
			return false;
		}

		if (auto AspectSlot = Root.TryEnterField("Aspect", false))
			AspectSlot.GetValue() << Loaded.Aspect;
		if (auto NearSlot = Root.TryEnterField("NearClip", false))
			NearSlot.GetValue() << Loaded.NearClip;
		if (auto FarSlot = Root.TryEnterField("CaptureMaxDepth", false))
			FarSlot.GetValue() << Loaded.CaptureMaxDepth;
		if (auto BgFlagSlot = Root.TryEnterField("bIncludeBackdrop", false))
			BgFlagSlot.GetValue() << Loaded.bIncludeBackdrop;

		if (!std::isfinite(Loaded.Aspect) || Loaded.Aspect <= 0.0f ||
			!std::isfinite(Loaded.NearClip) || Loaded.NearClip <= 0.0f ||
			!std::isfinite(Loaded.CaptureMaxDepth) || Loaded.CaptureMaxDepth <= Loaded.NearClip)
		{
			SetError(OutError, "Invalid camera/frustum parameters in .kphoto");
			return false;
		}

		if (auto ThumbSlot = Root.TryEnterField("ThumbnailPath", false))
		{
			ThumbSlot.GetValue() << Loaded.ThumbnailPath;
			Loaded.ThumbnailPath = NormalizeAssetPath(Loaded.ThumbnailPath);
		}
		if (Loaded.ThumbnailPath.empty() && !SourceAssetPath.empty())
			Loaded.ThumbnailPath = DeriveThumbnailPath(SourceAssetPath);

		if (auto BgTexSlot = Root.TryEnterField("BackdropTexturePath", false))
		{
			BgTexSlot.GetValue() << Loaded.BackdropTexturePath;
			Loaded.BackdropTexturePath = NormalizeAssetPath(Loaded.BackdropTexturePath);
		}
		if (Loaded.bIncludeBackdrop && Loaded.BackdropTexturePath.empty() && !SourceAssetPath.empty())
			Loaded.BackdropTexturePath = DeriveBackdropTexturePath(SourceAssetPath);

		if (auto ClipSlot = Root.TryEnterField("PhotoToClip", false))
		{
			if (!SerializeMatrix(ClipSlot.GetValue(), Loaded.PhotoToClip))
			{
				SetError(OutError, "Invalid PhotoToClip matrix in .kphoto");
				return false;
			}
		}
		else
		{
			Loaded.PhotoToClip = BuildDefaultPhotoToClip(Loaded.Aspect, Loaded.NearClip);
		}

		if (auto VolSlot = Root.TryEnterField("VolumeInPhoto", false))
		{
			if (!SerializeFrustumPlanes(VolSlot.GetValue(), Loaded.VolumeInPhoto))
			{
				SetError(OutError, "Invalid VolumeInPhoto in .kphoto");
				return false;
			}
		}
		else
		{
			Loaded.VolumeInPhoto = BuildDefaultPhotoVolume(Loaded.PhotoToClip, Loaded.NearClip, Loaded.CaptureMaxDepth);
		}

		if (auto BgMeshSlot = Root.TryEnterField("BackdropMesh", false))
		{
			SerializeStaticMeshData(BgMeshSlot.GetValue(), Loaded.BackdropMesh);
			if (!Loaded.BackdropMesh.Vertices.IsEmpty() &&
				!ValidateLoadedStaticMeshData(Loaded.BackdropMesh, OutError))
			{
				return false;
			}
		}

		if (auto LightSlot = Root.TryEnterField("FrozenLight", false))
		{
			FStructuredArchive::FRecord LightRec = LightSlot.GetValue().EnterRecord();
			FFrozenPhotoLightData LightData;
			if (auto DirField = LightRec.TryEnterField("LocalDirectionalDirection", false))
				DirField.GetValue() << LightData.LocalDirectionalDirection;
			if (auto ColorField = LightRec.TryEnterField("DirectionalColor", false))
				ColorField.GetValue() << LightData.DirectionalColor;
			if (auto IntField = LightRec.TryEnterField("DirectionalIntensity", false))
				IntField.GetValue() << LightData.DirectionalIntensity;
			if (auto AmbField = LightRec.TryEnterField("AmbientColorIntensity", false))
				AmbField.GetValue() << LightData.AmbientColorIntensity;
			if (auto ShadowSlot = LightRec.TryEnterField("Shadow", false))
			{
				FString DepthFile;
				if (!SerializeFrozenShadow(ShadowSlot.GetValue(), LightData.PhotoToShadowClip, LightData.BakedShadowDepth, DepthFile))
				{
					SetError(OutError, "Photo asset has invalid frozen shadow");
					return false;
				}
				if (!DepthFile.empty() && !ReadFrozenShadowDepth(SourceAssetPath, DepthFile, LightData.BakedShadowDepth))
				{
					SetError(OutError, "Could not read frozen shadow depth file: " + DepthFile);
					return false;
				}
			}
			const bool bValidDir = std::isfinite(LightData.LocalDirectionalDirection.X) &&
				std::isfinite(LightData.LocalDirectionalDirection.Y) &&
				std::isfinite(LightData.LocalDirectionalDirection.Z) &&
				LightData.LocalDirectionalDirection.SizeSquared() > SMALL_NUMBER;
			const bool bValidColor = std::isfinite(LightData.DirectionalColor.X) &&
				std::isfinite(LightData.DirectionalColor.Y) &&
				std::isfinite(LightData.DirectionalColor.Z) &&
				std::isfinite(LightData.DirectionalIntensity) &&
				std::isfinite(LightData.AmbientColorIntensity.X) &&
				std::isfinite(LightData.AmbientColorIntensity.Y) &&
				std::isfinite(LightData.AmbientColorIntensity.Z) &&
				std::isfinite(LightData.AmbientColorIntensity.W);
			if (bValidDir && bValidColor)
			{
				LightData.LocalDirectionalDirection = LightData.LocalDirectionalDirection.GetSafeNormal();
				LightData.bEnabled = true;
				Loaded.FrozenLight = std::move(LightData);
			}
		}

		if (auto RollSlot = Root.TryEnterField("RequiredPlacementRoll", false))
		{
			float RollVal = 0.0f;
			RollSlot.GetValue() << RollVal;
			if (!std::isfinite(RollVal))
			{
				SetError(OutError, "Invalid RequiredPlacementRoll in .kphoto");
				return false;
			}
			Loaded.RequiredPlacementRoll = RollVal;
		}

		if (auto PiecesField = Root.TryEnterField("Pieces", false))
		{
			int32 PieceCount = 0;
			FStructuredArchive::FArray PiecesArr = PiecesField.GetValue().EnterArray(PieceCount);
			if (PieceCount < 0)
			{
				SetError(OutError, "Invalid Pieces array length in .kphoto");
				return false;
			}
			Loaded.Pieces.Reserve(PieceCount);
			for (int32 i = 0; i < PieceCount; ++i)
			{
				FPhotoPuzzlePiece& Piece = Loaded.Pieces.Emplace_GetRef();
				FStructuredArchive::FRecord PieceRec = PiecesArr.EnterElement().EnterRecord();

				if (auto BoxSlot = PieceRec.TryEnterField("BoxInPhoto", false))
					BoxSlot.GetValue() << Piece.BoxInPhoto;
				if (!IsFiniteTransform(Piece.BoxInPhoto))
				{
					SetError(OutError, "Invalid BoxInPhoto transform");
					return false;
				}

				if (auto MeshInBoxSlot = PieceRec.TryEnterField("MeshInBox", false))
					MeshInBoxSlot.GetValue() << Piece.MeshInBox;
				if (!IsFiniteTransform(Piece.MeshInBox))
				{
					SetError(OutError, "Invalid MeshInBox transform");
					return false;
				}

				if (auto MeshInPhotoSlot = PieceRec.TryEnterField("CapturedMeshInPhoto", false))
				{
					if (!SerializeMatrix(MeshInPhotoSlot.GetValue(), Piece.CapturedMeshInPhoto))
					{
						SetError(OutError, "Invalid CapturedMeshInPhoto matrix");
						return false;
					}
				}
				else
				{
					Piece.CapturedMeshInPhoto = Piece.MeshInBox.GetLocalMatrix() * Piece.BoxInPhoto.GetLocalMatrix();
				}

				if (auto ExtentSlot = PieceRec.TryEnterField("BoxExtent", false))
					ExtentSlot.GetValue() << Piece.BoxExtent;
				if (!IsFiniteVec3(Piece.BoxExtent))
				{
					SetError(OutError, "Invalid BoxExtent");
					return false;
				}

				if (auto MobilitySlot = PieceRec.TryEnterField("Mobility", false))
				{
					FString MobilityStr;
					MobilitySlot.GetValue() << MobilityStr;
					if (!StringToMobility(MobilityStr, Piece.Mobility))
					{
						SetError(OutError, "Invalid Mobility value in .kphoto");
						return false;
					}
				}

				if (auto TargetSlot = PieceRec.TryEnterField("bPhotoCaptureTarget", false))
					TargetSlot.GetValue() << Piece.bPhotoCaptureTarget;

				if (auto PhysSlot = PieceRec.TryEnterField("PhysicsSettings", false))
				{
					auto Body = std::make_shared<FBodyInstance>();
					FBodyInstance::StaticStruct()->SerializeTaggedProperties(PhysSlot.GetValue(), Body.get());
					Piece.PhysicsSettings = std::move(Body);
				}

				if (auto MatsField = PieceRec.TryEnterField("Materials", false))
				{
					int32 MatCount = 0;
					FStructuredArchive::FArray MatsArr = MatsField.GetValue().EnterArray(MatCount);
					if (MatCount < 0)
					{
						SetError(OutError, "Invalid Materials array length");
						return false;
					}
					Piece.Materials.SetNum(MatCount);
					for (int32 m = 0; m < MatCount; ++m)
					{
						UMaterial* MatPtr = nullptr;
						UMaterial::SerializeMaterialReference(MatsArr.EnterElement(), MatPtr);
						Piece.Materials[m] = MatPtr;
					}
				}

				if (auto SrcSlot = PieceRec.TryEnterField("SourceMeshPath", false))
				{
					SrcSlot.GetValue() << Piece.SourceMeshPath;
					Piece.SourceMeshPath = NormalizeAssetPath(Piece.SourceMeshPath);
				}

				bool bHasSolid = false;
				if (auto SolidSlot = PieceRec.TryEnterField("Solid", false))
				{
					if (!SerializeMeshCutSolid(SolidSlot.GetValue(), Piece.CapturedSolid) || !Piece.CapturedSolid)
					{
						SetError(OutError, "Failed to deserialize FMeshCutSolid");
						return false;
					}
					if (!BuildMeshFromMeshCutSolid(*Piece.CapturedSolid, Piece.CapturedMesh, Piece.CutMaterialSlot))
					{
						SetError(OutError, "Failed to rebuild boundary mesh from FMeshCutSolid");
						return false;
					}
					bHasSolid = true;
				}

				if (!bHasSolid)
				{
					bool bLoadedFallbackMesh = false;
					if (auto MeshSlot = PieceRec.TryEnterField("CapturedMesh", false))
					{
						SerializeStaticMeshData(MeshSlot.GetValue(), Piece.CapturedMesh);
						EnsureMeshSectionsAndSlots(Piece.CapturedMesh);
						bLoadedFallbackMesh = ValidateLoadedStaticMeshData(Piece.CapturedMesh, OutError);
						if (!bLoadedFallbackMesh)
							return false;
					}
					else if (!Piece.SourceMeshPath.empty())
					{
						const bool bResolved = MeshResolver
							? MeshResolver(Piece.SourceMeshPath, Piece.CapturedMesh)
							: DefaultResolveMeshSource(Piece.SourceMeshPath, Piece.CapturedMesh);
						if (!bResolved)
						{
							SetError(OutError, "Failed to resolve SourceMeshPath: " + Piece.SourceMeshPath);
							return false;
						}
						EnsureMeshSectionsAndSlots(Piece.CapturedMesh);
						bLoadedFallbackMesh = ValidateLoadedStaticMeshData(Piece.CapturedMesh, OutError);
						if (!bLoadedFallbackMesh)
							return false;
					}
					else
					{
						SetError(OutError, "Piece must provide Solid, CapturedMesh, or SourceMeshPath");
						return false;
					}

					if (bLoadedFallbackMesh)
					{
						const FMeshCutSolidInitResult Init = CreateMeshCutSolidFromClosedMesh(Piece.CapturedMesh);
						if (!Init.IsValid())
						{
							SetError(OutError, Init.ErrorMessage.empty()
								? "Fallback piece mesh must be a valid closed mesh"
								: Init.ErrorMessage);
							return false;
						}
						Piece.CapturedSolid = Init.Solid;
					}
				}
			}
		}

		if (auto ActorsField = Root.TryEnterField("CapturedActors", false))
		{
			int32 ActorCount = 0;
			FStructuredArchive::FArray ActorsArr = ActorsField.GetValue().EnterArray(ActorCount);
			if (ActorCount < 0)
			{
				SetError(OutError, "Invalid CapturedActors array length in .kphoto");
				return false;
			}
			Loaded.CapturedActors.Reserve(ActorCount);
			for (int32 i = 0; i < ActorCount; ++i)
			{
				FPhotoCapturedActor& Actor = Loaded.CapturedActors.Emplace_GetRef();
				if (!SerializeCapturedActor(ActorsArr.EnterElement().EnterRecord(), Actor, false, OutError,
					Loaded.Version == 2 ? &Formatter : nullptr))
					return false;
			}
		}

		if (Reader.IsError())
		{
			SetError(OutError, "Failed reading .kphoto JSON fields");
			return false;
		}

		Ar.Close();
		OutAsset = std::move(Loaded);
		return true;
	}
	catch (const std::exception& Ex)
	{
		SetError(OutError, Ex.what());
		return false;
	}
	catch (...)
	{
		SetError(OutError, "Unexpected exception while parsing .kphoto");
		return false;
	}
}

bool SaveToFile(const FPhotoAssetData& Asset, const FString& AssetPath, FString* OutError)
{
	const fs::path DiskPath = ResolveDiskPath(AssetPath);
	if (DiskPath.empty())
	{
		SetError(OutError, "Empty asset path");
		return false;
	}

	const TArray<uint16>& Depth = Asset.FrozenLight.BakedShadowDepth;
	fs::path ShadowFileName;
	if (Asset.FrozenLight.bEnabled && FFrozenPhotoLightData::GetShadowMapSize(Depth.Num()))
		ShadowFileName = MakeFrozenShadowFileName(DiskPath, Depth);

	TArray<uint8> Bytes;
	if (!SerializePhotoAssetBytes(Asset, Bytes, OutError, FPaths::ToUtf8(ShadowFileName)))
		return false;

	std::error_code Ec;
	if (!DiskPath.parent_path().empty())
	{
		fs::create_directories(DiskPath.parent_path(), Ec);
		if (Ec)
		{
			SetError(OutError, "Failed to create directory for .kphoto");
			return false;
		}
	}

	const std::streamsize ShadowByteCount = Depth.Num() * sizeof(uint16);
	if (!ShadowFileName.empty() &&
		!WritePhotoFileAtomically(DiskPath.parent_path() / ShadowFileName, Depth.GetData(), ShadowByteCount))
	{
		SetError(OutError, "Failed to write frozen shadow depth file: " + FPaths::ToUtf8(ShadowFileName));
		return false;
	}

	if (!WritePhotoFileAtomically(DiskPath, Bytes.GetData(), Bytes.Num()))
	{
		SetError(OutError, "Failed to commit .kphoto file");
		return false;
	}
	return true;
}

bool LoadFromFile(const FString& AssetPath, FPhotoAssetData& OutAsset, FString* OutError,
	const FMeshSourceResolver& MeshResolver)
{
	TArray<uint8> Bytes;
	if (!ReadFileBytes(AssetPath, Bytes, OutError))
		return false;
	return LoadFromBytes(Bytes, OutAsset, AssetPath, OutError, MeshResolver);
}

bool ReadMetadataFromFile(const FString& AssetPath, FPhotoAssetMetadata& OutMetadata, FString* OutError)
{
	TArray<uint8> Bytes;
	if (!ReadFileBytes(AssetPath, Bytes, OutError))
		return false;

	try
	{
		FMemoryReader Reader(Bytes, true);
		FJsonArchiveInputFormatter Formatter(Reader);
		if (Reader.IsError())
		{
			SetError(OutError, "Invalid JSON syntax in .kphoto data");
			return false;
		}

		FStructuredArchive Ar(Formatter);
		FStructuredArchive::FRecord Root = Ar.Open().EnterRecord();

		FPhotoAssetMetadata Loaded;
		Loaded.Version = 0;
		Root << SA_VALUE("Version", Loaded.Version);
		if (Loaded.Version < 1 || Loaded.Version > FPhotoAssetData::CurrentVersion)
		{
			SetError(OutError, "Unsupported .kphoto version");
			return false;
		}

		if (auto AspectSlot = Root.TryEnterField("Aspect", false))
			AspectSlot.GetValue() << Loaded.Aspect;
		if (!std::isfinite(Loaded.Aspect) || Loaded.Aspect <= 0.0f)
		{
			SetError(OutError, "Invalid Aspect in .kphoto");
			return false;
		}

		if (auto BgFlagSlot = Root.TryEnterField("bIncludeBackdrop", false))
			BgFlagSlot.GetValue() << Loaded.bIncludeBackdrop;

		if (auto ThumbSlot = Root.TryEnterField("ThumbnailPath", false))
		{
			ThumbSlot.GetValue() << Loaded.ThumbnailPath;
			Loaded.ThumbnailPath = NormalizeAssetPath(Loaded.ThumbnailPath);
		}
		if (Loaded.ThumbnailPath.empty())
			Loaded.ThumbnailPath = DeriveThumbnailPath(AssetPath);

		if (auto BgTexSlot = Root.TryEnterField("BackdropTexturePath", false))
		{
			BgTexSlot.GetValue() << Loaded.BackdropTexturePath;
			Loaded.BackdropTexturePath = NormalizeAssetPath(Loaded.BackdropTexturePath);
		}
		if (Loaded.bIncludeBackdrop && Loaded.BackdropTexturePath.empty())
			Loaded.BackdropTexturePath = DeriveBackdropTexturePath(AssetPath);

		if (Reader.IsError())
		{
			SetError(OutError, "Failed reading .kphoto metadata fields");
			return false;
		}

		Ar.Close();
		OutMetadata = std::move(Loaded);
		return true;
	}
	catch (const std::exception& Ex)
	{
		SetError(OutError, Ex.what());
		return false;
	}
	catch (...)
	{
		SetError(OutError, "Unexpected exception while reading .kphoto metadata");
		return false;
	}
}
}
