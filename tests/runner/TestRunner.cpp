// Runs a text file with test commands inside the game, see tests/run.ps1. It starts a new game without any input.
//
// Places and camera (units and radians, the camera looks at the horizon a bit downwards)
//   place NAME                          One of PLACES below
//   place X Y [UP DIRECTION DOWN]       Somewhere else
//   interior AREA X Y Z [UP DIRECTION DOWN]         Inside of a building, Z is the floor
//                                       Gyms only after "mission 1", otherwise the game has no free script left after a moment and crashes
//   look DIRECTION [UP DOWN]            Turns the camera there
//   approach NAME [DISTANCE SPEED]      Comes from further away, as if somebody was driving
//   fly NAME DIRECTION SPEED SECONDS MEASUREMENT    Measures while flying above the ground
// World
//   time HOURS [MINUTES]                Stays like that. Default: 12
//   weather NUMBER                      Stays like that. Default: 1, sunny
//   timescale FACTOR                    0 = everything stands still, for pictures that can be compared
//   quality 0-3                         Of the effects, like in the menu. Without this it is the one of the player
//   mission 0|1                         The game thinks that a mission is running
//   traffic PEDS CARS                   Times the normal amount. Default: 0 0
//   gunfight COUNT WEAPON [DISTANCE]    Peds shoot in front of the camera, until "gunfight 0". That also tells how many shots there were
//   shooter X Y TARGETX TARGETY TARGETZ WEAPON      One more ped that shoots
//   walker WEAPON [DISTANCE]            One more that shoots while walking from left to right through the picture
//   driveby WEAPON [SPEED DISTANCE]     A car drives through the picture from left to right, a passenger shoots. It gets there after 2-3 seconds
//   ceasefire                           All of them only aim
//   player WEAPON TARGETX TARGETY TARGETZ           The player shoots
//   aim WEAPON                          The player aims like somebody who plays, with the camera of the game: first person with a launcher. Until "aim 0"
//   effects NAME COUNT                  Checks how many effects of effects.fxp with this name exist now, and tells where. COUNT can be "some"
//   fire                                Presses the fire button while aiming
// Settings
//   ini KEY=VALUE ...                   Changes the ini and reloads it. !KEY removes the line, SECTION/KEY=VALUE also adds one
//   set VARIABLE VALUE                  A variable of MixSets, needs MIXSETS_TEST_PDB. Or a float of the game, like 0x8D132C
//   get VARIABLE ...
//   write MODULE+OFFSET BYTE ...        Changes code of the game or of a mod in memory, for experiments. All in hex
// Savegames. They use slot 8, and fail if there is one already
//   save, load, newgame
// Results
//   wait SECONDS, settle [SECONDS]      Settle: until nothing is loaded or created anymore, but not longer than this
//   alttab [SECONDS]                    Another window is in the foreground. Without window mods, Direct3D loses its device by that
//   freeze SECONDS                      The whole game stands still, also its network. A server drops the player after some seconds, then the game
//                                       has to connect again
//   shot NAME[.png]                     Picture, a .jpg without ending
//   measure NAME SECONDS                Frame times in milliseconds
//   profile NAME SECONDS                For tests/profile.py
//   lists NAME                          How many objects, draw calls etc. there are
//   memory                              Checks all heaps of the game and the mods for damage, long before that crashes the game
//   guard [MEGABYTES]                   "memory" also shows who frees memory twice or writes to freed memory, in MixSets or another mod.
//                                       Keeps so much of it, default: 96. Slow while loading
//   pools                               How full the lists of the game are. It crashes without a message when some of them have no space left
//   hide DISTANCE                       Procedural objects further away exist, but aren't drawn. 0 = off
//   objects NAME [anysize]              Remembers all procedural objects, and writes them into a file. Checks their sizes, the ones
//                                       of the original game can be wrong
//   same NAME1 NAME2 DISTANCE [solid]   Checks if they are the same within this distance to the camera. Solid: only those with collision
//   differ NAME1 NAME2 [solid]          Checks if there are others within 100 units, so that "same" means something
//   expect VARIABLE VALUE               Checks it
//   say TEXT
//   repeat COUNT ... end

#include "Game.h"
#include "HeapGuard.h"
#include "IniFile.h"
#include "Measure.h"
#include "ProcObjectSet.h"
#include "Profiler.h"
#include "Screenshot.h"
#include "Symbols.h"
#include <psapi.h>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>

namespace {
	struct Place {
		const char* name;
		float x, y, up, direction, down;
	};
	constexpr Place PLACES[] = {
		{ "woods", -600, -2100, 14, 1.05f, 8 }, { "flint", -1000, -2600, 14, 1.05f, 8 }, { "desert", -400, 2300, 12, 5.24f, 8 },
		{ "sand", 200, 1000, 12, 3.14f, 8 }, { "mountain", -2250, -1750, 18, 1.05f, 14 }, { "city", 1500, -1650, 25, 0.8f, 8 },
		{ "grass", -400, -1400, 3, 1.6f, 8 } // Of plants.dat
	};

	struct World {
		int hours = 12, minutes = 0, weather = 1;
		float timeScale = 1.0f;
		float peds = 0.0f, cars = 0.0f;
		bool isOnMission = false;
	} world;

	volatile bool isReady = false; // The test controls the player
	volatile bool isLoading = false; // A savegame
	volatile double lastFrame = 0.0;
	Vector ground = {};
	Place view = {};

	// 0 = low, 3 = very high. There is no grass with low
	int& EffectsQuality() { return At<int>(0xA9AE00 + 0x54); }

	// ---- Every frame

	struct {
		bool isOn = false;
		float speed = 0.0f, direction = 0.0f;
		Vector position = {};
	} flight;

	void Fly(float seconds) {
		const Vector forward = { std::cos(flight.direction), std::sin(flight.direction), 0.0f };
		flight.position = flight.position + forward * (flight.speed * seconds);
		const float bottom = (std::max)(Game::GroundZ(flight.position.x, flight.position.y), 1.0f);
		const float step = 40.0f * seconds;
		flight.position.z = (std::max)(flight.position.z + std::clamp(bottom + 14.0f - flight.position.z, -step, step), bottom + 4.0f);
		Game::Teleport(Game::Player(), flight.position);
		const Vector eye = flight.position + Vector{ 0, 0, 6 };
		Game::AimCamera(eye, eye + forward * 60.0f + Vector{ 0, 0, -8 });
	}

