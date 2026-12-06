#include "EnginePCH.h"
#include "Engine/PhotoCapture.h"

#include "Core/Misc/Paths.h"
#include "Render/RenderDevice.h"
#include "Render/Texture2D.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <thread>
#include <vector>

namespace
{
	namespace fs = std::filesystem;
	using Microsoft::WRL::ComPtr;

	// 32bpp BGRA 픽셀을 PNG로 쓴다. 쓰는 도중 끊겨도 깨진 파일이 남지 않게 임시 파일에 쓰고 이름을 바꾼다
	bool WritePNG(const fs::path& Path, uint32 Width, uint32 Height, const std::vector<uint8>& Pixels)
	{
		std::error_code Ec;
		fs::create_directories(Path.parent_path(), Ec);
		if (Ec) return false;

		const fs::path Temp = Path.wstring() + L".tmp";
		const HRESULT ComResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		if (FAILED(ComResult) && ComResult != RPC_E_CHANGED_MODE) return false;

		const uint32 Stride = Width * 4;
		const bool bEncoded = [&]()
		{
			ComPtr<IWICImagingFactory> Factory;
			ComPtr<IWICStream> Stream;
			ComPtr<IWICBitmapEncoder> Encoder;
			ComPtr<IWICBitmapFrameEncode> Frame;
			WICPixelFormatGUID Format = GUID_WICPixelFormat32bppBGRA;
			return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Factory))) &&
				SUCCEEDED(Factory->CreateStream(&Stream)) &&
				SUCCEEDED(Stream->InitializeFromFilename(Temp.c_str(), GENERIC_WRITE)) &&
				SUCCEEDED(Factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &Encoder)) &&
				SUCCEEDED(Encoder->Initialize(Stream.Get(), WICBitmapEncoderNoCache)) &&
				SUCCEEDED(Encoder->CreateNewFrame(&Frame, nullptr)) &&
				SUCCEEDED(Frame->Initialize(nullptr)) &&
				SUCCEEDED(Frame->SetSize(Width, Height)) &&
				SUCCEEDED(Frame->SetPixelFormat(&Format)) && IsEqualGUID(Format, GUID_WICPixelFormat32bppBGRA) &&
				SUCCEEDED(Frame->WritePixels(Height, Stride, Stride * Height, const_cast<uint8*>(Pixels.data()))) &&
				SUCCEEDED(Frame->Commit()) && SUCCEEDED(Encoder->Commit());
		}();
		if (SUCCEEDED(ComResult)) CoUninitialize();

		if (!bEncoded)
		{
			fs::remove(Temp, Ec);
			return false;
		}
		fs::rename(Temp, Path, Ec);
		return !Ec;
	}

	bool ReadbackTextureRegion(FTexture2D* Source, const FPhotoFrame& Frame, std::vector<uint8>& OutPixels,
		bool bConvertToBgra, bool bForceOpaqueAlpha, bool bGrayscale = false)
	{
		if (!Source || !Source->GetRawPtr() || Source->GetFormat() != DXGI_FORMAT_R8G8B8A8_UNORM)
			return false;
		const uint32 TexW = Source->GetWidth();
		const uint32 TexH = Source->GetHeight();
		if (!Frame.Width || !Frame.Height || Frame.X > TexW || Frame.Y > TexH ||
			Frame.Width > TexW - Frame.X || Frame.Height > TexH - Frame.Y)
		{
			return false;
		}

		FRenderDevice* RenderDevice = FRenderDevice::Get();
		if (!RenderDevice)
			return false;
		ID3D11Device* Device = RenderDevice->GetDevice();
		ID3D11DeviceContext* Context = RenderDevice->GetContext();
		if (!Device || !Context)
			return false;

		D3D11_TEXTURE2D_DESC Desc{};
		Desc.Width = Frame.Width;
		Desc.Height = Frame.Height;
		Desc.MipLevels = Desc.ArraySize = 1;
		Desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		Desc.SampleDesc.Count = 1;
		Desc.Usage = D3D11_USAGE_STAGING;
		Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ComPtr<ID3D11Texture2D> Staging;
		if (FAILED(Device->CreateTexture2D(&Desc, nullptr, &Staging)))
			return false;

		// 자르기는 GPU 복사에서 끝낸다. 화면 전체를 CPU로 가져올 필요가 없다
		const D3D11_BOX Box{ Frame.X, Frame.Y, 0, Frame.X + Frame.Width, Frame.Y + Frame.Height, 1 };
		Context->CopySubresourceRegion(Staging.Get(), 0, 0, 0, 0, Source->GetRawPtr(), 0, &Box);

		D3D11_MAPPED_SUBRESOURCE Mapped{};
		if (FAILED(Context->Map(Staging.Get(), 0, D3D11_MAP_READ, 0, &Mapped)))
			return false;

		const uint32 Stride = Frame.Width * 4;
		OutPixels.resize(static_cast<size_t>(Stride) * Frame.Height);
		for (uint32 Y = 0; Y < Frame.Height; ++Y)
		{
			uint8* Row = OutPixels.data() + static_cast<size_t>(Y) * Stride;
			memcpy(Row, static_cast<const uint8*>(Mapped.pData) + static_cast<size_t>(Y) * Mapped.RowPitch, Stride);
			for (uint32 X = 0; X < Frame.Width; ++X)
			{
				uint8* Pixel = Row + X * 4;
				if (bGrayscale)
				{
					const uint8 Gray = (54u * Pixel[0] + 183u * Pixel[1] + 19u * Pixel[2] + 128u) / 256u;
					Pixel[0] = Pixel[1] = Pixel[2] = Gray;
				}
				if (bConvertToBgra)
					std::swap(Pixel[0], Pixel[2]);
				if (bForceOpaqueAlpha)
					Pixel[3] = 255;
			}
		}
		Context->Unmap(Staging.Get(), 0);
		return true;
	}

	fs::path MakePhotoPath()
	{
		const auto Now = std::chrono::system_clock::now();
		const std::time_t Time = std::chrono::system_clock::to_time_t(Now);
		const auto Millis = std::chrono::duration_cast<std::chrono::milliseconds>(Now.time_since_epoch()).count() % 1000;
		std::tm Local{};
		localtime_s(&Local, &Time);

		char Name[64];
		std::snprintf(Name, sizeof(Name), "Photo_%04d%02d%02d_%02d%02d%02d_%03d.png",
			Local.tm_year + 1900, Local.tm_mon + 1, Local.tm_mday,
			Local.tm_hour, Local.tm_min, Local.tm_sec, static_cast<int>(Millis));
		return FPaths::ProjectSavedDir() / L"Photos" / Name;
	}
}

