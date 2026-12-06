#pragma once

#include <cstdint>

enum class EShaderType
{
	Vertex,
	Pixel,
	Compute,
};

enum class ELightingModel
{
	Gouraud,
	Lambert,
	Phong,
	Unlit // 조명과 그림자 없이 Base Color만 출력한다
};

enum class EMaterialRenderStyle : uint8_t
{
	Default = 0,
	Grayscale = 1,
	Painterly = 2,
	Sketch = 3,
	PixelArt = 4,
	FilmSlice = 5 // 가로 띠로 잘린 필름이 흐르는 모양. 스키닝 메시에도 적용된다 (사진 필터 순환에는 넣지 않는다)
};

enum class ELightCullingMode
{
	Off = 0,
	Tiled = 1
};

enum class EPcfMode : uint32_t
{
	Off = 0,
	Sample8 = 1,
	Sample16 = 2,
	Sample32 = 3,
	PCSS = 4
};
