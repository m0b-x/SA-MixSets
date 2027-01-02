// Looks at the main thread again and again, without changing the game. tests/profile.py names and counts the functions
#pragma once
#include "Game.h"
#include <tlhelp32.h>
#include <intrin.h>
#include <vector>

class Profiler {
public:
	static inline DWORD thread;       // Of the game
	static inline uintptr_t stackTop; // Above this nothing changes between frames

	static void Run(const std::string& name, double seconds) {
		FILE* const file = fopen((Output::folder + "\\" + name + ".samples").c_str(), "wb");
		const HANDLE game = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, thread);
		if (!file || !game)
			return;
		WriteModules(file);
		FindCode();

		const HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 2 /* high resolution */, TIMER_ALL_ACCESS);
		static uint32_t stack[16384];
		std::vector<uint32_t> sample;
		int numSamples = 0;
		uint32_t random = 12345;
		for (const double end = Milliseconds() + seconds * 1000.0; Milliseconds() < end;) {
			random = random * 1664525 + 1013904223;
			LARGE_INTEGER wait;
			wait.QuadPart = -(5000 + int(random >> 20)); // 0.5 to 0.9 ms, so it doesn't follow the frames
			SetWaitableTimer(timer, &wait, 0, nullptr, nullptr, FALSE);
			WaitForSingleObject(timer, 100);

			CONTEXT context = {};
			context.ContextFlags = CONTEXT_CONTROL;
			if (SuspendThread(game) == DWORD(-1))
				break;
			size_t size = 0;
			if (GetThreadContext(game, &context) && context.Esp < stackTop) {
				size = (std::min)(size_t(stackTop - context.Esp) / 4, std::size(stack));
				__movsd(reinterpret_cast<unsigned long*>(stack), reinterpret_cast<unsigned long*>(context.Esp), size);
			}
			ResumeThread(game);

			sample.assign({ 0, context.Eip });
			for (size_t i = 0; i < size && sample.size() < 400; ++i) {
				if (IsReturnAddress(stack[i]))
					sample.push_back(stack[i]);
			}
			sample[0] = uint32_t(sample.size() - 1);
			fwrite(sample.data(), 4, sample.size(), file);
			++numSamples;
		}
		CloseHandle(timer);
		CloseHandle(game);
		fclose(file);
		Output::Write("profile name=%s samples=%d\n", name.c_str(), numSamples);
	}

	// For hangs
	static void PrintStack(DWORD id) {
		const HANDLE other = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, id);
		CONTEXT context = {};
		context.ContextFlags = CONTEXT_CONTROL;
		if (!other || SuspendThread(other) == DWORD(-1) || !GetThreadContext(other, &context))
			return;
		ResumeThread(other);
		PrintStack(context.Eip, context.Esp);
	}

	static void PrintStack(uintptr_t address, uintptr_t stack) {
		if (code.empty())
			FindCode();
		Output::Write("at %s, called from:", Where(address).c_str());
		int shown = 0;
		std::string texts; // Often the name of the file that is missing
		MEMORY_BASIC_INFORMATION memory;
		if (VirtualQuery(reinterpret_cast<void*>(stack), &memory, sizeof(memory))) {
			const uintptr_t end = reinterpret_cast<uintptr_t>(memory.BaseAddress) + memory.RegionSize;
			for (; stack + 4 <= end && shown < 24; stack += 4) {
				const uint32_t value = At<uint32_t>(stack);
				if (IsReturnAddress(value)) {
					Output::Write(" %s", Where(value).c_str());
					++shown;
				}
				else if (const char* const text = ReadText(value); text && texts.size() < 1000)
					texts += std::string("\n  text: ") + text;
			}
		}
		Output::Write("%s\n", texts.c_str());
	}

	// From a copy of the stack
	static std::string Callers(const uintptr_t* stack, size_t size) {
		if (code.empty())
			FindCode();
		std::string callers;
		for (size_t i = 0; i < size; ++i) {
			if (IsReturnAddress(stack[i]))
				callers += " " + Where(stack[i]);
		}
		return callers;
	}

	static std::string Where(uintptr_t address) {
		HMODULE module = nullptr;
		char path[MAX_PATH] = "?", text[MAX_PATH + 16];
		if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<char*>(address), &module))
			GetModuleFileNameA(module, path, MAX_PATH);
		const char* const name = strrchr(path, '\\');
		const bool isExe = module == GetModuleHandleA(nullptr);
		snprintf(text, sizeof(text), "%s%s%X", isExe ? "" : name ? name + 1 : path, isExe ? "" : "+", unsigned(isExe || !module ? address : address - reinterpret_cast<uintptr_t>(module)));
		return text;
	}

private:
	static const char* ReadText(uintptr_t address) {
		MEMORY_BASIC_INFORMATION memory;
		if (address < 0x10000 || !VirtualQuery(reinterpret_cast<void*>(address), &memory, sizeof(memory)) || memory.State != MEM_COMMIT || memory.Protect & (PAGE_NOACCESS | PAGE_GUARD))
			return nullptr;
		const char* const text = reinterpret_cast<const char*>(address);
		const size_t available = reinterpret_cast<uintptr_t>(memory.BaseAddress) + memory.RegionSize - address;
		size_t length = 0;
		while (length < available && length < 200 && text[length] >= ' ' && text[length] <= '~')
			++length;
		return length >= 6 && length < available && length < 200 && !text[length] ? text : nullptr;
	}

	struct Range { uintptr_t begin, end; };
	static inline std::vector<Range> code;

	static void WriteModules(FILE* file) {
		const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
		std::vector<MODULEENTRY32> modules;
		MODULEENTRY32 module = { sizeof(module) };
		for (BOOL more = Module32First(snapshot, &module); more; more = Module32Next(snapshot, &module))
			modules.push_back(module);
		CloseHandle(snapshot);
		const uint32_t count = uint32_t(modules.size());
		fwrite(&count, 4, 1, file);
		for (const MODULEENTRY32& m : modules) {
			const uint32_t range[2] = { uint32_t(reinterpret_cast<uintptr_t>(m.modBaseAddr)), m.modBaseSize };
			char name[56] = {};
			strncpy(name, m.szModule, sizeof(name) - 1);
			fwrite(range, 4, 2, file);
			fwrite(name, 1, sizeof(name), file);
		}
	}

	static void FindCode() {
		code.clear();
		MEMORY_BASIC_INFORMATION memory;
		for (uintptr_t address = 0x10000; VirtualQuery(reinterpret_cast<void*>(address), &memory, sizeof(memory)); address += memory.RegionSize) {
			if (memory.State == MEM_COMMIT && memory.Protect & 0xF0 && !(memory.Protect & PAGE_GUARD)) {
				if (!code.empty() && code.back().end == address)
					code.back().end += memory.RegionSize;
				else
					code.push_back({ address, address + memory.RegionSize });
			}
			if (address + memory.RegionSize < address)
				break;
		}
	}

	static bool IsReturnAddress(uintptr_t address) {
		auto range = std::upper_bound(code.begin(), code.end(), address, [](uintptr_t a, const Range& r) { return a < r.begin; });
		if (range == code.begin() || address >= (--range)->end || address < range->begin + 7)
			return false;
		const uint8_t* const next = reinterpret_cast<const uint8_t*>(address);
		const auto isCall = [&](int size) { return next[-size] == 0xFF && (next[1 - size] & 0x38) == 0x10; };
		return next[-5] == 0xE8 || isCall(2) || isCall(3) || isCall(4) || isCall(6) || isCall(7);
	}
};
