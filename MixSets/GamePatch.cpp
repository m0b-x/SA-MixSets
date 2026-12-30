#include "GamePatch.h"
#include "MixSets.h"
#include <algorithm>
#include <cstring>

namespace {
	bool HasBytes(uintptr_t address, const std::vector<uint8_t>& bytes) {
		return std::memcmp(reinterpret_cast<const void*>(address), bytes.data(), bytes.size()) == 0;
	}

	void Write(uintptr_t address, std::vector<uint8_t>& bytes) {
		injector::WriteMemoryRaw(address, bytes.data(), bytes.size(), true);
	}
}

void GamePatch::Set(bool enabled) {
	if (enabled)
		Apply();
	else
		Restore();
}

void GamePatch::Apply() {
	// All or nothing, half of an option could crash
	const bool possible = std::ranges::all_of(changes, [](const Change& change) {
		return HasBytes(change.address, change.patched) || HasBytes(change.address, change.original);
	});
	if (!possible) {
		if (MixSets::lang == languages::PT)
			MixSets::lg << "\nAVISO: '" << option << "' n\xE3o foi ativada pois outro mod alterou o mesmo c\xF3""digo.\n";
		else
			MixSets::lg << "\nWARNING: '" << option << "' was not activated because another mod changed the same code.\n";
		return;
	}

	for (Change& change : changes) {
		if (HasBytes(change.address, change.patched))
			continue; // By us, or by another mod which does the same
		const auto* code = reinterpret_cast<const uint8_t*>(change.address);
		change.replaced.assign(code, code + change.patched.size());
		Write(change.address, change.patched);
	}
}

void GamePatch::Restore() {
	bool complete = true;
	for (Change& change : changes) {
		if (change.replaced.empty())
			continue;
		if (!HasBytes(change.address, change.patched)) {
			complete = false; // Another mod has changed it after us. The next reload tries it again
			continue;
		}
		Write(change.address, change.replaced);
		change.replaced.clear();
	}

	if (!complete) {
		if (MixSets::lang == languages::PT)
			MixSets::lg << "\nAVISO: '" << option << "' n\xE3o foi totalmente desativada pois outro mod alterou o mesmo c\xF3""digo.\n";
		else
			MixSets::lg << "\nWARNING: '" << option << "' was not completely turned off because another mod changed the same code.\n";
	}
}
