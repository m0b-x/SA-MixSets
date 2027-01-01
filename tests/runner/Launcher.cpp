// Starts the game with the test runner, and makes sure that it is closed again.
// Launcher.exe <game folder> <TestRunner.dll> <time limit in seconds> [changes of the ini, see IniFile.h]
// Exit code: that of the runner (0 = all passed, 1 = a check failed, 3 = crash), 4 = time limit, 5 = the game didn't start
#include "IniFile.h"
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>

// For the command "alttab": a window of another program is in the foreground for a while, then the one of the game again
int ShowOtherWindow(int milliseconds, HWND game) {
	const HWND window = CreateWindowExA(WS_EX_TOPMOST, "STATIC", "MixSets test", WS_POPUP | WS_VISIBLE, 100, 100, 300, 100, nullptr, nullptr, nullptr, nullptr);
	SetForegroundWindow(window);
	bool wasInFront = false;
	for (const DWORD end = GetTickCount() + milliseconds; int(end - GetTickCount()) > 0; Sleep(20)) {
		for (MSG message; PeekMessageA(&message, nullptr, 0, 0, PM_REMOVE);)
			DispatchMessageA(&message);
		wasInFront |= GetForegroundWindow() == window;
	}
	if (IsIconic(game))
		ShowWindowAsync(game, SW_RESTORE);
	SetForegroundWindow(game);
	return wasInFront ? 0 : 1;
}

bool LoadIntoGame(HANDLE game, const std::string& dll) {
	void* const path = VirtualAllocEx(game, nullptr, dll.size() + 1, MEM_COMMIT, PAGE_READWRITE);
	WriteProcessMemory(game, path, dll.c_str(), dll.size() + 1, nullptr);
	const auto loadLibrary = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleA("kernel32"), "LoadLibraryA"));
	DWORD module = 0;
	if (const HANDLE thread = CreateRemoteThread(game, nullptr, 0, loadLibrary, path, 0, nullptr)) {
		WaitForSingleObject(thread, 20000);
		GetExitCodeThread(thread, &module);
		CloseHandle(thread);
	}
	return module != 0;
}

int main(int argc, char** argv) {
	if (argc == 4 && !strcmp(argv[1], "--other-window"))
		return ShowOtherWindow(atoi(argv[2]), reinterpret_cast<HWND>(strtoul(argv[3], nullptr, 10)));
	if (argc < 4)
		return 5;
	const std::string folder = argv[1], dll = argv[2], exe = folder + "\\gta_sa.exe";

	if (argc > 4) {
		IniFile ini;
		for (int i = 4; i < argc; ++i) {
			if (!ini.Change(argv[i])) {
				printf("the ini has no line for %s\n", argv[i]);
				return 5;
			}
		}
		ini.Save();
	}

	// Windows closes the game if this program is closed
	const HANDLE job = CreateJobObjectA(nullptr, nullptr);
	JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
	limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
	SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));

	STARTUPINFOA startup = { sizeof(startup) };
	PROCESS_INFORMATION game = {};
	static char arguments[30000];
	GetEnvironmentVariableA("MIXSETS_TEST_ARGUMENTS", arguments, sizeof(arguments));
	std::string command = '"' + exe + "\" " + arguments;
	if (!CreateProcessA(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, folder.c_str(), &startup, &game)) {
		printf("can't start the game, error %lu\n", GetLastError());
		return 5;
	}
	AssignProcessToJobObject(job, game.hProcess);
	AllowSetForegroundWindow(game.dwProcessId);
	// SA-MP must be there before the first instruction of the game, like with its own launcher. A few milliseconds later, the game crashes while it loads
	static char clients[1000];
	GetEnvironmentVariableA("MIXSETS_TEST_CLIENTS", clients, sizeof(clients));
	std::stringstream list(clients);
	for (std::string client; std::getline(list, client, ';');) {
		if (!LoadIntoGame(game.hProcess, client)) {
			printf("can't load %s\n", client.c_str());
			TerminateProcess(game.hProcess, 5);
			return 5;
		}
	}
	ResumeThread(game.hThread);
	printf("game started, process %lu\n", game.dwProcessId);
	fflush(stdout);

	Sleep(2500); // Until the exe has unpacked itself and the mods are loaded
	DWORD result = 5;
	if (!LoadIntoGame(game.hProcess, dll))
		printf("the test runner wasn't loaded\n");
	else if (WaitForSingleObject(game.hProcess, atoi(argv[3]) * 1000) == WAIT_OBJECT_0)
		GetExitCodeProcess(game.hProcess, &result);
	else {
		printf("time limit\n");
		result = 4;
	}
	TerminateProcess(game.hProcess, result);
	WaitForSingleObject(game.hProcess, 20000);
	return int(result);
}
