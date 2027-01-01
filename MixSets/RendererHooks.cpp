#include "RendererHooks.h"
#include "plugin.h"
#include "CEntity.h"

namespace {
	using VisibilityFunction = int(__cdecl*)(CEntity*, float*);
	using ScanFunction = void(__cdecl*)();

	VisibilityFunction originalVisibility;
	ScanFunction originalScan;

	constexpr int INVISIBLE = 0;

	int __cdecl SetupVisibility(CEntity* entity, float* distance) {
		if (entity->bIsProcObject) {
			if (RendererHooks::isReplaced && RendererHooks::isReplaced(entity))
				return INVISIBLE;
			if (RendererHooks::setupVisibility)
				return RendererHooks::setupVisibility(entity, distance);
		}
		return originalVisibility(entity, distance);
	}

	void __cdecl ScanWorld() {
		if (RendererHooks::beforeScan)
			RendererHooks::beforeScan();
		originalScan();
		if (RendererHooks::addVisible)
			RendererHooks::addVisible();
		if (RendererHooks::afterScan)
			RendererHooks::afterScan();
	}

	template<class Function>
	bool HookCall(uintptr_t address, Function& original, Function replacement) {
		if (!original && injector::ReadMemory<uint8_t>(address, true) == 0xE8)
			original = reinterpret_cast<Function>(injector::MakeCALL(address, replacement, true).as_int());
		return original != nullptr;
	}
}

bool RendererHooks::HookVisibility() {
	return HookCall(0x554937, originalVisibility, SetupVisibility);
}

bool RendererHooks::HookScan() {
	return HookCall(0x5558DD, originalScan, ScanWorld);
}

int RendererHooks::SetupEntityVisibility(CEntity* entity, float* distance) {
	return originalVisibility(entity, distance);
}