	// ---- Buttons of the player

	bool isAiming = false, isFiring = false;
	uintptr_t originalPads;

	void __cdecl UpdatePads() {
		reinterpret_cast<void(__cdecl*)()>(originalPads)();
		if (!isAiming)
			return;
		const uintptr_t pad = 0xB73458;
		At<short>(pad + 0x10A) = 0; // The mode decides which button does what
		At<short>(pad + 0x0C) = 255;
		At<short>(pad + 0x22) = isFiring ? 255 : 0;
	}

	std::vector<std::pair<int, int>> armed; // Peds and their weapons
	std::vector<int> cars;
	float carSpeed = 0.0f;

	void KeepWorld() {
		At<uint8_t>(0xBA6794) = 0; // No frame limiter, and no vsync
		At<uint8_t>(0xB70153) = uint8_t(world.hours);
		At<uint8_t>(0xB70152) = uint8_t(world.minutes);
		for (uintptr_t address : { 0xC81318, 0xC8131C, 0xC81320 }) // Forced, new and old weather
			At<short>(address) = short(world.weather);
		At<float>(0xC8130C) = 1.0f;
		At<float>(0xB7CB64) = world.timeScale;
		Game::MissionFlag() = world.isOnMission;
		if (const uintptr_t player = Game::Player()) {
			At<float>(player + 0x540) = 100.0f;
			if (const uintptr_t wanted = At<uintptr_t>(At<uintptr_t>(player + 0x480)))
				At<int>(wanted) = At<int>(wanted + 0x2C) = 0;
		}
	}

	// A speedometer script changes the address of this number to one of its own variables, and the game crashes when the script is gone
	void RestoreTextSize() {
		const uintptr_t textSize = 0x85950C;
		if (At<uintptr_t>(0x58AE52) != textSize)
			WriteCode(0x58AE52, &textSize, sizeof(textSize));
	}

	uintptr_t originalFrame, originalShow, originalVisibility;

	void __cdecl Frame(void* parameter) {
		static double last = 0.0;
		const double now = Milliseconds();
		const float seconds = last > 0.0 ? float(now - last) / 1000.0f : 0.0f;
		last = lastFrame = now;
		Profiler::thread = GetCurrentThreadId();
		Profiler::stackTop = reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
		FrameTimes::OnFrameStart();
		At<float>(0x8D2530) = world.peds; // Also while a savegame is loaded, nothing grows where somebody stands
		At<float>(0x8A5B20) = world.cars;
		if (isLoading)
			RestoreTextSize();
		if (isReady) {
			ProcObjectSet::OnFrame();
			KeepWorld();
			if (flight.isOn)
				Fly(seconds);
			for (int car : cars)
				Game::Command(0x4BA, { car, carSpeed });
		}
		GpuTimer::OnFrameStart();
		reinterpret_cast<void(__cdecl*)(void*)>(originalFrame)(parameter);
	}

	void* __cdecl ShowFrame(void* raster, void* window, unsigned flags) {
		Screenshot::OnPresent();
		GpuTimer::OnFrameEnd();
		const double start = Milliseconds();
		void* const result = reinterpret_cast<void*(__cdecl*)(void*, void*, unsigned)>(originalShow)(raster, window, flags);
		FrameTimes::waitTime += Milliseconds() - start;
		return result;
	}

	float hideDistance = 0.0f;

	int __cdecl Visibility(uintptr_t entity, float* distance) {
		if (hideDistance > 0.0f && At<uint32_t>(entity + 0x1C) & 0x4000000 && Distance(Game::Position(entity), Game::CameraPosition()) > hideDistance)
			return 0;
		return reinterpret_cast<int(__cdecl*)(uintptr_t, float*)>(originalVisibility)(entity, distance);
	}

	// ---- Draw calls

	int drawCalls, primitives;

	template<int INDEX, class... Parameters>
	struct DrawCounter {
		using Function = HRESULT(__stdcall*)(void*, Parameters...);
		static inline Function original;

		static HRESULT __stdcall Call(void* device, Parameters... parameters) {
			++drawCalls;
			return original(device, parameters...);
		}

		static void Install(bool on) {
			void** const table = At<void**>(At<uintptr_t>(0xC97C28));
			if (on)
				original = reinterpret_cast<Function>(table[INDEX]);
			void* const function = on ? reinterpret_cast<void*>(Call) : reinterpret_cast<void*>(original);
			WriteCode(reinterpret_cast<uintptr_t>(&table[INDEX]), &function, sizeof(function));
		}
	};

	int CountDrawCalls() {
		const auto install = [](bool on) {
			DrawCounter<81, int, UINT, UINT>::Install(on);
			DrawCounter<82, int, INT, UINT, UINT, UINT, UINT>::Install(on);
			DrawCounter<83, int, UINT, const void*, UINT>::Install(on);
			DrawCounter<84, int, UINT, UINT, UINT, const void*, int, const void*, UINT>::Install(on);
		};
		int first = 0, last = 0;
		GameThread::Run([&] { install(true); drawCalls = 0; first = At<int>(0xB7CB4C); });
		Sleep(200);
		GameThread::Run([&] { install(false); last = At<int>(0xB7CB4C); });
		return drawCalls / (std::max)(last - first, 1);
	}

	// Number of used and of all places in the pools and stores of the game
	std::string Pools(bool isOnlyFull) {
		struct Pool {
			void* objects;
			const uint8_t* flags; // 0x80 = free
			int size;
		};
		constexpr struct { const char* name; uintptr_t address; } pools[] = {
			{ "singleLinks", 0xB74484 }, { "doubleLinks", 0xB74488 }, { "entryInfos", 0xB7448C }, { "peds", 0xB74490 }, { "vehicles", 0xB74494 }, { "buildings", 0xB74498 },
			{ "objects", 0xB7449C }, { "dummies", 0xB744A0 }, { "collisionModels", 0xB744A4 }, { "tasks", 0xB744A8 }, { "events", 0xB744AC }, { "pointRoutes", 0xB744B0 },
			{ "patrolRoutes", 0xB744B4 }, { "nodeRoutes", 0xB744B8 }, { "taskAllocators", 0xB744BC }, { "pedIntelligence", 0xB744C0 }, { "pedAttractors", 0xB744C4 },
			{ "textureFiles", 0xC8800C }, { "collisionFiles", 0x965560 }, { "placementFiles", 0x8E3FB0 },
		};
		std::string text;
		for (const auto& [name, address] : pools) {
			const Pool* const pool = At<Pool*>(address);
			if (!pool || !pool->flags)
				continue;
			const int used = int(std::count_if(pool->flags, pool->flags + pool->size, [](uint8_t flag) { return !(flag & 0x80); }));
			if (used == pool->size || !isOnlyFull)
				text += std::string(" ") + name + "=" + std::to_string(used) + "/" + std::to_string(pool->size);
		}
		return text;
	}