FPhotoFrame FPhotoFrame::Centered(uint32 ScreenWidth, uint32 ScreenHeight, float HeightFraction, float Aspect)
{
	uint32 Height = std::min(ScreenHeight, static_cast<uint32>(ScreenHeight * HeightFraction + 0.5f));
	uint32 Width = static_cast<uint32>(Height * Aspect + 0.5f);
	if (Width > ScreenWidth)
	{
		Width = ScreenWidth;
		Height = std::min(Height, static_cast<uint32>(Width / Aspect + 0.5f));
	}
	return { (ScreenWidth - Width) / 2, (ScreenHeight - Height) / 2, Width, Height };
}

void FPhotoCapture::Request(float FrameHeightFraction, float FrameAspect)
{
	Request(FrameHeightFraction, FrameAspect, {});
}

void FPhotoCapture::Request(float FrameHeightFraction, float FrameAspect, FOnPhotoReady OnReady)
{
	bPending = true;
	PendingFrameHeight = FrameHeightFraction;
	PendingFrameAspect = FrameAspect;
	OnPhotoReady = std::move(OnReady);
}

UTexture2D* FPhotoCapture::CreateCroppedTexture(FTexture2D* Source, const FPhotoFrame& Frame, bool bGrayscale)
{
	std::vector<uint8> Pixels;
	if (!ReadbackTextureRegion(Source, Frame, Pixels, false, true, bGrayscale))
		return nullptr;

	FRenderDevice* RenderDevice = FRenderDevice::Get();
	ID3D11Device* Device = RenderDevice ? RenderDevice->GetDevice() : nullptr;
	if (!Device)
		return nullptr;

	const uint32 Stride = Frame.Width * 4;
	D3D11_TEXTURE2D_DESC Desc{};
	Desc.Width = Frame.Width;
	Desc.Height = Frame.Height;
	Desc.MipLevels = Desc.ArraySize = 1;
	Desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	Desc.SampleDesc.Count = 1;
	Desc.Usage = D3D11_USAGE_IMMUTABLE;
	Desc.CPUAccessFlags = 0;
	Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	auto Resource = std::make_unique<FTexture2D>(Device, Desc, Pixels.data(), Stride);
	if (!Resource->GetSRV())
		return nullptr;

	auto* Texture = NewObject<UTexture2D>();
	Texture->SetResource(std::move(Resource));
	return Texture;
}

void FPhotoCapture::ExecutePending(FTexture2D* FinalColor, const FSceneView& View)
{
	ExecutePending(FinalColor, View, false);
}

void FPhotoCapture::ExecutePending(FTexture2D* FinalColor, const FSceneView& View, bool bGrayscale)
{
	if (!bPending) return;
	bPending = false;
	FOnPhotoReady OnReady = std::move(OnPhotoReady);
	const auto Fail = [&] { if (OnReady) OnReady(nullptr, View, {}); };
	if (!FinalColor || !FinalColor->GetRawPtr() || FinalColor->GetFormat() != DXGI_FORMAT_R8G8B8A8_UNORM)
		return Fail();

	const FPhotoFrame Frame = FPhotoFrame::Centered(FinalColor->GetWidth(), FinalColor->GetHeight(),
		PendingFrameHeight, PendingFrameAspect);

	if (OnReady)
	{
		UTexture2D* Texture = CreateCroppedTexture(FinalColor, Frame, bGrayscale);
		if (!Texture)
			return Fail();
		OnReady(Texture, View, Frame);
		return;
	}

	std::vector<uint8> Pixels;
	// The preview uses RGBA. WIC needs BGRA for the original file capture.
	if (!ReadbackTextureRegion(FinalColor, Frame, Pixels, true, true, bGrayscale))
		return Fail();

	// PNG 압축은 수십 ms가 걸려서, 게임이 멈추지 않게 다른 스레드에서 쓴다
	std::thread([Pixels = std::move(Pixels), CropW = Frame.Width, CropH = Frame.Height, Path = MakePhotoPath()]()
		{
			if (WritePNG(Path, CropW, CropH, Pixels))
				SavedCount.fetch_add(1);
		}).detach();
}

