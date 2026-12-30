#pragma once

/*
	Closes the game faster with open.mp. Doesn't use anything from the game, like IMFX/RigidPose.h.

	omp-client.dll still has a running thread when Windows unloads it, so it aborts (0xC0000409) at every exit.
	The process then stays for about 4 more seconds, until Windows has reported the crash and saved a dump.

	DLLs are unloaded in the reverse order of their loading. omp-client.dll is loaded before the plugins, so when
	its turn comes all of them have already closed their files, and the process can end right there.
*/
#include <Windows.h>
#include <cstdint>
#include <cstring>

class OmpClientExit {
public:
	// Call while this plugin is unloaded, does nothing if the game isn't closing
	static void Skip() {
		using ShutdownInProgress = BOOLEAN(NTAPI*)();
		const auto shutdownInProgress = reinterpret_cast<ShutdownInProgress>(
			GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlDllShutdownInProgress"));
		if (!shutdownInProgress || !shutdownInProgress())
			return;

		auto* module = reinterpret_cast<uint8_t*>(GetModuleHandleA("omp-client.dll"));
		if (!module)
			return;

		const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(module + dos->e_lfanew);
		uint8_t* entry = module + nt->OptionalHeader.AddressOfEntryPoint;

		// The code of this plugin stays in memory until the process ends
		uint8_t jump[5] = { 0xE9 };
		const uint32_t distance = reinterpret_cast<uint32_t>(&EndProcess) - reinterpret_cast<uint32_t>(entry + sizeof(jump));
		std::memcpy(jump + 1, &distance, sizeof(distance));

		DWORD protection;
		if (!VirtualProtect(entry, sizeof(jump), PAGE_EXECUTE_READWRITE, &protection))
			return;
		std::memcpy(entry, jump, sizeof(jump));
		FlushInstructionCache(GetCurrentProcess(), entry, sizeof(jump));
	}

private:
	static BOOL WINAPI EndProcess(HINSTANCE, DWORD reason, LPVOID) {
		if (reason == DLL_PROCESS_DETACH)
			TerminateProcess(GetCurrentProcess(), 0);
		return TRUE;
	}
};
