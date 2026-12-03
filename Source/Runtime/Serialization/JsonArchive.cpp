#include "EnginePCH.h"
#include "Core/Misc/Paths.h"
#include "JsonArchive.h"

#include "Engine/World.h"
#include "Engine/Level.h"
#include "Components/PrimitiveComponent.h"
#include "GameFramework/Actor.h"
#include "UObject/UObjectHash.h"
#include "UObject/UObjectIterator.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/Actor/StaticMeshActor.h"
#include "TypeSerializer.h"
#include "Asset/AssetManager.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Navigation/NavigationSystem.h"
#include <limits>

#include "Serialization/MemoryWriter.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/StructuredArchive.h"
#include "Serialization/StructuredArchiveSlots.h"
#include "Serialization/Formatter/JsonArchiveOutputFormatter.h"
#include "Serialization/Formatter/JsonArchiveInputFormatter.h"

namespace
{
	// 씬 파일 형식 버전. 버전 5의 길이와 위치는 cm 단위다.
	constexpr int32 SceneVersion = 5;
	// 1: 단일 타일. 2: 에이전트별 타일 배열.
	constexpr int32 LegacyNavigationDataVersion = 1;
	constexpr int32 NavigationDataVersion = 2;

	FString EncodeNavigationTile(const TArray<uint8>& Data)
	{
		constexpr char Digits[] = "0123456789abcdef";
		FString Hex(static_cast<size_t>(Data.Num()) * 2, '0');
		for (int32 Index = 0; Index < Data.Num(); ++Index)
		{
			const uint8 Byte = Data[Index];
			const size_t Offset = static_cast<size_t>(Index) * 2;
			Hex[Offset] = Digits[Byte >> 4];
			Hex[Offset + 1] = Digits[Byte & 0xf];
		}
		return Hex;
	}

	bool DecodeNavigationTile(const FString& Hex, TArray<uint8>& OutData)
	{
		const size_t Count = Hex.size() / 2;
		if (Count == 0 || Hex.size() % 2 != 0 || Count > std::numeric_limits<int32>::max())
			return false;

		const auto DigitValue = [](char Char) -> int
		{
			if (Char >= '0' && Char <= '9')
				return Char - '0';
			if (Char >= 'a' && Char <= 'f')
				return Char - 'a' + 10;
			return -1;
		};
		OutData.SetNum(static_cast<int32>(Count));
		for (size_t Index = 0; Index < Count; ++Index)
		{
			const int High = DigitValue(Hex[Index * 2]);
			const int Low = DigitValue(Hex[Index * 2 + 1]);
			if (High < 0 || Low < 0)
				return false;
			OutData[static_cast<int32>(Index)] = static_cast<uint8>((High << 4) | Low);
		}
		return true;
	}
}

bool FJsonArchive::SaveWorldToBytes(UWorld* World, TArray<uint8>& OutBytes)
{
	if (!World)
		return false;

	FMemoryWriter Writer(OutBytes);
	Writer.SetIsPersistent(true); // 파일에는 Transient를 쓰지 않는다
	{
		// 선언 순서 = 소멸 역순: Ar(Close) → Formatter(dump → Writer)
		FJsonArchiveOutputFormatter Formatter(Writer);
		FStructuredArchive Ar(Formatter);

		FStructuredArchive::FRecord Root = Ar.Open().EnterRecord();
		int32 Version = SceneVersion;
		Root << SA_VALUE("Version", Version);
		World->Serialize(Root.EnterRecord("World"));

		const UNavigationSystemV1* Navigation = World->GetNavigationSystem();
		if (Navigation && Navigation->IsNavigationBuilt())
		{
			auto Entry = Root.EnterRecord("NavigationData");
			int32 DataVersion = NavigationDataVersion;
			Entry << SA_VALUE("Version", DataVersion);
			int32 Count = Navigation->GetAgentCount();
			auto Agents = Entry.EnterArray("Agents", Count);
			for (int32 Index = 0; Index < Count; ++Index)
			{
				FNavAgentProperties Agent = *Navigation->GetAgent(Index);
				FString Tile = EncodeNavigationTile(Navigation->GetBuiltTileData(Index));
				Agents.EnterElement().EnterRecord()
					<< SA_VALUE("Radius", Agent.Radius)
					<< SA_VALUE("Height", Agent.Height)
					<< SA_VALUE("MaxStepHeight", Agent.MaxStepHeight)
					<< SA_VALUE("MaxSlope", Agent.MaxSlope)
					<< SA_VALUE("QueryExtentHorizontal", Agent.QueryExtentHorizontal)
					<< SA_VALUE("QueryExtentVertical", Agent.QueryExtentVertical)
					<< SA_VALUE("Tile", Tile);
			}
		}

		Ar.Close();
	}

	return !Writer.IsError();
}

