// Frame times, and what the processor and the graphics card do in that time
#pragma once
#include "Game.h"
#include <d3d9.h>
#include <intrin.h>
#include <algorithm>
#include <vector>

// How long the graphics card works on a frame
class GpuTimer {
public:
	static void Start() {
		IDirect3DDevice9* const device = At<IDirect3DDevice9*>(0xC97C28);
		isRunning = true;
		for (Frame& frame : frames) {
			frame.isPending = false;
			for (int i = 0; i < 4; ++i)
				isRunning = isRunning && SUCCEEDED(device->CreateQuery(KINDS[i], &frame.queries[i]));
		}
		times.clear();
		current = nullptr;
	}

	static void Stop() {
		for (Frame& frame : frames) {
			for (IDirect3DQuery9*& query : frame.queries) {
				if (query)
					query->Release();
				query = nullptr;
			}
		}
		isRunning = false;
	}

	static void OnFrameStart() {
		current = nullptr;
		if (!isRunning)
			return;
		for (Frame& frame : frames) {
			if (frame.isPending)
				Read(frame);
			if (!frame.isPending && !current)
				current = &frame;
		}
		if (current) {
			current->queries[DISJOINT]->Issue(D3DISSUE_BEGIN);
			current->queries[FIRST]->Issue(D3DISSUE_END);
		}
	}

	static void OnFrameEnd() {
		if (!isRunning || !current)
			return;
		for (int kind : { LAST, FREQUENCY, DISJOINT })
			current->queries[kind]->Issue(D3DISSUE_END);
		current->isPending = true;
		current = nullptr;
	}

	static inline std::vector<double> times;

private:
	enum { DISJOINT, FIRST, LAST, FREQUENCY };
	static constexpr D3DQUERYTYPE KINDS[4] = { D3DQUERYTYPE_TIMESTAMPDISJOINT, D3DQUERYTYPE_TIMESTAMP, D3DQUERYTYPE_TIMESTAMP, D3DQUERYTYPE_TIMESTAMPFREQ };

	struct Frame {
		IDirect3DQuery9* queries[4] = {};
		bool isPending = false;
	};
	static inline Frame frames[8];
	static inline Frame* current;
	static inline bool isRunning;

	static void Read(Frame& frame) {
		BOOL isDisjoint = FALSE;
		UINT64 first = 0, last = 0, frequency = 0;
		if (frame.queries[DISJOINT]->GetData(&isDisjoint, sizeof(isDisjoint), 0) != S_OK || frame.queries[FREQUENCY]->GetData(&frequency, sizeof(frequency), 0) != S_OK
			|| frame.queries[FIRST]->GetData(&first, sizeof(first), 0) != S_OK || frame.queries[LAST]->GetData(&last, sizeof(last), 0) != S_OK)
			return;
		frame.isPending = false;
		if (!isDisjoint && frequency && last > first)
			times.push_back(double(last - first) * 1000.0 / double(frequency));
	}
};

// Parts of a frame. Some of them contain others: the scene contains everything after it
class PhaseTimers {
public:
	static void Install() {
		[]<int... I>(std::integer_sequence<int, I...>) {
			((phases[I].original = RedirectCall(phases[I].call, reinterpret_cast<void*>(Timed<I>))), ...);
		}(std::make_integer_sequence<int, COUNT>());
	}

	static void Reset() {
		for (Phase& phase : phases)
			phase.time = 0.0;
	}

	static void Print(int numFrames) {
		for (const Phase& phase : phases)
			Output::Write(" %s=%.3f", phase.name, phase.time / (std::max)(numFrames, 1));
	}

private:
	struct Phase {
		const char* name;
		uintptr_t call;
		uintptr_t original;
		double time;
	};
	static constexpr int COUNT = 8;
	static inline Phase phases[COUNT] = {
		{ "process", 0x53E981 }, { "streaming", 0x53BF0B }, { "scan", 0x53E9F9 }, { "prerender", 0x53E9FE },
		{ "scene", 0x53EABF }, { "nonroads", 0x53DFDD }, { "fading", 0x53E019 }, { "grass", 0x53E103 }
	};

	template<int I>
	static void __cdecl Timed() {
		const double start = Milliseconds();
		reinterpret_cast<void(__cdecl*)()>(phases[I].original)();
		phases[I].time += Milliseconds() - start;
	}
};

// Processor time of everything else on this PC. 1 = one core is busy all the time
class OtherPrograms {
public:
	void Start() { begin = Read(); startTime = Milliseconds(); }
	double Load() const { return (Read() - begin) / (Milliseconds() - startTime); }

private:
	double begin = 0.0, startTime = 0.0;

	static double Read() {
		FILETIME idle, kernel, user, created, exited, ownKernel, ownUser;
		GetSystemTimes(&idle, &kernel, &user);
		GetProcessTimes(GetCurrentProcess(), &created, &exited, &ownKernel, &ownUser);
		const auto milliseconds = [](FILETIME t) { return (double(t.dwHighDateTime) * 4294967296.0 + t.dwLowDateTime) / 10000.0; };
		return milliseconds(kernel) + milliseconds(user) - milliseconds(idle) - milliseconds(ownKernel) - milliseconds(ownUser);
	}
};

class FrameTimes {
public:
	static inline bool isMeasuring;
	static inline double waitTime; // For the graphics card, or for the screen

	static void Start() {
		GameThread::Run([] {
			frames.clear();
			frames.reserve(100'000);
			waitTime = drawCalls = 0.0;
			PhaseTimers::Reset();
			GpuTimer::Start();
			others.Start();
			last = 0.0;
			isMeasuring = true;
		});
	}

	static void OnFrameStart() {
		const double now = Milliseconds();
		if (isMeasuring && last > 0.0 && frames.size() < frames.capacity())
			frames.push_back(float(now - last));
		last = now;
	}

	static void Stop(const std::string& name) {
		GameThread::Run([&] {
			isMeasuring = false;
			const double load = others.Load();
			GpuTimer::Stop();
			const int count = int(frames.size());
			double sum = 0.0;
			for (float frame : frames)
				sum += frame;
			std::sort(frames.begin(), frames.end());
			const auto part = [&](double p) { return count ? frames[size_t(p * (count - 1))] : 0.0f; };
			std::vector<double>& gpu = GpuTimer::times;
			std::sort(gpu.begin(), gpu.end());
			const double wait = waitTime / (std::max)(count, 1);
			const double mean = sum / (std::max)(count, 1);
			Output::Write("measure name=%s frames=%d median=%.3f p99=%.3f mean=%.3f max=%.2f cpu=%.3f wait=%.3f gpu=%.3f", name.c_str(), count,
				part(0.5), part(0.99), mean, part(1.0), mean - wait, wait, gpu.empty() ? 0.0 : gpu[gpu.size() / 2]);
			PhaseTimers::Print(count);
			Output::Write(" others=%.2f", load);
		});
	}

private:
	static inline std::vector<float> frames;
	static inline double last, drawCalls;
	static inline OtherPrograms others;
};
