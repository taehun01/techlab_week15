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
	const uint32 Height = std::min(ScreenHeight, static_cast<uint32>(ScreenHeight * HeightFraction + 0.5f));
	const uint32 Width = std::min(ScreenWidth, static_cast<uint32>(Height * Aspect + 0.5f));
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

void FPhotoCapture::ExecutePending(FTexture2D* FinalColor, const FSceneView& View)
{
	if (!bPending) return;
	bPending = false;
	FOnPhotoReady OnReady = std::move(OnPhotoReady);
	const auto Fail = [&] { if (OnReady) OnReady(nullptr, View, {}); };
	if (!FinalColor || !FinalColor->GetRawPtr() || FinalColor->GetFormat() != DXGI_FORMAT_R8G8B8A8_UNORM)
		return Fail();

	const FPhotoFrame Frame = FPhotoFrame::Centered(FinalColor->GetWidth(), FinalColor->GetHeight(),
		PendingFrameHeight, PendingFrameAspect);
	const auto [CropX, CropY, CropW, CropH] = Frame;
	if (!CropW || !CropH) return Fail();

	ID3D11Device* Device = FRenderDevice::Get()->GetDevice();
	ID3D11DeviceContext* Context = FRenderDevice::Get()->GetContext();

	D3D11_TEXTURE2D_DESC Desc{};
	Desc.Width = CropW;
	Desc.Height = CropH;
	Desc.MipLevels = Desc.ArraySize = 1;
	Desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	Desc.SampleDesc.Count = 1;
	Desc.Usage = D3D11_USAGE_STAGING;
	Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ComPtr<ID3D11Texture2D> Staging;
	if (FAILED(Device->CreateTexture2D(&Desc, nullptr, &Staging))) return Fail();

	// 자르기는 GPU 복사에서 끝낸다. 화면 전체를 CPU로 가져올 필요가 없다
	const D3D11_BOX Box{ CropX, CropY, 0, CropX + CropW, CropY + CropH, 1 };
	Context->CopySubresourceRegion(Staging.Get(), 0, 0, 0, 0, FinalColor->GetRawPtr(), 0, &Box);

	// 셔터 한 번에 한 번만 기다리므로 여기서는 GPU를 기다려도 된다
	D3D11_MAPPED_SUBRESOURCE Mapped{};
	if (FAILED(Context->Map(Staging.Get(), 0, D3D11_MAP_READ, 0, &Mapped))) return Fail();

	const uint32 Stride = CropW * 4;
	std::vector<uint8> Pixels(static_cast<size_t>(Stride) * CropH);
	for (uint32 Y = 0; Y < CropH; ++Y)
	{
		uint8* Row = Pixels.data() + static_cast<size_t>(Y) * Stride;
		memcpy(Row, static_cast<const uint8*>(Mapped.pData) + static_cast<size_t>(Y) * Mapped.RowPitch, Stride);
		// The preview uses RGBA. WIC needs BGRA for the original file capture.
		for (uint32 X = 0; X < CropW; ++X)
		{
			if (!OnReady)
				std::swap(Row[X * 4], Row[X * 4 + 2]);
			Row[X * 4 + 3] = 255;
		}
	}
	Context->Unmap(Staging.Get(), 0);

	if (OnReady)
	{
		Desc.Usage = D3D11_USAGE_IMMUTABLE;
		Desc.CPUAccessFlags = 0;
		Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		auto Resource = std::make_unique<FTexture2D>(Device, Desc, Pixels.data(), Stride);
		if (!Resource->GetSRV())
			return Fail();
		auto* Texture = NewObject<UTexture2D>();
		Texture->SetResource(std::move(Resource));
		OnReady(Texture, View, Frame);
		return;
	}

	// PNG 압축은 수십 ms가 걸려서, 게임이 멈추지 않게 다른 스레드에서 쓴다
	std::thread([Pixels = std::move(Pixels), CropW, CropH, Path = MakePhotoPath()]()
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