	// ---- Starting, and the end

	LONG CALLBACK OnException(EXCEPTION_POINTERS* exception) {
		static int count = 0;
		const DWORD code = exception->ExceptionRecord->ExceptionCode;
		const bool isCrash = code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_INT_DIVIDE_BY_ZERO || code == EXCEPTION_STACK_OVERFLOW || code == EXCEPTION_ILLEGAL_INSTRUCTION
			|| code == 0xC0000409 || code == 0xC0000374;
		const uintptr_t address = reinterpret_cast<uintptr_t>(exception->ExceptionRecord->ExceptionAddress);
		const bool isNormal = !isReady && address == 0x6FAAE0; // The game handles these while it loads
		if (!isCrash || isNormal || ++count > 10)
			return EXCEPTION_CONTINUE_SEARCH;

		const CONTEXT& c = *exception->ContextRecord;
		Output::Write("exception %08X, memory %08X, eax %08X ebx %08X ecx %08X edx %08X esi %08X edi %08X ebp %08X\n  ", unsigned(code),
			unsigned(exception->ExceptionRecord->ExceptionInformation[1]), c.Eax, c.Ebx, c.Ecx, c.Edx, c.Esi, c.Edi, c.Ebp);
		if (code != EXCEPTION_STACK_OVERFLOW)
			Profiler::PrintStack(address, c.Esp);
		if (const std::string full = Pools(true); !full.empty())
			Output::Write("  no space left:%s\n", full.c_str());

		// Other mods may handle their own
		const std::string where = Profiler::Where(address);
		const bool isInGame = where.find('+') == std::string::npos;
		if (isReady && (isInGame || where.starts_with("?") || where.starts_with("MixSets") || where.starts_with("TestRunner") || count > 5)) {
			Output::Write("CRASH\n");
			EndGame(3);
		}
		return EXCEPTION_CONTINUE_SEARCH;
	}

	// Like the one of CrashInfo.SA.asi
	void EndIfMessageBoxIsOpen() {
		EnumWindows([](HWND window, LPARAM) -> BOOL {
			DWORD process;
			GetWindowThreadProcessId(window, &process);
			char title[200] = "", kind[64] = "";
			GetWindowTextA(window, title, sizeof(title));
			GetClassNameA(window, kind, sizeof(kind));
			if (process == GetCurrentProcessId() && IsWindowVisible(window) && window != GameThread::window && (strcmp(kind, "#32770") == 0 || strstr(title, "Crash"))) {
				Output::Write("CRASH, a window was opened: %s\n", title);
				EndGame(3);
			}
			return TRUE;
		}, 0);
	}

	DWORD WINAPI WatchForHangs(void*) {
		for (;;) {
			Sleep(1000);
			EndIfMessageBoxIsOpen();
			if (isReady && lastFrame > 0.0 && Milliseconds() - lastFrame > 40'000.0) {
				Output::Write("HANG ");
				Profiler::PrintStack(Profiler::thread);
				EndGame(3);
			}
		}
	}

	bool WaitUntilPlaying(double seconds, const std::function<bool()>& condition = [] { return true; }) {
		int calm = 0;
		for (const double end = Milliseconds() + seconds * 1000.0; calm < 10 && Milliseconds() < end; Sleep(100)) {
			bool ok = false;
			GameThread::Run([&] { ok = condition() && Game::IsPlaying(); });
			calm = ok ? calm + 1 : 0;
		}
		return calm >= 10;
	}

	bool IsAtStart() {
		if (Game::IsMenuOpen())
			At<uint8_t>(Game::MENU + 0x32) = 1; // It is still open while the loading tune plays
		const Vector position = Game::Player() ? Game::Position(Game::Player()) : Vector();
		return std::fabs(position.x - 2240) < 60 && std::fabs(position.y + 1262) < 60;
	}

	// A line for an .ide file that doesn't exist crashes the game. That isn't what we test, so it gets an empty file
	void* (__cdecl* originalOpen)(const char*, const char*);

	void* __cdecl OpenObjectTypes(const char* path, const char* mode) {
		if (void* const file = originalOpen(path, mode))
			return file;
		Output::Write("the game can't find %s, continues without it\n", path);
		return originalOpen("NUL", mode);
	}

	class SkipCutscenes {
	public:
		SkipCutscenes() { memcpy(original, FUNCTION, 3); WriteCode(reinterpret_cast<uintptr_t>(FUNCTION), "\xB0\x01\xC3", 3); } // return true
		~SkipCutscenes() { WriteCode(reinterpret_cast<uintptr_t>(FUNCTION), original, 3); }
	private:
		static inline void* const FUNCTION = reinterpret_cast<void*>(0x4D5D10);
		uint8_t original[3];
	};

	// SA-MP starts the game and joins the server by itself
	bool StartOnline() {
		while (At<int>(0xC8D4C0) != 9)
			Sleep(100);
		Sleep(1000);
		return GameThread::FindWindowOfGame() && WaitUntilPlaying(60.0);
	}

	// Without keys and clicks: the menu would select whatever is under the mouse
	bool StartGame() {
		if (GetModuleHandleA("samp.dll"))
			return StartOnline();
		int& state = At<int>(0xC8D4C0);
		int lastState = -1;
		const double start = Milliseconds(), end = start + 90'000.0;
		const auto waitFor = [&](int wanted) {
			while (state != wanted && Milliseconds() < end) {
				if (state != lastState)
					Output::Write("%.1f s: state %d\n", (Milliseconds() - start) / 1000.0, state);
				lastState = state;
				if (state == 2 || state == 4) // The movies
					++state;
				Sleep(20);
			}
			return state == wanted;
		};
		if (!waitFor(7))
			return false;
		Sleep(800);
		if (!GameThread::FindWindowOfGame())
			return false;
		const SkipCutscenes skip;
		GameThread::Run([] {
			At<uint8_t>(0xB72910) = 0;
			reinterpret_cast<void(__thiscall*)(uintptr_t)>(0x573330)(Game::MENU);
			reinterpret_cast<void(__thiscall*)(uintptr_t)>(0x576B70)(Game::MENU);
		});
		return waitFor(9) && WaitUntilPlaying(60.0, IsAtStart);
	}

