#include "Roadsigns.h"
#include "MixSets.h"
#include "CPostEffects.h"
#include "CScene.h"
#include <algorithm>
#include <vector>

namespace {
	using RenderFunction = void(__cdecl*)();
	using RenderTextFunction = RpAtomic*(__cdecl*)(RpAtomic* text, const CVector& viewer);
	using CreateRasterFunction = RwRaster*(__cdecl*)(RwInt32 width, RwInt32 height, RwInt32 depth, RwInt32 flags);
	using WriteTextFunction = bool(__cdecl*)(char* text, int numLetters, RwRaster* font, int unused, RwRaster* sign);

	template<typename Function>
	bool RedirectCall(uintptr_t address, Function& original, Function replacement) {
		if (injector::ReadMemory<uint8_t>(address, true) != 0xE8)
			return false;
		original = reinterpret_cast<Function>(injector::MakeCALL(address, replacement, true).as_int());
		return true;
	}

	bool AreCalls(std::initializer_list<uintptr_t> addresses) {
		return std::ranges::all_of(addresses, [](uintptr_t address) { return injector::ReadMemory<uint8_t>(address, true) == 0xE8; });
	}

	// ---- Z-fighting

	// Sets a render state until the end of the scope
	class ScopedRenderState {
	public:
		ScopedRenderState(RwRenderState state, RwUInt32 value) : state(state) {
			RwRenderStateGet(state, &previous);
			RwRenderStateSet(state, reinterpret_cast<void*>(value));
		}
		~ScopedRenderState() { RwRenderStateSet(state, reinterpret_cast<void*>(previous)); }
		ScopedRenderState(const ScopedRenderState&) = delete;
		ScopedRenderState& operator=(const ScopedRenderState&) = delete;

	private:
		RwRenderState state;
		RwUInt32 previous = 0;
	};

	struct WaitingText {
		RpAtomic* atomic;
		CVector viewer; // For the distance at which it fades out
	};

	// Mipmaps make the letters more transparent, the game uses 100 or 140 which would remove them
	constexpr RwUInt32 TEXT_ALPHA_REF = 16;

	RenderFunction originalRenderRoads;
	RenderFunction originalRenderEverythingBarRoads;
	RenderTextFunction originalRenderText;

	std::vector<WaitingText> waitingTexts;
	bool areBoardsMissing = false; // While the scene is rendered, until all opaque entities are done

	void RenderPulledText(const WaitingText& text) {
		const ScopedRenderState alphaRef(rwRENDERSTATEALPHATESTFUNCTIONREF, TEXT_ALPHA_REF);
		// Seen from behind, the text would come through its board. Culling is off for some models with a text
		const ScopedRenderState culling(rwRENDERSTATECULLMODE, rwCULLMODECULLBACK);

		RwMatrix& world = *RwFrameGetLTM(RpAtomicGetFrame(text.atomic));
		const RwMatrix original = world;

		// Scaled around the camera: same place on the screen, but closer
		const RwV3d eye = RwFrameGetLTM(RwCameraGetFrame(Scene.m_pCamera))->pos;
		const float scale = 1.0f - std::clamp(MixSets::G_RoadsignTextPull, 0.0f, 50.0f) / 100.0f;
		for (RwV3d* axis : { &world.right, &world.up, &world.at })
			*axis = { axis->x * scale, axis->y * scale, axis->z * scale };
		world.pos = { eye.x + (original.pos.x - eye.x) * scale, eye.y + (original.pos.y - eye.y) * scale, eye.z + (original.pos.z - eye.z) * scale };
		RwMatrixUpdate(&world);

		originalRenderText(text.atomic, text.viewer);
		world = original;
	}

	RpAtomic* __cdecl RenderText(RpAtomic* atomic, const CVector& viewer) {
		if (!atomic || MixSets::G_RoadsignTextPull < 0.0f)
			return originalRenderText(atomic, viewer);
		if (areBoardsMissing)
			waitingTexts.push_back({ atomic, viewer });
		else
			RenderPulledText({ atomic, viewer });
		return atomic;
	}

	void __cdecl RenderRoads() {
		waitingTexts.clear();
		areBoardsMissing = true;
		originalRenderRoads();
	}

	void __cdecl RenderEverythingBarRoads() {
		originalRenderEverythingBarRoads();
		areBoardsMissing = false;
		if (waitingTexts.empty())
			return;

		// Like the game does it for the entities
		const bool isVisionFx = CPostEffects::IsVisionFXActive();
		if (isVisionFx)
			CPostEffects::FilterFX_StoreAndSetDayNightBalance();

		for (const WaitingText& text : waitingTexts)
			RenderPulledText(text);

		if (isVisionFx)
			CPostEffects::FilterFX_RestoreDayNightBalance();
		waitingTexts.clear();
	}

