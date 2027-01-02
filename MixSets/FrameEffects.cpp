#include "FrameEffects.h"
#include "MixSets.h"
#include "..\injector\assembly.hpp"
#include "CTimer.h"
#include "CPad.h"
#include "CGeneral.h"
#include "CWeather.h"
#include <Psapi.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace {
	constexpr float STEPS_PER_SECOND = 50.0f; // CTimer::ms_fTimeStep is in units of 20 ms
	constexpr float STEP_AT_30_FPS = STEPS_PER_SECOND / 30.0f;

	// Duration of this frame, without slow motion: it doesn't slow down the original effects either
	float frameStep = STEP_AT_30_FPS;

	template<size_t N>
	bool HasBytes(uintptr_t address, const unsigned char(&bytes)[N]) {
		return std::memcmp(reinterpret_cast<const void*>(address), bytes, N) == 0;
	}

	// ---- Drunk camera

	constexpr float SWAY_DEGREES_PER_FRAME = 5.0f;

	void AdvanceCameraSway() {
		float& angle = *reinterpret_cast<float*>(0xB6EC30); // Degrees, only used for its sine and cosine
		const float fps = MixSets::G_DrunkEffectFPS;
		const float frames = fps > 0.0f ? frameStep / STEPS_PER_SECOND * fps : 1.0f;
		// The game lets it grow forever, small steps would get lost in it
		angle = std::fmod(angle + SWAY_DEGREES_PER_FRAME * frames, 360.0f);
	}

	// ---- Drunk steering

	struct SteeringSample {
		short value;
		float step; // Time since the sample before it
	};

	// The buffer of the game has only 10 frames
	constexpr int NUM_SAMPLES = 512;
	SteeringSample steeringSamples[2][NUM_SAMPLES]; // For each pad
	int newestSample = 0;

	void RecordSteering() {
		newestSample = (newestSample + 1) % NUM_SAMPLES;
		for (int i = 0; i < 2; ++i)
			steeringSamples[i][newestSample] = { CPad::GetPad(i)->NewState.LeftStickX, frameStep };
	}

	short GetDelayedSteering(const CPad* pad, int delayInFrames) {
		const float fps = MixSets::G_DrunkEffectFPS;
		if (fps <= 0.0f || delayInFrames <= 0)
			return pad->SteeringLeftRightBuffer[delayInFrames];

		// Online it can't be used to get rid of the delay
		const float delay = delayInFrames * STEPS_PER_SECOND / (MixSets::inSAMP ? (std::min)(fps, 30.0f) : fps);

		const auto& samples = steeringSamples[pad == CPad::GetPad(1) ? 1 : 0];
		int sample = newestSample;
		float age = 0.0f;
		for (int i = 1; i < NUM_SAMPLES && age + samples[sample].step * 0.5f <= delay; ++i) {
			age += samples[sample].step;
			sample = (sample + NUM_SAMPLES - 1) % NUM_SAMPLES;
		}
		return samples[sample].value;
	}

	void SetupDrunkEffect() {
		static bool installed = false;
		if (installed)
			return;

		const unsigned char swayCode[] = { 0xD9, 0x05, 0x30, 0xEC, 0xB6, 0x00, 0xD8, 0x05, 0x80, 0x8C, 0x85, 0x00, 0xD9, 0x1D, 0x30, 0xEC, 0xB6, 0x00 };
		const unsigned char steeringCode[] = { 0x66, 0x8B, 0x44, 0x51, 0x60, 0xC3 };
		if (!HasBytes(0x52C723, swayCode) || !HasBytes(0x53FBA7, steeringCode)) {
			MixSets::lg << "DrunkEffectFPS is ignored, another mod already changes the drunk effect" << "\n";
			return;
		}
		installed = true;

		// CCamera::Process
		injector::MakeInline<0x52C723, 0x52C723 + 18>([](injector::reg_pack&) {
			AdvanceCameraSway();
		});
		// CPad::GetSteeringLeftRight, mov ax, [ecx + edx * 2 + SteeringLeftRightBuffer]
		injector::MakeInline<0x53FBA7, 0x53FBA7 + 5>([](injector::reg_pack& regs) {
			const short steering = GetDelayedSteering(reinterpret_cast<const CPad*>(regs.ecx), static_cast<int>(regs.edx));
			regs.eax = (regs.eax & 0xFFFF0000) | static_cast<unsigned short>(steering);
		});
	}

	// ---- Lightning

	using RandomFunction = int(__cdecl*)();

	bool RedirectRoll(uintptr_t address, RandomFunction& original, RandomFunction replacement) {
		if (original)
			return true;
		if (injector::ReadMemory<uint8_t>(address, true) != 0xE8)
			return false;
		original = reinterpret_cast<RandomFunction>(injector::MakeCALL(address, replacement, true).as_int());
		return true;
	}

	// If something has this chance per frame at 30 FPS, does it happen now? `frames` = duration of this frame, in frames at 30 FPS
	bool HappensNow(float chancePerFrame, float frames) {
		const float chance = 1.0f - std::pow(1.0f - chancePerFrame, frames);
		return (CGeneral::GetRandomNumber() & 0x7FFF) < chance * 32768.0f;
	}

	constexpr int ORIGINAL_LIGHTNING_CHANCE = 200;

	RandomFunction originalLightningRoll;
	RandomFunction originalFlashEndRoll;
	RandomFunction originalFlickerRoll;

	// CWeather::Update starts a lightning if this is less than its chance
	int __cdecl RollLightning() {
		const float frequency = MixSets::G_ThunderFrequency;
		if (frequency < 0.0f)
			return originalLightningRoll();

		// Operand of the comparison, out of 32768. Soundize sets it every frame and already considers the FPS
		const int gameChance = MixSets::G_OverrideSoundizeThunder ? ORIGINAL_LIGHTNING_CHANCE : *reinterpret_cast<const int*>(0x72BAA0);
		float chance = gameChance * frequency;
		if (gameChance == ORIGINAL_LIGHTNING_CHANCE)
			chance *= frameStep / STEP_AT_30_FPS;

		// One random number has only 15 bits, too coarse for small chances at high FPS
		const float roll = (CGeneral::GetRandomNumber() & 0x7FFF) + (CGeneral::GetRandomNumber() & 0x7FFF) / 32768.0f;
		return roll < chance ? 0 : 0xFFFF;
	}

	// CWeather::Update ends the lightning if the lowest byte of this is less than 24
	int __cdecl RollFlashEnd() {
		const float length = MixSets::G_LightningFlashLength;
		if (length < 0.0f)
			return originalFlashEndRoll();

		unsigned int& startFrame = *reinterpret_cast<unsigned int*>(0xC812C8); // CWeather::LightningStart
		static unsigned int lastStartFrame = 0;
		static float duration = 0.0f; // In frames at 30 FPS, without the multiplier
		if (startFrame != lastStartFrame) {
			lastStartFrame = startFrame;
			duration = 0.0f;
		}
		const float frames = frameStep / STEP_AT_30_FPS / (std::max)(length, 0.01f);
		duration += frames;

		if (!HappensNow(24.0f / 256.0f, frames))
			return 0xFF;
		// The game takes the duration from the number of frames since the start, and doesn't use the start after that
		// Rounded up, because at 30 FPS it can only end with a frame
		startFrame = CTimer::m_FrameCounter - (std::max)(static_cast<unsigned int>(std::ceil(duration - 0.01f)), 1u);
		return 0;
	}

	// While the lightning lasts, the lowest bit of this turns its light on or off. Called if that was more than 50 ms ago
	int __cdecl RollFlicker() {
		if (MixSets::G_LightningFlashLength < 0.0f)
			return originalFlickerRoll();
		const bool isLit = *reinterpret_cast<const bool*>(0xC812CC); // CWeather::LightningFlash
		return isLit != HappensNow(0.5f, frameStep / STEP_AT_30_FPS) ? 1 : 0;
	}

	void SetupThunder() {
		if (!RedirectRoll(0x72BA88, originalLightningRoll, RollLightning))
			MixSets::lg << "ThunderFrequency is ignored, another mod already changes the lightning" << "\n";
	}

	HMODULE FindSoundize() {
		HMODULE modules[1024];
		DWORD size = 0;
		if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &size))
			return nullptr;
		const size_t count = (std::min<size_t>)(size / sizeof(HMODULE), std::size(modules));
		for (size_t i = 0; i < count; ++i) {
			// "Soundize (Junior_Djjr).asi", there is also a "SoundizeServer" but it's another process
			char name[MAX_PATH];
			if (GetModuleBaseNameA(GetCurrentProcess(), modules[i], name, MAX_PATH) && _strnicmp(name, "Soundize", 8) == 0)
				return modules[i];
		}
		return nullptr;
	}

	// Milliseconds without lightning after which Soundize plays its thunder in interiors, operand of
	//   cmp eax, 25000 / jbe / mov eax, [&CWeather::LightningStart] / mov ecx, [CTimer::m_FrameCounter] / mov [eax], ecx
	// Null if this version of Soundize has other code
	uint32_t* FindSoundizeThunderInterval(HMODULE soundize) {
		constexpr int ANY = -1;
		constexpr int code[] = { 0x3D, ANY, ANY, ANY, ANY, 0x76, ANY, 0xA1, ANY, ANY, ANY, ANY, 0x8B, 0x0D, 0x4C, 0xCB, 0xB7, 0x00, 0x89, 0x08 };

		unsigned char* const image = reinterpret_cast<unsigned char*>(soundize);
		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(image + reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
		const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
		uint32_t* interval = nullptr;
		for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
			if (!(section->Characteristics & IMAGE_SCN_MEM_EXECUTE))
				continue;
			unsigned char* const end = image + section->VirtualAddress + section->Misc.VirtualSize;
			for (unsigned char* at = image + section->VirtualAddress;; ++at) {
				at = std::search(at, end, std::begin(code), std::end(code), [](unsigned char byte, int expected) {
					return expected == ANY || byte == expected;
				});
				if (at == end)
					break;
				if (interval)
					return nullptr; // Not sure which one it is
				interval = reinterpret_cast<uint32_t*>(at + 1);
			}
		}
		return interval;
	}

	void SetupSoundizeThunder() {
		static uint32_t* interval = nullptr;
		static uint32_t originalInterval = 0;

		const float frequency = MixSets::G_ThunderFrequency;
		const bool isOverridden = MixSets::G_OverrideSoundizeThunder && frequency >= 0.0f;
		if (MixSets::G_OverrideSoundizeThunder && !isOverridden)
			MixSets::lg << "OverrideSoundizeThunder is ignored, it needs a ThunderFrequency" << "\n";

		if (!interval) {
			const HMODULE soundize = isOverridden ? FindSoundize() : nullptr;
			if (!soundize)
				return;
			interval = FindSoundizeThunderInterval(soundize);
			if (!interval) {
				MixSets::lg << "OverrideSoundizeThunder only works outside of interiors with this version of Soundize" << "\n";
				return;
			}
			originalInterval = *interval;
		}

		constexpr uint32_t NEVER = (std::numeric_limits<uint32_t>::max)();
		uint32_t newInterval = originalInterval;
		if (isOverridden) {
			const double scaled = frequency > 0.0f ? static_cast<double>(originalInterval) / frequency : NEVER;
			newInterval = scaled < NEVER ? static_cast<uint32_t>(scaled) : NEVER;
		}
		if (*interval != newInterval)
			injector::WriteMemory<uint32_t>(interval, newInterval, true);
	}

	void SetupLightningFlash() {
		if (!RedirectRoll(0x72B9DB, originalFlashEndRoll, RollFlashEnd) || !RedirectRoll(0x72BA55, originalFlickerRoll, RollFlicker))
			MixSets::lg << "LightningFlashLength doesn't fully work, another mod already changes the lightning" << "\n";
	}
}

void FrameEffects::Setup() {
	if (MixSets::G_DrunkEffectFPS > 0.0f)
		SetupDrunkEffect();
	if (MixSets::G_ThunderFrequency >= 0.0f)
		SetupThunder();
	SetupSoundizeThunder(); // Also restores it
	if (MixSets::G_LightningFlashLength >= 0.0f)
		SetupLightningFlash();
}

void FrameEffects::OnFrame() {
	const float timeScale = CTimer::ms_fTimeScale;
	frameStep = timeScale > 0.01f ? CTimer::ms_fTimeStep / timeScale : CTimer::ms_fTimeStep;
	RecordSteering();
	// CWeather::Update only reads it to find out when it changes, everything else is drawing (the game and SkyGFX)
	if (MixSets::G_NoLightningFlash)
		CWeather::LightningFlash = false;
}
