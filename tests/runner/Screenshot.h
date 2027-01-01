// Saves what the game has drawn, as .jpg or .png
#pragma once
#include "Game.h"
#include <d3d9.h>
#include <objidl.h>
#include <algorithm>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>

class Screenshot {
public:
	// Waits until the picture is saved
	static bool Take(const std::string& path) {
		wantedPath = path;
		result = 0;
		isWanted = true;
		for (int i = 0; isWanted && i < 500; ++i)
			Sleep(10);
		return result;
	}

	// Before the game shows a frame
	static void OnPresent() {
		if (isWanted) {
			result = Save();
			isWanted = false;
		}
	}

private:
	static inline volatile bool isWanted;
	static inline volatile int result;
	static inline std::string wantedPath;

	static bool Save() {
		IDirect3DDevice9* const device = At<IDirect3DDevice9*>(0xC97C28);
		IDirect3DSurface9 *back = nullptr, *resolved = nullptr, *copy = nullptr;
		D3DSURFACE_DESC size;
		D3DLOCKED_RECT pixels;
		bool saved = false;
		if (SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && SUCCEEDED(back->GetDesc(&size))
			&& SUCCEEDED(device->CreateRenderTarget(size.Width, size.Height, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &resolved, nullptr))
			&& SUCCEEDED(device->StretchRect(back, nullptr, resolved, nullptr, D3DTEXF_NONE))
			&& SUCCEEDED(device->CreateOffscreenPlainSurface(size.Width, size.Height, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, nullptr))
			&& SUCCEEDED(device->GetRenderTargetData(resolved, copy)) && SUCCEEDED(copy->LockRect(&pixels, nullptr, D3DLOCK_READONLY))) {
			saved = Encode(int(size.Width), int(size.Height), pixels);
			copy->UnlockRect();
		}
		for (IDirect3DSurface9* surface : { back, resolved, copy }) {
			if (surface)
				surface->Release();
		}
		return saved;
	}

	static bool Encode(int width, int height, const D3DLOCKED_RECT& pixels) {
		static const bool isReady = [] {
			ULONG_PTR token;
			Gdiplus::GdiplusStartupInput input;
			return Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok;
		}();
		const bool isPng = wantedPath.ends_with(".png");
		const CLSID encoder = { isPng ? 0x557CF406u : 0x557CF401u, 0x1A04, 0x11D3, { 0x9A, 0x73, 0x00, 0x00, 0xF8, 0x1E, 0xF3, 0x2E } };
		ULONG quality = 88;
		Gdiplus::EncoderParameters parameters;
		parameters.Count = 1;
		parameters.Parameter[0] = { { 0x1D5BE4B5, 0xFA4A, 0x452D, { 0x9C, 0xDD, 0x5D, 0xB3, 0x51, 0x05, 0xE7, 0xEB } }, 1, Gdiplus::EncoderParameterValueTypeLong, &quality };
		Gdiplus::Bitmap bitmap(width, height, pixels.Pitch, PixelFormat32bppRGB, static_cast<BYTE*>(pixels.pBits));
		const std::wstring path(wantedPath.begin(), wantedPath.end());
		return isReady && bitmap.Save(path.c_str(), &encoder, isPng ? nullptr : &parameters) == Gdiplus::Ok;
	}
};