	void SetupTextPull() {
		static bool installed = false;
		if (installed)
			return;
		if (!AreCalls({ 0x53DFD3, 0x53DFDD, 0x5342F9 })) {
			MixSets::lg << "RoadsignTextPull is ignored, another mod already changes how the signs are rendered" << "\n";
			return;
		}
		installed = true;
		// RenderScene
		RedirectCall(0x53DFD3, originalRenderRoads, RenderRoads);
		RedirectCall(0x53DFDD, originalRenderEverythingBarRoads, RenderEverythingBarRoads);
		// CEntity::RenderEffects
		RedirectCall(0x5342F9, originalRenderText, RenderText);
	}

	// ---- Mipmaps

	CreateRasterFunction originalCreateRaster;
	WriteTextFunction originalWriteText;

	struct Image {
		int width, height;
		std::vector<RwRGBA> pixels;
	};

	Image HalfSize(const Image& image) {
		Image half = { (std::max)(image.width / 2, 1), (std::max)(image.height / 2, 1) };
		half.pixels.resize(half.width * half.height);
		for (int y = 0; y < half.height; ++y) {
			for (int x = 0; x < half.width; ++x) {
				int red = 0, green = 0, blue = 0, alpha = 0;
				for (int i = 0; i < 4; ++i) {
					const int fromX = (std::min)(x * 2 + i % 2, image.width - 1);
					const int fromY = (std::min)(y * 2 + i / 2, image.height - 1);
					const RwRGBA& pixel = image.pixels[fromY * image.width + fromX];
					red += pixel.red, green += pixel.green, blue += pixel.blue, alpha += pixel.alpha;
				}
				const auto average = [](int sum) { return static_cast<RwUInt8>((sum + 2) / 4); };
				half.pixels[y * half.width + x] = { average(red), average(green), average(blue), average(alpha) };
			}
		}
		return half;
	}

	bool CopyLevel(RwRaster* raster, int level, Image& image, bool isWriting) {
		RwUInt8* const locked = RwRasterLock(raster, static_cast<RwUInt8>(level), isWriting ? rwRASTERLOCKWRITE | rwRASTERLOCKNOFETCH : rwRASTERLOCKREAD);
		if (!locked)
			return false;
		const int stride = RwRasterGetStride(raster); // Of the locked level
		const size_t rowSize = image.width * sizeof(RwRGBA);
		for (int y = 0; y < image.height; ++y) {
			RwUInt8* const row = locked + y * stride;
			RwRGBA* const pixels = &image.pixels[y * image.width];
			if (isWriting)
				std::memcpy(row, pixels, rowSize);
			else
				std::memcpy(pixels, row, rowSize);
		}
		RwRasterUnlock(raster);
		return true;
	}

	RwRaster* __cdecl CreateSignRaster(RwInt32 width, RwInt32 height, RwInt32 depth, RwInt32 flags) {
		return originalCreateRaster(width, height, depth, MixSets::G_RoadsignMipmaps ? flags | rwRASTERFORMATMIPMAP : flags);
	}

	bool __cdecl WriteText(char* text, int numLetters, RwRaster* font, int unused, RwRaster* sign) {
		if (!originalWriteText(text, numLetters, font, unused, sign))
			return false;

		const int numLevels = RwRasterGetNumLevels(sign);
		Image image = { RwRasterGetWidth(sign), RwRasterGetHeight(sign) };
		image.pixels.resize(image.width * image.height);
		if (numLevels > 1 && CopyLevel(sign, 0, image, false)) {
			for (int level = 1; level < numLevels; ++level) {
				image = HalfSize(image);
				CopyLevel(sign, level, image, true);
			}
		}
		return true;
	}

	void SetupMipmaps() {
		// CCustomRoadsignMgr::CreateRoadsignTexture, mov byte ptr [edi + RwTexture.filterAddressing], rwFILTERLINEAR
		constexpr uintptr_t FILTER = 0x6FED50;

		static bool installed = false;
		if (!installed) {
			if (!MixSets::G_RoadsignMipmaps)
				return;
			if (!AreCalls({ 0x6FECBA, 0x6FECF0 }) || injector::ReadMemory<uint8_t>(FILTER, true) != rwFILTERLINEAR) {
				MixSets::lg << "RoadsignMipmaps is ignored, another mod already changes the textures of the signs" << "\n";
				return;
			}
			installed = true;
			RedirectCall(0x6FECBA, originalCreateRaster, CreateSignRaster);
			RedirectCall(0x6FECF0, originalWriteText, WriteText);
		}
		injector::WriteMemory<uint8_t>(FILTER, MixSets::G_RoadsignMipmaps ? rwFILTERLINEARMIPLINEAR : rwFILTERLINEAR, true);
	}
}

void Roadsigns::Setup() {
	if (MixSets::G_RoadsignTextPull >= 0.0f)
		SetupTextPull();
	SetupMipmaps();
}
