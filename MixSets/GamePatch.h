#pragma once
#include <cstdint>
#include <initializer_list>
#include <vector>

// Code of the game that an ini option replaces. Reloading the ini can turn it off again.
// Other mods may change the same code: it doesn't overwrite their changes, and only restores what it has replaced itself.
class GamePatch {
public:
	struct Change {
		uintptr_t address;
		std::vector<uint8_t> original; // What the code has to start with, otherwise another mod has changed it
		std::vector<uint8_t> patched;
		std::vector<uint8_t> replaced = {}; // What was there before, empty if it isn't replaced by us
	};

	GamePatch(const char* option, std::initializer_list<Change> changes) : option(option), changes(changes) {}

	// Removes a call, also if another mod has redirected it. Only for calls that don't have to clean up the stack
	static Change NoCall(uintptr_t address) { return { address, { 0xE8 }, { 0x90, 0x90, 0x90, 0x90, 0x90 } }; }

	void Set(bool enabled);

private:
	const char* option;
	std::vector<Change> changes;

	void Apply();
	void Restore();
};
