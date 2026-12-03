#include "EnginePCH.h"
#include "LandscapeFileFormatPng.h"
#include "LandscapeDataAccess.h"
#include "Core/Misc/Paths.h"

#include "stb_image.h"

#include <cstring>
#include <fstream>
#include <limits>
#include <memory>
#include <utility>

namespace LandscapeFileFormatPng
{
	bool Import(const FString& Filename, FLandscapeHeightfieldData& OutHeightfield)
	{
		std::ifstream File(FPaths::FromUtf8(Filename), std::ios::binary | std::ios::ate);
		if (!File)
		{
			KRS_LOG(Error, "[Landscape] Could not open heightmap: {}", Filename);
			return false;
		}

		// Bound compressed input as well as decoded samples before allocation.
		constexpr uint8 PngSignature[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
		constexpr int32 MaxCount = (std::numeric_limits<int32>::max)();
		const std::streamoff FileSize = File.tellg();
		if (FileSize < static_cast<std::streamoff>(sizeof(PngSignature)) || FileSize > 64 * 1024 * 1024)
		{
			KRS_LOG(Error, "[Landscape] Invalid heightmap file size: {}", Filename);
			return false;
		}

		TArray<uint8> FileBytes;
		FileBytes.SetNum(static_cast<int32>(FileSize));
		File.seekg(0, std::ios::beg);
		if (!File.read(reinterpret_cast<char*>(FileBytes.GetData()), static_cast<std::streamsize>(FileSize)))
		{
			KRS_LOG(Error, "[Landscape] Could not read heightmap: {}", Filename);
			return false;
		}

		// stb의 16비트 로드 함수는 8비트도 uint16으로 확장하므로 디코딩 전에 원본 비트 깊이 확인
		if (std::memcmp(FileBytes.GetData(), PngSignature, sizeof(PngSignature)) != 0 ||
		    !stbi_is_16_bit_from_memory(FileBytes.GetData(), FileBytes.Num()))
		{
			KRS_LOG(Error, "[Landscape] Expected a 16-bit PNG heightmap: {}", Filename);
			return false;
		}

		// 채널 변환 없이 디코딩하여 원본 채널 수 확인
		// 성공·실패 분기 모두 stb 버퍼를 해제할 수 있도록 소유권 보관
		int32 Width = 0;
		int32 Height = 0;
		int32 Channels = 0;
		if (!stbi_info_from_memory(FileBytes.GetData(), FileBytes.Num(), &Width, &Height, &Channels) ||
		    Width < 2 || Height < 2 || int64(Width) * Height > 4 * 1024 * 1024 || Channels != 1)
		{
			KRS_LOG(Error, "[Landscape] Expected single-channel PNG with at most 4194304 samples: {}", Filename);
			return false;
		}
		const std::unique_ptr<stbi_us, decltype(&stbi_image_free)> Pixels(
		    stbi_load_16_from_memory(FileBytes.GetData(), FileBytes.Num(), &Width, &Height, &Channels, 0),
		    &stbi_image_free);
		if (!Pixels || Channels != 1)
		{
			KRS_LOG(Error, "[Landscape] Could not decode a single-channel heightmap: {}", Filename);
			return false;
		}

		// 최소 한 셀을 만들 수 있는 크기와 TArray의 int32 인덱스 범위 확인
		const int64 SampleCount = static_cast<int64>(Width) * Height;
		if (Width < 2 || Height < 2 || SampleCount > MaxCount)
		{
			KRS_LOG(Error, "[Landscape] Invalid heightmap resolution {}x{}: {}", Width, Height, Filename);
			return false;
		}

		// 기존 높이 조회가 쓰는 Y * SizeX + X 순서로 원본 uint16 값을 복사
		// 높이 기준값 변환과 월드 스케일 적용 전에 원본 값과 행 순서 보존
		FLandscapeHeightfieldData Heightfield;
		Heightfield.SizeX = Width;
		Heightfield.SizeY = Height;
		Heightfield.Heights.SetNum(static_cast<int32>(SampleCount));
		std::memcpy(Heightfield.Heights.GetData(), Pixels.get(), static_cast<size_t>(SampleCount) * sizeof(uint16));

		// 검사를 모두 통과한 격자로 출력 데이터 갱신
		OutHeightfield = std::move(Heightfield);
		return true;
	}
}