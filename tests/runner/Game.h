// The parts of the 1.0 US game that the tests need. Without plugin-sdk, so it compiles in two seconds
#pragma once
#define NOMINMAX
#include <windows.h>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <string>

template<class T>
T& At(uintptr_t address) {
	return *reinterpret_cast<T*>(address);
}

struct Vector {
	float x, y, z;
};

inline Vector operator+(Vector a, Vector b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline Vector operator*(Vector a, float f) { return { a.x * f, a.y * f, a.z * f }; }
inline float Length(Vector v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
inline float Distance(Vector a, Vector b) { return Length(a + b * -1.0f); }

// ---- Output

class Output {
public:
	static inline std::string folder;

	static void Open() {
		file = _fsopen((folder + "\\result.txt").c_str(), "w", 0x40 /* others can read it */);
	}

	static void Write(const char* format, ...) {
		if (!file || size > 2'000'000)
			return;
		va_list arguments;
		va_start(arguments, format);
		size += vfprintf(file, format, arguments);
		va_end(arguments);
		fflush(file);
	}

	static void Check(bool passed, const std::string& what) {
		failed += !passed;
		Write("%s %s\n", passed ? "PASS" : "FAIL", what.c_str());
	}

	static inline int failed = 0;

private:
	static inline FILE* file;
	static inline size_t size = 0;
};

// Ends the game at once. Without this, a crash opens windows that somebody has to close
[[noreturn]] inline void EndGame(int exitCode) {
	TerminateProcess(GetCurrentProcess(), exitCode);
	for (;;)
		Sleep(1000);
}

inline double Milliseconds() {
	static const double frequency = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f.QuadPart / 1000.0; }();
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	return now.QuadPart / frequency;
}

// ---- Code on the thread of the game, between two frames

class GameThread {
public:
	static bool FindWindowOfGame() {
		EnumWindows([](HWND found, LPARAM) -> BOOL {
			DWORD process;
			GetWindowThreadProcessId(found, &process);
			RECT area;
			GetClientRect(found, &area);
			if (process != GetCurrentProcessId() || !IsWindowVisible(found) || GetWindow(found, GW_OWNER) || area.right < 400)
				return TRUE;
			window = found;
			return FALSE;
		}, 0);
		if (!window)
			return false;
		oldProcedure = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(Procedure)));
		return true;
	}

	static void Run(const std::function<void()>& function) {
		SendMessageA(window, MESSAGE, 0, reinterpret_cast<LPARAM>(&function));
	}

	static inline HWND window;

private:
	static constexpr UINT MESSAGE = WM_APP + 77;
	static inline WNDPROC oldProcedure;

	static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
		if (message == MESSAGE) {
			(*reinterpret_cast<const std::function<void()>*>(lParam))();
			return 1;
		}
		return CallWindowProcA(oldProcedure, window, message, wParam, lParam);
	}
};

// ---- Patches

inline void WriteCode(uintptr_t address, const void* bytes, size_t size) {
	DWORD old;
	VirtualProtect(reinterpret_cast<void*>(address), size, PAGE_EXECUTE_READWRITE, &old);
	memcpy(reinterpret_cast<void*>(address), bytes, size);
	VirtualProtect(reinterpret_cast<void*>(address), size, old, &old);
}

// Returns what was called before, or 0 if there is no call
inline uintptr_t RedirectCall(uintptr_t address, const void* function) {
	if (At<uint8_t>(address) != 0xE8) {
		Output::Write("no call at %06X\n", unsigned(address));
		return 0;
	}
	const uintptr_t original = address + 5 + At<int>(address + 1);
	const int offset = int(reinterpret_cast<uintptr_t>(function) - address - 5);
	WriteCode(address + 1, &offset, sizeof(offset));
	return original;
}

// ---- Game

namespace Game {
	constexpr uintptr_t CAMERA = 0xB6F028, MENU = 0xBA6748;

	inline uintptr_t Player() { return At<uintptr_t>(0xB6F5F0); }
	inline Vector CameraPosition() { return At<Vector>(0xB76870); }
	inline uintptr_t ModelInfo(int model) { return At<uintptr_t>(0xA9B0C8 + 4 * model); }
	inline uintptr_t ColModel(int model) { return At<uintptr_t>(ModelInfo(model) + 0x14); }

	inline Vector Position(uintptr_t entity) {
		const uintptr_t matrix = At<uintptr_t>(entity + 0x14);
		return At<Vector>(matrix ? matrix + 0x30 : entity + 0x4);
	}

	inline float GroundZ(float x, float y) {
		return reinterpret_cast<float(__cdecl*)(float, float)>(0x569660)(x, y);
	}

	inline void Teleport(uintptr_t entity, Vector to) {
		reinterpret_cast<void(__thiscall*)(uintptr_t, float, float, float, bool)>(At<uintptr_t>(At<uintptr_t>(entity) + 0x38))(entity, to.x, to.y, to.z, false);
	}

	inline void AimCamera(Vector from, Vector to) {
		Vector up = {};
		reinterpret_cast<void(__thiscall*)(uintptr_t, Vector*, Vector*)>(0x50BEC0)(CAMERA, &from, &up);
		reinterpret_cast<void(__thiscall*)(uintptr_t, Vector*, int, int)>(0x50C8B0)(CAMERA, &to, 2, 1);
	}

	inline void LoadScene(Vector at) {
		reinterpret_cast<void(__cdecl*)(Vector*, int)>(0x40ED80)(&at, 0);
	}

	// Scripts of the game set this during missions
	inline int& MissionFlag() {
		static int none = 0;
		const int offset = At<int>(0xA476AC);
		return offset ? At<int>(0xA49960 + offset) : none;
	}

	inline bool IsFading() { return At<uint8_t>(CAMERA + 0x51); }
	inline bool IsMenuOpen() { return At<uint8_t>(MENU + 0x5C); }

	inline bool IsPlaying() {
		return Player() && At<int>(0xC8D4C0) == 9 && !IsMenuOpen() && !At<uint8_t>(MENU + 0x5D) && !At<uint8_t>(MENU + 0x60) && !At<uint8_t>(0xB5F851) && !IsFading();
	}

	// A command of the scripts, the result is its first output. Parameters are int or float
	struct Parameter {
		Parameter(int number) : type(1) { memcpy(bytes, &number, 4); }
		Parameter(float number) : type(6) { memcpy(bytes, &number, 4); }
		uint8_t type;
		uint8_t bytes[4];
	};

	inline int Command(uint16_t id, std::initializer_list<Parameter> parameters, bool hasOutput = false) {
		static uint8_t code[256];
		alignas(4) static uint8_t script[0xE0];
		memset(code, 0, sizeof(code));
		memset(script, 0, sizeof(script));
		memcpy(code, &id, 2);
		size_t size = 2;
		for (const Parameter& parameter : parameters) {
			code[size] = parameter.type;
			memcpy(code + size + 1, parameter.bytes, 4);
			size += 5;
		}
		if (hasOutput)
			code[size] = 3; // Local variable 0
		const uintptr_t self = reinterpret_cast<uintptr_t>(script);
		At<uint8_t*>(self + 0x10) = At<uint8_t*>(self + 0x14) = code;
		reinterpret_cast<char(__thiscall*)(void*)>(0x469EB0)(script);
		return At<int>(self + 0x3C);
	}
}