bool FPhotoCapture::SaveTextureToPNG(FTexture2D* FinalColor, const std::filesystem::path& OutPath)
{
	if (!FinalColor || !FinalColor->GetRawPtr() || FinalColor->GetFormat() != DXGI_FORMAT_R8G8B8A8_UNORM)
		return false;

	const uint32 W = FinalColor->GetWidth();
	const uint32 H = FinalColor->GetHeight();
	if (W == 0 || H == 0)
		return false;

	ID3D11Device* Device = FRenderDevice::Get()->GetDevice();
	ID3D11DeviceContext* Context = FRenderDevice::Get()->GetContext();
	if (!Device || !Context)
		return false;

	D3D11_TEXTURE2D_DESC Desc{};
	Desc.Width = W;
	Desc.Height = H;
	Desc.MipLevels = Desc.ArraySize = 1;
	Desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	Desc.SampleDesc.Count = 1;
	Desc.Usage = D3D11_USAGE_STAGING;
	Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ComPtr<ID3D11Texture2D> Staging;
	if (FAILED(Device->CreateTexture2D(&Desc, nullptr, &Staging)))
		return false;

	Context->CopyResource(Staging.Get(), FinalColor->GetRawPtr());
	D3D11_MAPPED_SUBRESOURCE Mapped{};
	if (FAILED(Context->Map(Staging.Get(), 0, D3D11_MAP_READ, 0, &Mapped)))
		return false;

	const uint32 Stride = W * 4;
	std::vector<uint8> Pixels(static_cast<size_t>(Stride) * H);
	for (uint32 Y = 0; Y < H; ++Y)
	{
		uint8* Row = Pixels.data() + static_cast<size_t>(Y) * Stride;
		memcpy(Row, static_cast<const uint8*>(Mapped.pData) + static_cast<size_t>(Y) * Mapped.RowPitch, Stride);
		for (uint32 X = 0; X < W; ++X)
		{
			std::swap(Row[X * 4], Row[X * 4 + 2]);
			Row[X * 4 + 3] = 255;
		}
	}
	Context->Unmap(Staging.Get(), 0);
	return WritePNG(OutPath, W, H, Pixels);
}

bool FPhotoCapture::SaveRgbaPixelsToPng(const std::filesystem::path& Path, uint32 Width, uint32 Height,
	const uint8* RgbaPixels, uint32 RowPitch, bool bForceOpaqueAlpha)
{
	if (Path.empty() || Width == 0 || Height == 0 || !RgbaPixels)
		return false;

	const uint32 Stride = Width * 4;
	const uint32 SrcPitch = RowPitch != 0 ? RowPitch : Stride;
	if (SrcPitch < Stride)
		return false;

	std::vector<uint8> BgraPixels(static_cast<size_t>(Stride) * Height);
	for (uint32 Y = 0; Y < Height; ++Y)
	{
		const uint8* SrcRow = RgbaPixels + static_cast<size_t>(Y) * SrcPitch;
		uint8* DstRow = BgraPixels.data() + static_cast<size_t>(Y) * Stride;
		for (uint32 X = 0; X < Width; ++X)
		{
			const size_t Offset = static_cast<size_t>(X) * 4;
			DstRow[Offset + 0] = SrcRow[Offset + 2];
			DstRow[Offset + 1] = SrcRow[Offset + 1];
			DstRow[Offset + 2] = SrcRow[Offset + 0];
			DstRow[Offset + 3] = bForceOpaqueAlpha ? 255 : SrcRow[Offset + 3];
		}
	}
	return WritePNG(Path, Width, Height, BgraPixels);
}

bool FPhotoCapture::SaveTextureToPng(FTexture2D* Texture, const std::filesystem::path& Path, const FPhotoFrame* CropFrame, bool bGrayscale)
{
	if (!Texture || Path.empty())
		return false;

	const FPhotoFrame Region = CropFrame ? *CropFrame : FPhotoFrame{ 0, 0, Texture->GetWidth(), Texture->GetHeight() };
	std::vector<uint8> BgraPixels;
	if (!ReadbackTextureRegion(Texture, Region, BgraPixels, true, true, bGrayscale))
		return false;
	return WritePNG(Path, Region.Width, Region.Height, BgraPixels);
}

bool FPhotoCapture::SaveTextureToPng(UTexture2D* Texture, const std::filesystem::path& Path)
{
	return SaveTextureToPng(Texture ? Texture->GetResource() : nullptr, Path, nullptr);
}