bool FJsonArchive::LoadWorldFromBytes(UWorld* World, const TArray<uint8>& Bytes)
{
	if (!World)
		return false;

	FMemoryReader Reader(Bytes, true);
	FJsonArchiveInputFormatter Formatter(Reader);
	if (Reader.IsError())
	{
		KRS_LOG(Error, "Load: invalid scene data");
		return false;
	}

	FStructuredArchive Ar(Formatter);
	FStructuredArchive::FRecord Root = Ar.Open().EnterRecord();

	int32 Version = 0;
	Root << SA_VALUE("Version", Version);
	if (Version != SceneVersion)
	{
		KRS_LOG(Error, "Load: scene version {} is not supported (expected {})", Version, SceneVersion);
		return false;
	}

	World->ClearWorld();
	World->Serialize(Root.EnterRecord("World"));
	if (auto Slot = Root.TryEnterField("NavigationData", false))
	{
		auto Entry = Slot.GetValue().EnterRecord();
		int32 DataVersion = 0;
		Entry << SA_VALUE("Version", DataVersion);

		UNavigationSystemV1* Navigation = World->GetNavigationSystem();
		bool bLoaded = false;
		if (Navigation && DataVersion == LegacyNavigationDataVersion)
		{
			FString Tile;
			Entry << SA_VALUE("Tile", Tile);
			TArray<uint8> Data;
			bLoaded = DecodeNavigationTile(Tile, Data) && Navigation->RestoreBuiltTileData(std::move(Data));
		}
		else if (Navigation && DataVersion == NavigationDataVersion)
		{
			int32 Count = 0;
			auto AgentArray = Entry.EnterArray("Agents", Count);
			TArray<FNavAgentProperties> Agents;
			TArray<TArray<uint8>> Tiles;
			bLoaded = Count > 0;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				FNavAgentProperties Agent;
				FString Tile;
				auto AgentRecord = AgentArray.EnterElement().EnterRecord();
				AgentRecord
					<< SA_VALUE("Radius", Agent.Radius)
					<< SA_VALUE("Height", Agent.Height)
					<< SA_VALUE("MaxStepHeight", Agent.MaxStepHeight)
					<< SA_VALUE("MaxSlope", Agent.MaxSlope)
					<< SA_VALUE("Tile", Tile);
				// 질의 범위가 없는 데이터는 기본값을 쓴다.
				if (auto Field = AgentRecord.TryEnterField("QueryExtentHorizontal", false))
					Field.GetValue() << Agent.QueryExtentHorizontal;
				if (auto Field = AgentRecord.TryEnterField("QueryExtentVertical", false))
					Field.GetValue() << Agent.QueryExtentVertical;
				TArray<uint8> Data;
				bLoaded = bLoaded && DecodeNavigationTile(Tile, Data);
				Agents.Add(Agent);
				Tiles.Add(std::move(Data));
			}
			bLoaded = bLoaded && Navigation->RestoreBuiltTileData(Agents, std::move(Tiles));
		}
		if (!bLoaded)
		{
			KRS_LOG(Warning, "[NavMesh] Scene navigation data could not be loaded. Rebuild navigation and save the scene.");
		}
	}
	Ar.Close();

	// WorldSettings가 없는 예전 씬을 위해, 저장된 액터를 모두 읽은 뒤 확인한다.
	// TODO: 어느 시점에서 지울 것
	World->EnsureWorldSettings();

	World->GetScene().BuildBVH();
	return !Reader.IsError();
}

bool FJsonArchive::SaveWorld(UWorld* World, const FString& Path)
{
	if (!World)
		return false;
	for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
		if (It->GetWorld() == World && It->GetStaticMesh() && !It->GetStaticMesh()->SaveBodySetup())
		{
			KRS_LOG(Error, "[Physics] Failed to save mesh collision asset.");
			return false;
		}
	TArray<uint8> Bytes;
	if (!SaveWorldToBytes(World, Bytes))
		return false;

	std::ofstream File(FPaths::FromUtf8(FPaths::ResolveContentPath(Path)), std::ios::binary);
	if (!File.is_open())
		return false;
	File.write(reinterpret_cast<const char*>(Bytes.GetData()), Bytes.Num());
	return !File.fail();
}

bool FJsonArchive::LoadWorld(UWorld* World, const FString& Path)
{
	const std::filesystem::path FilePath = FPaths::FromUtf8(FPaths::ResolveContentPath(Path));

	std::error_code Ec;
	if (!std::filesystem::is_regular_file(FilePath, Ec))
	{
		KRS_LOG(Warning, "Load: scene file not found: {}", FPaths::ToUtf8(FilePath));
		return false;
	}

	const auto FileSize = std::filesystem::file_size(FilePath, Ec);
	if (Ec)
	{
		KRS_LOG(Error, "Load: cannot get scene file size: {} ({})", FPaths::ToUtf8(FilePath), Ec.message());
		return false;
	}
	if (FileSize > std::numeric_limits<int32>::max())
	{
		KRS_LOG(Error, "Load: scene file is too large: {}", FPaths::ToUtf8(FilePath));
		return false;
	}

	std::ifstream File(FilePath, std::ios::binary);
	if (!File.is_open())
	{
		KRS_LOG(Error, "Load: cannot open scene file: {}", FPaths::ToUtf8(FilePath));
		return false;
	}

	TArray<uint8> Bytes;
	Bytes.SetNum(static_cast<int32>(FileSize));
	File.read(reinterpret_cast<char*>(Bytes.GetData()), Bytes.Num());
	if (File.fail())
	{
		KRS_LOG(Error, "Load: cannot read scene file: {}", FPaths::ToUtf8(FilePath));
		return false;
	}

	return LoadWorldFromBytes(World, Bytes);
}