	// ---- Commands

	using Words = std::vector<std::string>;

	float Number(const Words& words, size_t index, float missing = 0.0f) {
		return index < words.size() ? float(atof(words[index].c_str())) : missing;
	}

	const Place* FindPlace(const std::string& name) {
		for (const Place& place : PLACES) {
			if (name == place.name)
				return &place;
		}
		return nullptr;
	}

	Place ReadPlace(const Words& words) {
		if (const Place* const place = FindPlace(words.at(1)))
			return *place;
		return { "here", Number(words, 1), Number(words, 2), Number(words, 3, 10.0f), Number(words, 4), Number(words, 5, 6.0f) };
	}

	void Look() {
		GameThread::Run([] {
			const Vector eye = ground + Vector{ 0, 0, view.up };
			Game::AimCamera(eye, eye + Vector{ 100 * std::cos(view.direction), 100 * std::sin(view.direction), -view.down });
		});
	}

	void SetArea(int area) {
		Game::Command(0x4BB, { area });
		Game::Command(0x860, { Game::Command(0x1F5, { 0 }, true), area });
	}

	void GoInside(int area, Vector floor, const Place& place) {
		view = place;
		ground = floor;
		GameThread::Run([&] {
			flight.isOn = false;
			SetArea(area);
			Game::LoadScene(floor);
			Game::Teleport(Game::Player(), floor + Vector{ 0, 0, 1.0f });
		});
		Look();
	}

	void GoTo(const Place& place) {
		view = place;
		GameThread::Run([&] {
			flight.isOn = false;
			if (At<int>(0xB72914))
				SetArea(0);
			Game::Teleport(Game::Player(), { place.x, place.y, 300 });
			Game::LoadScene({ place.x, place.y, 0 });
		});
		float z = 0.0f;
		for (int i = 0; i < 50 && z <= 0.0f; ++i) { // The collision is loaded some frames later
			Sleep(60);
			GameThread::Run([&] { z = Game::GroundZ(place.x, place.y); });
		}
		ground = { place.x, place.y, z };
		GameThread::Run([] { Game::Teleport(Game::Player(), ground + Vector{ 0, 0, 1.2f }); });
		Look();
	}

	void Settle(float seconds) {
		int last = -1;
		double calmSince = Milliseconds();
		for (const double end = Milliseconds() + seconds * 1000.0; Milliseconds() < end; Sleep(50)) {
			int count = 0, requested = 0;
			GameThread::Run([&] { count = ProcObjectSet::Count(); requested = At<int>(0x8E4CB8); });
			if (count != last || requested > 0)
				calmSince = Milliseconds();
			else if (Milliseconds() - calmSince > 1000.0)
				return;
			last = count;
		}
	}

	std::string AvailableDistance() {
		static const Symbols::Variable variable = Symbols::Find("availableDistance");
		char text[64] = "";
		if (variable.address)
			snprintf(text, sizeof(text), " availableDistance=%.3f", Symbols::Get(variable));
		return text;
	}

	void Measure(const std::string& name, float seconds) {
		FrameTimes::Start();
		Sleep(DWORD(seconds * 1000.0f));
		FrameTimes::Stop(name);
		GameThread::Run([] {
			Output::Write(" objects=%d visible=%d%s\n", ProcObjectSet::Count(), At<int>(0xB76844), AvailableDistance().c_str());
		});
	}

