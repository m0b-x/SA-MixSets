// Finds out who breaks the memory of the mods. A block that is freed twice, or still used after that, mostly does no harm until another
// one gets the same place, and then something else crashes. So freed blocks get a pattern and are only given back after a while.
// Only for the heap of the process: mods, Direct3D and Windows use it, the game has its own
#pragma once
#include "Game.h"
#include "Profiler.h"
#include <intrin.h>
#include <string>
#include <unordered_map>

class HeapGuard {
public:
	static bool Start(size_t megabytes) {
		auto* const target = reinterpret_cast<uint8_t*>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlFreeHeap"));
		constexpr uint8_t BEGIN[] = { 0x8B, 0xFF, 0x55, 0x8B, 0xEC }; // mov edi, edi; push ebp; mov ebp, esp
		auto* const code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
		blocks = static_cast<Block*>(VirtualAlloc(nullptr, MAX_BLOCKS * sizeof(Block), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
		if (!code || !blocks || memcmp(target, BEGIN, sizeof(BEGIN)) != 0)
			return false;
		InitializeCriticalSection(&lock);
		maxBytes = megabytes << 20;
		memcpy(code, BEGIN, sizeof(BEGIN));
		WriteJump(code + sizeof(BEGIN), target + sizeof(BEGIN));
		original = reinterpret_cast<FreeFunction>(code);
		WriteJump(target, &Free);
		return true;
	}

	// Returns how many errors were found since the last time
	static int Check() {
		if (!original)
			return 0;
		EnterCriticalSection(&lock);
		busyThread = GetCurrentThreadId();
		for (size_t i = first; i != next; i = (i + 1) % MAX_BLOCKS)
			Check(blocks[i]);
		busyThread = 0;
		LeaveCriticalSection(&lock);
		return int(InterlockedExchange(&numErrors, 0));
	}

private:
	using FreeFunction = BOOLEAN(__stdcall*)(void* heap, ULONG flags, void* address);
	static constexpr size_t MAX_BLOCKS = 150'000;
	static constexpr size_t MAX_SIZE = 4 << 20; // Of a block
	static constexpr int MAX_LINES = 50;
	static constexpr uint8_t PATTERN = 0xDD;

	struct Block {
		uint8_t* address;
		size_t size;
		ULONG flags;
		uintptr_t stack[60]; // When it was freed
	};
	static inline CRITICAL_SECTION lock;
	static inline DWORD busyThread = 0; // What it frees itself isn't checked
	static inline FreeFunction original = nullptr;
	static inline Block* blocks; // A ring
	static inline size_t first = 0, next = 0, numBytes = 0, maxBytes = 0;
	static inline std::unordered_map<void*, size_t> places; // In the ring
	static inline LONG numErrors = 0;
	static inline int numLines = 0;

	static void WriteJump(uint8_t* from, const void* to) {
		DWORD old;
		VirtualProtect(from, 5, PAGE_EXECUTE_READWRITE, &old);
		from[0] = 0xE9;
		*reinterpret_cast<intptr_t*>(from + 1) = static_cast<const uint8_t*>(to) - (from + 5);
		VirtualProtect(from, 5, old, &old);
		FlushInstructionCache(GetCurrentProcess(), from, 5);
	}

	static void CopyStack(Block& block, const void* stack) {
		const size_t size = __readfsdword(4) - reinterpret_cast<uintptr_t>(stack); // Some threads have only used a few bytes of it
		memset(block.stack, 0, sizeof(block.stack));
		memcpy(block.stack, stack, (std::min)(size, sizeof(block.stack)));
	}

	static void AddError(const Block& block, const std::string& text) {
		InterlockedIncrement(&numErrors);
		if (++numLines <= MAX_LINES)
			Output::Write("%u bytes at %p %s\n  freed by%s\n", unsigned(block.size), block.address, text.c_str(), Profiler::Callers(block.stack, std::size(block.stack)).c_str());
	}

	static void Check(Block& block) {
		size_t begin = 0;
		while (begin < block.size && block.address[begin] == PATTERN)
			++begin;
		if (begin == block.size)
			return;
		char text[80];
		const size_t place = begin & ~size_t(3);
		const auto read = [&](size_t i) { return i + 4 <= block.size ? At<uint32_t>(reinterpret_cast<uintptr_t>(block.address) + i) : 0; };
		snprintf(text, sizeof(text), "were changed after that, at +%X: %08X %08X", unsigned(place), read(place), read(place + 4));
		AddError(block, text);
		memset(block.address, PATTERN, block.size);
	}

	static void GiveBackOldest() {
		Block& block = blocks[first];
		Check(block);
		places.erase(block.address);
		numBytes -= block.size;
		first = (first + 1) % MAX_BLOCKS;
		original(GetProcessHeap(), block.flags, block.address);
	}

	static BOOLEAN __stdcall Free(void* heap, ULONG flags, void* address) {
		if (heap != GetProcessHeap() || !address || busyThread == GetCurrentThreadId())
			return original(heap, flags, address);
		const size_t size = HeapSize(heap, flags & HEAP_NO_SERIALIZE, address);
		if (size > MAX_SIZE) // Also if it isn't a block
			return original(heap, flags, address);

		EnterCriticalSection(&lock);
		busyThread = GetCurrentThreadId();
		const auto [place, isNew] = places.try_emplace(address, next);
		if (isNew) {
			Block& block = blocks[next];
			block.address = static_cast<uint8_t*>(address);
			block.size = size;
			block.flags = flags;
			CopyStack(block, _AddressOfReturnAddress());
			memset(address, PATTERN, size);
			numBytes += size;
			next = (next + 1) % MAX_BLOCKS;
			while (numBytes > maxBytes || (next + 1) % MAX_BLOCKS == first)
				GiveBackOldest();
		}
		else {
			static Block again;
			CopyStack(again, _AddressOfReturnAddress());
			AddError(blocks[place->second], "were freed again by" + Profiler::Callers(again.stack, std::size(again.stack)));
		}
		busyThread = 0;
		LeaveCriticalSection(&lock);
		return TRUE;
	}
};