	void Lists(const std::string& name) {
		const int calls = CountDrawCalls();
		GameThread::Run([&] {
			int triangles = 0, entities = 0, grassTriangles = 0, tufts = 0;
			for (int list = 0; list < 4; ++list) {
				for (uintptr_t t = At<uintptr_t>(0xC03988 + 4 * list); t && triangles < 100'000; t = At<uintptr_t>(t + 0x4C)) {
					++triangles;
					const uint16_t* const counts = &At<uint16_t>(t + 0x40); // For each of the three kinds
					tufts += counts[0] + counts[1] + counts[2];
					grassTriangles += counts[0] + counts[1] + counts[2] > 0;
				}
			}
			for (uintptr_t e = At<uintptr_t>(0xC0399C); e && entities < 100'000; e = At<uintptr_t>(e + 0xC))
				++entities;
			const ProcObjectSet set = ProcObjectSet::Read();
			const int dynamic = int(std::count_if(set.objects.begin(), set.objects.end(), [](const auto& o) { return o.isDynamic; }));
			size_t freeMemory = 0, largest = 0;
			MEMORY_BASIC_INFORMATION memory;
			for (uintptr_t a = 0x10000; VirtualQuery(reinterpret_cast<void*>(a), &memory, sizeof(memory)) && a + memory.RegionSize > a; a += memory.RegionSize) {
				if (memory.State == MEM_FREE) {
					freeMemory += memory.RegionSize;
					largest = (std::max)(largest, size_t(memory.RegionSize));
				}
			}
			PROCESS_MEMORY_COUNTERS_EX used = { sizeof(used) };
			GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&used), sizeof(used));
			Output::Write("lists name=%s objects=%d within100=%d within150=%d within250=%d dynamic=%d slopeMatrices=%d temporaryObjects=%d triangles=%d grassTriangles=%d tufts=%d mapModels=%d visible=%d drawCalls=%d "
				"streaming=%uMB private=%uMB freeAddresses=%uMB largestFree=%uMB%s\n",
				name.c_str(), int(set.objects.size()), set.CountWithin(100), set.CountWithin(150), set.CountWithin(250), dynamic, At<int>(0xBB7CB0), At<uint16_t>(0xBB4A70), triangles, grassTriangles, tufts, entities,
				At<int>(0xB76844), calls, At<unsigned>(0x8E4CB4) >> 20, unsigned(used.PrivateUsage >> 20), unsigned(freeMemory >> 20), unsigned(largest >> 20), AvailableDistance().c_str());
		});
	}

	void Freeze(float seconds) {
		std::vector<HANDLE> threads;
		const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
		THREADENTRY32 entry = { sizeof(entry) };
		for (BOOL isFound = Thread32First(snapshot, &entry); isFound; isFound = Thread32Next(snapshot, &entry)) {
			if (entry.th32OwnerProcessID == GetCurrentProcessId() && entry.th32ThreadID != GetCurrentThreadId()) {
				if (const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, entry.th32ThreadID))
					threads.push_back(thread);
			}
		}
		CloseHandle(snapshot);
		// Nothing here may need memory: one of the threads could have the lock of the heap
		for (HANDLE thread : threads)
			SuspendThread(thread);
		Sleep(DWORD(seconds * 1000.0f));
		for (HANDLE thread : threads)
			ResumeThread(thread);
		for (HANDLE thread : threads)
			CloseHandle(thread);
	}

	void AltTab(float seconds) {
		char path[MAX_PATH] = "";
		GetModuleFileNameA(GetModuleHandleA("TestRunner.dll"), path, MAX_PATH);
		const std::string launcher = std::string(path).substr(0, std::string(path).rfind('\\')) + "\\Launcher.exe";
		std::string command = '"' + launcher + "\" --other-window " + std::to_string(int(seconds * 1000.0f)) + ' ' + std::to_string(reinterpret_cast<uintptr_t>(GameThread::window));
		STARTUPINFOA startup = { sizeof(startup) };
		PROCESS_INFORMATION other = {};
		DWORD result = 1;
		if (CreateProcessA(launcher.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &other)) {
			AllowSetForegroundWindow(other.dwProcessId);
			WaitForSingleObject(other.hProcess, 60'000);
			GetExitCodeProcess(other.hProcess, &result);
			CloseHandle(other.hThread);
			CloseHandle(other.hProcess);
		}
		const bool isPlaying = WaitUntilPlaying(20.0, [] {
			if (Game::IsMenuOpen())
				At<uint8_t>(Game::MENU + 0x32) = 1; // The game pauses
			return true;
		});
		Output::Check(!result && isPlaying && GetForegroundWindow() == GameThread::window, "alttab");
		const D3DPRESENT_PARAMETERS& screen = At<D3DPRESENT_PARAMETERS>(0xC9C040);
		Output::Write("after alttab: %ux%u, windowed %d\n", screen.BackBufferWidth, screen.BackBufferHeight, screen.Windowed);
	}

	std::string Dump(const void* data, size_t size) {
		std::string text;
		char hex[4];
		const auto* bytes = static_cast<const uint8_t*>(data);
		for (size_t i = 0; i < size; ++i) {
			snprintf(hex, sizeof(hex), "%02X ", bytes[i]);
			text += hex;
		}
		for (size_t i = 0; i < size; ++i)
			text += bytes[i] >= ' ' && bytes[i] < 127 ? char(bytes[i]) : '.';
		return text;
	}

	// The last block in front of the damage is often the one which was too short
	void CheckMemory() {
		static HANDLE heaps[512];
		const DWORD count = (std::min)(GetProcessHeaps(DWORD(std::size(heaps)), heaps), DWORD(std::size(heaps)));
		int damaged = 0;
		for (DWORD i = 0; i < count; ++i) {
			if (HeapValidate(heaps[i], 0, nullptr))
				continue;
			++damaged;
			PROCESS_HEAP_ENTRY entry = {}, last = {};
			while (HeapWalk(heaps[i], &entry))
				last = entry;
			Output::Write("heap %p%s is damaged behind block %p, %lu bytes\n", heaps[i], heaps[i] == GetProcessHeap() ? " (of the process)" : "", last.lpData, last.cbData);
			if (last.lpData && last.cbData) {
				const size_t size = (std::min)(size_t(last.cbData), size_t(48));
				Output::Write("  begins with %s\n  ends with   %s\n  behind it   %s\n", Dump(last.lpData, size).c_str(), Dump(static_cast<char*>(last.lpData) + last.cbData - size, size).c_str(),
					Dump(static_cast<char*>(last.lpData) + last.cbData, 32).c_str());
			}
		}
		int errors = 0;
		GameThread::Run([&] { errors = HeapGuard::Check(); });
		Output::Check(!damaged && !errors, "memory, " + std::to_string(count) + " heaps" + (errors ? ", " + std::to_string(errors) + " errors with freed memory" : ""));
	}

	// ---- Ini

	// Types the cheat of the ini
	bool ReloadIni() {
		std::string cheat = IniFile().Get("ReloadCommand");
		if (cheat.empty())
			return false;
		std::reverse(cheat.begin(), cheat.end());
		char* const typed = reinterpret_cast<char*>(0x969110);
		GameThread::Run([&] { strcpy_s(typed, 30, cheat.c_str()); });
		for (int i = 0; i < 100; ++i) {
			Sleep(50);
			if (!typed[0]) {
				Sleep(100);
				return true;
			}
		}
		return false;
	}

	bool ChangeIni(const std::vector<std::string>& changes) {
		IniFile ini;
		for (const std::string& change : changes) {
			if (!ini.Change(change))
				Output::Check(false, "the ini has no line for " + change);
		}
		ini.Save();
		return ReloadIni();
	}

	// ---- Peds

	std::vector<int> shooters;

	int WeaponModel(int weapon) {
		const uintptr_t info = reinterpret_cast<uintptr_t(__cdecl*)(int, int)>(0x743C60)(weapon, 1);
		return At<int>(info + 0xC);
	}

	void LoadModels(std::initializer_list<int> models) {
		for (int model : models)
			Game::Command(0x247, { model });
		Game::Command(0x38B, {});
	}

	constexpr int AMMO = 24000; // With more, the game doesn't count it

	void Arm(int ped, int weapon) {
		LoadModels({ WeaponModel(weapon) });
		Game::Command(0x1B2, { ped, weapon, AMMO });
		Game::Command(0x1B9, { ped, weapon });
		armed.emplace_back(ped, weapon);
	}

	void Shoot(int ped, int weapon, Vector target) {
		Arm(ped, weapon);
		Game::Command(0x2E2, { ped, 100 });
		Game::Command(0x7DD, { ped, 100 });
		Game::Command(0x668, { ped, target.x, target.y, target.z, 10'000'000 });
	}

	constexpr int PED_MODEL = 7;

	void KeepCalm(int ped) {
		Game::Command(0x2AB, { ped, 1, 1, 1, 1, 1 }); // Can't be hurt
		Game::Command(0x60B, { ped, 0x10006 }); // Doesn't react to anything (m_empty.ped), with others he ducks as soon as somebody shoots
		shooters.push_back(ped);
	}

	int AddPed(float x, float y) {
		LoadModels({ PED_MODEL });
		const int area = At<int>(0xB72914);
		const int ped = Game::Command(0x9A, { 4, PED_MODEL, x, y, area ? ground.z : Game::GroundZ(x, y) }, true);
		Game::Command(0x860, { ped, area });
		KeepCalm(ped);
		return ped;
	}

	void AddShooter(float x, float y, Vector target, int weapon) {
		Shoot(AddPed(x, y), weapon, target);
	}

	Vector InPicture(float distance, float right) {
		const Vector forward = { std::cos(view.direction), std::sin(view.direction), 0 };
		return ground + forward * distance + Vector{ forward.y, -forward.x, 0 } * right;
	}

	void AddWalker(int weapon, float distance) {
		const Vector start = InPicture(distance, -distance * 0.7f), end = InPicture(distance, 60.0f), target = InPicture(distance + 25.0f, 0.0f);
		const int victim = AddPed(target.x, target.y), ped = AddPed(start.x, start.y);
		Shoot(ped, weapon, target);
		Game::Command(0x637, { ped, end.x, end.y, Game::GroundZ(end.x, end.y), 4, 0.5f, 0.5f, victim });
	}

	void AddCar(int weapon, float speed, float distance) {
		constexpr int CAR_MODEL = 567;
		LoadModels({ CAR_MODEL, PED_MODEL, WeaponModel(weapon) });
		// The passenger sits on the side of the camera. He needs some time before he shoots, so the car starts outside of the picture
		const Vector start = InPicture(distance, -distance - 2.0f * speed), target = InPicture(-20.0f, 10.0f);
		const int car = Game::Command(0xA5, { CAR_MODEL, start.x, start.y, Game::GroundZ(start.x, start.y) + 1.0f }, true);
		Game::Command(0x175, { car, view.direction * 57.29578f - 180.0f });
		KeepCalm(Game::Command(0x129, { car, 4, PED_MODEL }, true));
		const int ped = Game::Command(0x1C8, { car, 4, PED_MODEL, 0 }, true);
		KeepCalm(ped);
		Arm(ped, weapon);
		Game::Command(0x713, { ped, -1, -1, target.x, target.y, target.z, 500.0f, 8, 1, 100 });
		carSpeed = speed;
		cars.push_back(car);
	}

	void Aim(int weapon) {
		GameThread::Run([&] {
			isAiming = weapon != 0;
			if (!isAiming)
				return;
			const int player = Game::Command(0x1F5, { 0 }, true);
			Game::Command(0x173, { player, view.direction * 57.29578f - 90.0f });
			LoadModels({ WeaponModel(weapon) });
			Game::Command(0x1B2, { player, weapon, 100 }); // Not with Arm, its shots aren't counted
			Game::Command(0x1B9, { player, weapon });
			Game::Command(0x2EB, {});
			Game::Command(0x373, {}); // Camera behind the player
		});
		if (!weapon)
			Look();
	}

	void CheckEffects(const std::string& name, const std::string& expected) {
		int count = 0;
		GameThread::Run([&] {
			const uintptr_t manager = 0xA9AE80;
			const uintptr_t blueprint = reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, const char*)>(0x4A9360)(manager, name.c_str());
			for (uintptr_t effect = At<uintptr_t>(manager + 0x10); blueprint && effect; effect = At<uintptr_t>(effect)) {
				if (At<uintptr_t>(effect + 8) != blueprint)
					continue;
				++count;
				if (const uintptr_t parent = At<uintptr_t>(effect + 0xC)) {
					const Vector at = At<Vector>(parent + 0x30), player = Game::Position(Game::Player()), camera = Game::CameraPosition();
					Output::Write("  %s: %.2f %.2f %.2f from the player, %.2f from the camera\n", name.c_str(), at.x - player.x, at.y - player.y, at.z - player.z, Distance(at, camera));
				}
			}
		});
		Output::Check(expected == "some" ? count > 0 : count == atoi(expected.c_str()), name + "=" + std::to_string(count) + ", expected " + expected);
	}

	// With the same weapon, so it only aims
	void CeaseFire() {
		for (int ped : shooters) {
			const Vector target = InPicture(60.0f, 0.0f);
			Game::Command(0x667, { ped, target.x, target.y, target.z, 10'000'000 });
		}
	}

	void CountShots() {
		int shots = 0;
		for (const auto& [ped, weapon] : armed)
			shots += AMMO - Game::Command(0x41A, { ped, weapon }, true);
		if (!armed.empty())
			Output::Check(shots > 0, "shots=" + std::to_string(shots) + " by " + std::to_string(armed.size()));
		armed.clear();
	}

	void Gunfight(int count, int weapon, float distance) {
		GameThread::Run([&] {
			if (!count) {
				CountShots();
				for (int ped : shooters)
					Game::Command(0x9B, { ped });
				for (int car : cars)
					Game::Command(0xA6, { car });
				shooters.clear();
				cars.clear();
			}
			const Vector forward = { std::cos(view.direction), std::sin(view.direction), 0 }, right = { forward.y, -forward.x, 0 };
			for (int i = 0; i < count; ++i) {
				const Vector at = ground + forward * distance + right * ((i - (count - 1) * 0.5f) * 1.5f);
				AddShooter(at.x, at.y, at + forward * 30.0f + right * 10.0f, weapon);
			}
		});
	}

	// ---- Savegames

	constexpr int SLOT = 7; // GTASAsf8.b

	void Save() {
		char path[MAX_PATH];
		snprintf(path, sizeof(path), "%s%d.b", reinterpret_cast<const char*>(0xC16F18), SLOT + 1);
		static bool isOurs = false;
		if (!isOurs && GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
			Output::Check(false, "slot 8 is used by another savegame");
			return;
		}
		int result = -1;
		GameThread::Run([&] {
			At<uint8_t>(Game::MENU + 0x15F) = SLOT; // CLEO saves its part in cs7.sav then, otherwise it overwrites cs0.sav
			result = reinterpret_cast<int(__thiscall*)(uintptr_t, int)>(0x619060)(0xC17034, SLOT);
		});
		isOurs = !result && GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
		Output::Check(isOurs, "saved");
	}

	void PrepareForLoading() {
		shooters.clear();
		armed.clear();
		cars.clear();
		// Some mods have effects far away. The game forgets them when it starts again, but keeps pointers to them, and crashes later
		reinterpret_cast<void(__thiscall*)(uintptr_t)>(0x4A12D0)(0xA9AE00);
	}

	// Like in the menu
	void Load() {
		isReady = false;
		bool isOpen = false;
		GameThread::Run([] { At<uint8_t>(Game::MENU + 0x33) = 1; });
		for (int i = 0; !isOpen && i < 50; ++i) {
			Sleep(100);
			GameThread::Run([&] { isOpen = Game::IsMenuOpen(); });
		}
		Sleep(700);
		GameThread::Run([] {
			PrepareForLoading();
			isLoading = true;
			At<uint8_t>(0xBA8284) = 0;
			At<uint8_t>(Game::MENU + 0x15F) = SLOT;
			At<uint8_t>(Game::MENU + 0x15D) = 13;
		});
		Sleep(1500);
		const bool isLoaded = isOpen && WaitUntilPlaying(60.0);
		Output::Check(isLoaded, "loaded");
		if (!isLoaded)
			EndGame(1); // Nothing else can be tested anymore
		isLoading = false;
		isReady = true;
	}

	void NewGame() {
		isReady = false;
		const SkipCutscenes skip;
		GameThread::Run([] {
			PrepareForLoading();
			At<uint8_t>(0xBA67A5) = 1;
		});
		Sleep(1500);
		Output::Check(WaitUntilPlaying(60.0, IsAtStart), "new game");
		isReady = true;
	}

	// ---- The scenario

	std::map<std::string, ProcObjectSet> objectSets;

	void Execute(const Words& words) {
		const std::string& command = words[0];
		const auto text = [&](size_t index) { return index < words.size() ? words[index] : std::string(); };

		if (command == "place")
			GoTo(ReadPlace(words));
		else if (command == "interior")
			GoInside(int(Number(words, 1)), { Number(words, 2), Number(words, 3), Number(words, 4) }, { "inside", Number(words, 2), Number(words, 3), Number(words, 5, 1.7f), Number(words, 6), Number(words, 7) });
		else if (command == "look") {
			view.direction = Number(words, 1);
			view.up = Number(words, 2, view.up);
			view.down = Number(words, 3, view.down);
			Look();
		}
		else if (command == "approach") {
			const Place place = ReadPlace({ "place", text(1) });
			const float distance = Number(words, 2, 300.0f), speed = Number(words, 3, 60.0f);
			Place start = place;
			start.x -= distance * std::cos(place.direction);
			start.y -= distance * std::sin(place.direction);
			GoTo(start);
			Settle(5.0f);
			GameThread::Run([&] {
				flight = { true, speed, place.direction, ground + Vector{ 0, 0, 14 } };
			});
			Sleep(DWORD(distance / speed * 1000.0f));
			GoTo(place);
		}
		else if (command == "fly") {
			GoTo(ReadPlace({ "place", text(1) }));
			Settle(8.0f);
			GameThread::Run([&] { flight = { true, Number(words, 3, 70.0f), Number(words, 2), ground + Vector{ 0, 0, 14 } }; });
			Sleep(300);
			Measure(text(5), Number(words, 4, 5.0f));
			GameThread::Run([] { flight.isOn = false; });
		}
		else if (command == "time") {
			world.hours = int(Number(words, 1, 12));
			world.minutes = int(Number(words, 2));
		}
		else if (command == "weather")
			world.weather = int(Number(words, 1, 1));
		else if (command == "timescale")
			world.timeScale = Number(words, 1, 1.0f);
		else if (command == "quality")
			EffectsQuality() = int(Number(words, 1, 3));
		else if (command == "mission")
			world.isOnMission = Number(words, 1) != 0.0f;
		else if (command == "traffic") {
			world.peds = Number(words, 1);
			world.cars = Number(words, 2);
		}
		else if (command == "gunfight")
			Gunfight(int(Number(words, 1)), int(Number(words, 2, 31)), Number(words, 3, 12.0f));
		else if (command == "shooter")
			GameThread::Run([&] { AddShooter(Number(words, 1), Number(words, 2), { Number(words, 3), Number(words, 4), Number(words, 5) }, int(Number(words, 6, 31))); });
		else if (command == "walker")
			GameThread::Run([&] { AddWalker(int(Number(words, 1, 31)), Number(words, 2, 8.0f)); });
		else if (command == "driveby")
			GameThread::Run([&] { AddCar(int(Number(words, 1, 28)), Number(words, 2, 8.0f), Number(words, 3, 12.0f)); });
		else if (command == "ceasefire")
			GameThread::Run(CeaseFire);
		else if (command == "player")
			GameThread::Run([&] { Shoot(Game::Command(0x1F5, { 0 }, true), int(Number(words, 1, 31)), { Number(words, 2), Number(words, 3), Number(words, 4) }); });
		else if (command == "effects")
			CheckEffects(text(1), text(2));
		else if (command == "aim")
			Aim(int(Number(words, 1)));
		else if (command == "fire") {
			isFiring = true;
			Sleep(150);
			isFiring = false;
		}
		else if (command == "ini") {
			if (!ChangeIni(Words(words.begin() + 1, words.end())))
				Output::Check(false, "the ini wasn't reloaded");
		}
		else if (command == "set") {
			const Symbols::Variable variable = Symbols::Find(text(1));
			if (!variable.address)
				Output::Check(false, text(1) + " isn't in the .pdb file");
			GameThread::Run([&] { Symbols::Set(variable, atof(text(2).c_str())); });
		}
		else if (command == "write") {
			const size_t plus = text(1).find('+');
			const auto module = reinterpret_cast<uintptr_t>(GetModuleHandleA(text(1).substr(0, plus).c_str()));
			std::string bytes;
			for (size_t i = 2; i < words.size(); ++i)
				bytes += char(strtoul(words[i].c_str(), nullptr, 16));
			if (!module || plus == std::string::npos)
				Output::Check(false, text(1) + " isn't loaded");
			else
				GameThread::Run([&] { WriteCode(module + strtoul(text(1).c_str() + plus + 1, nullptr, 16), bytes.data(), bytes.size()); });
		}
		else if (command == "get") {
			for (size_t i = 1; i < words.size(); ++i)
				Output::Write("%s = %g\n", words[i].c_str(), Symbols::Get(Symbols::Find(words[i])));
		}
		else if (command == "expect") {
			const double value = Symbols::Get(Symbols::Find(text(1)));
			Output::Check(std::fabs(value - atof(text(2).c_str())) < 0.0001, text(1) + " is " + std::to_string(value) + ", expected " + text(2));
		}
		else if (command == "save")
			Save();
		else if (command == "load")
			Load();
		else if (command == "newgame")
			NewGame();
		else if (command == "wait")
			Sleep(DWORD(Number(words, 1, 1.0f) * 1000.0f));
		else if (command == "settle")
			Settle(Number(words, 1, 12.0f));
		else if (command == "freeze")
			Freeze(Number(words, 1));
		else if (command == "alttab")
			AltTab(Number(words, 1, 3.0f));
		else if (command == "shot") {
			const std::string name = text(1).ends_with(".png") ? text(1) : text(1) + ".jpg";
			if (!Screenshot::Take(Output::folder + "\\" + name))
				Output::Check(false, "picture " + name);
		}
		else if (command == "measure")
			Measure(text(1), Number(words, 2, 5.0f));
		else if (command == "profile") {
			Profiler::Run(text(1), Number(words, 2, 10.0f));
			Symbols::SaveFunctions(Output::folder + "\\MixSets.functions.tsv");
		}
		else if (command == "lists")
			Lists(text(1));
		else if (command == "guard")
			GameThread::Run([&] { Output::Check(HeapGuard::Start(size_t(Number(words, 1, 96.0f))), "guard"); });
		else if (command == "memory")
			CheckMemory();
		else if (command == "pools")
			GameThread::Run([] { Output::Write("pools%s\n", Pools(false).c_str()); });
		else if (command == "hide")
			GameThread::Run([&] {
				if (!originalVisibility)
					originalVisibility = RedirectCall(0x554937, reinterpret_cast<void*>(Visibility));
				hideDistance = Number(words, 1);
			});
		else if (command == "objects") {
			ProcObjectSet& set = objectSets[text(1)];
			GameThread::Run([&] { set = ProcObjectSet::Read(); });
			set.Save(Output::folder + "\\objects_" + text(1) + ".txt");
			const int wrongSizes = set.CountWrongSizes();
			Output::Check(!wrongSizes || text(2) == "anysize", "objects name=" + text(1) + " count=" + std::to_string(set.objects.size()) + " within100=" + std::to_string(set.CountWithin(100))
				+ " within250=" + std::to_string(set.CountWithin(250)) + " wrongSize=" + std::to_string(wrongSizes));
		}
		else if (command == "same")
			objectSets[text(1)].Compare(objectSets[text(2)], Number(words, 3, 100.0f), text(4) == "solid", true, text(1) + " and " + text(2));
		else if (command == "differ")
			objectSets[text(1)].Compare(objectSets[text(2)], 100.0f, text(3) == "solid", false, text(1) + " and " + text(2));
		else if (command == "say") {
			for (size_t i = 1; i < words.size(); ++i)
				Output::Write("%s%c", words[i].c_str(), i + 1 < words.size() ? ' ' : '\n');
		}
		else
			Output::Check(false, "unknown command " + command);
	}

	std::vector<Words> ReadScenario() {
		char path[MAX_PATH] = "";
		GetEnvironmentVariableA("MIXSETS_TEST_SCENARIO", path, MAX_PATH);
		std::ifstream file(path);
		std::vector<Words> result;
		std::vector<std::pair<size_t, int>> loops;
		for (std::string line; std::getline(file, line);) {
			Words words;
			std::stringstream stream(line.substr(0, line.find('#')));
			for (std::string word; stream >> std::quoted(word);)
				words.push_back(word);
			if (words.empty())
				continue;
			if (words[0] == "repeat")
				loops.push_back({ result.size(), int(Number(words, 1, 1)) });
			else if (words[0] == "end" && !loops.empty()) {
				const auto [begin, count] = loops.back();
				loops.pop_back();
				const std::vector<Words> body(result.begin() + begin, result.end());
				for (int i = 1; i < count; ++i)
					result.insert(result.end(), body.begin(), body.end());
			}
			else
				result.push_back(words);
		}
		return result;
	}

	DWORD WINAPI Main(void*) {
		CreateThread(nullptr, 0, WatchForHangs, nullptr, 0, nullptr);
		originalOpen = reinterpret_cast<decltype(originalOpen)>(RedirectCall(0x5B8428, reinterpret_cast<void*>(OpenObjectTypes)));
		const std::vector<Words> scenario = ReadScenario();
		if (!StartGame()) {
			Output::Write("FAIL the game didn't start, state %d\n", At<int>(0xC8D4C0));
			EndGame(5);
		}
		GameThread::Run([] {
			PhaseTimers::Install();
			originalShow = RedirectCall(0x745265, reinterpret_cast<void*>(ShowFrame));
			originalFrame = RedirectCall(0x53ECBD, reinterpret_cast<void*>(Frame));
			originalPads = RedirectCall(0x53BEE6, reinterpret_cast<void*>(UpdatePads));
			isReady = true;
		});
		const D3DPRESENT_PARAMETERS& screen = At<D3DPRESENT_PARAMETERS>(0xC9C040);
		Output::Write("started, %ux%u, multisampling %d, effects quality %d, windowed %d, in the foreground %d\n", screen.BackBufferWidth, screen.BackBufferHeight, int(screen.MultiSampleType), EffectsQuality(), screen.Windowed,
			GetForegroundWindow() == GameThread::window);
		const double start = Milliseconds();
		for (const Words& words : scenario)
			Execute(words);
		Output::Write("done after %.0f s, %d failed\n", (Milliseconds() - start) / 1000.0, Output::failed);
		EndGame(Output::failed ? 1 : 0);
	}
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, void*) {
	if (reason == DLL_PROCESS_ATTACH) {
		char folder[MAX_PATH] = ".";
		GetEnvironmentVariableA("MIXSETS_TEST_OUT", folder, MAX_PATH);
		Output::folder = folder;
		Output::Open();
		AddVectoredExceptionHandler(1, OnException);
		CreateThread(nullptr, 0, Main, nullptr, 0, nullptr);
	}
	return TRUE;
}
