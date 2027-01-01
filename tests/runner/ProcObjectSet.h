// All procedural objects (procobj.dat) that exist at one moment, to compare them with another moment
#pragma once
#include "Game.h"
#include <algorithm>
#include <utility>
#include <vector>

class ProcObjectSet {
public:
	struct Object {
		int model;
		Vector position, right, up, at;
		Vector size;    // Times the model. 0 = it has no RenderWare object yet. The height is only the vertical part, the wind changes the rest
		bool isDynamic; // Can be knocked over, a CObject
		bool isSolid;   // Has collision, or can be knocked over close to the player
		bool isLimited; // Always dynamic in the original game
		bool hasWrongSize; // Not in the range of procobj.dat
	};
	std::vector<Object> objects;
	Vector camera = {};
	bool isFull = false; // The game allows 150 dynamic objects, so which trees exist depends on where the camera comes from. True if it had that many since the last set

	static ProcObjectSet Read() {
		ProcObjectSet set;
		set.camera = Game::CameraPosition();
		set.isFull = std::exchange(wasFull, false);
		for (int i = 0; i < NumLines(); ++i) {
			for (uintptr_t item = At<uintptr_t>(Line(i) + 0x3C); item; item = At<uintptr_t>(item + 4)) {
				Object object = ReadObject(At<uintptr_t>(item + 8), At<int>(Line(i) + 4));
				object.hasWrongSize = HasWrongSize(object, &At<float>(Line(i) + 0x1C));
				set.objects.push_back(object);
			}
		}
		return set;
	}

	static void OnFrame() {
		wasFull |= At<uint16_t>(0xBB4A70) >= 150;
	}

	static int Count() {
		int count = 0;
		for (int i = 0; i < NumLines(); ++i)
			count += At<int>(Line(i) + 0x44);
		return count;
	}

	// Checks if everything within this distance to the camera is the same, or if there are other objects
	void Compare(const ProcObjectSet& other, float reach, bool onlySolid, bool expectSame, const std::string& name) const {
		std::vector<Object> mine = Within(camera, reach, onlySolid), others = other.Within(camera, reach, onlySolid);
		std::vector<bool> isFound(others.size());
		int missing = 0, added = 0, turned = 0, resized = 0, changedKind = 0, unknownSize = 0, limited = 0;
		std::string examples;
		const auto count = [&](const char* what, const Object& object, int& counter, bool isLimited) {
			if (isLimited && object.isLimited) {
				++limited;
				return;
			}
			++counter;
			AddExample(examples, what, object);
		};
		for (const Object& object : mine) {
			const int found = Find(others, isFound, object);
			if (found < 0) {
				count("missing", object, missing, other.isFull);
				continue;
			}
			isFound[found] = true;
			const Object& same = others[found];
			if (Distance(object.right, same.right) > 0.01f || Distance(object.up, same.up) > 0.01f || Distance(object.at, same.at) > 0.01f) {
				++turned;
				AddExample(examples, "turned", object);
			}
			changedKind += object.isDynamic != same.isDynamic;
			if (object.size.x == 0.0f || same.size.x == 0.0f)
				++unknownSize;
			else if (Distance(object.size, same.size) > 0.005f) {
				++resized;
				AddExample(examples, "resized from", object);
				AddExample(examples, "          to", same);
			}
		}
		for (size_t i = 0; i < others.size(); ++i) {
			if (!isFound[i])
				count("new", others[i], added, isFull);
		}
		char text[256];
		snprintf(text, sizeof(text), "%s: %d %sobjects within %.0f, missing %d, new %d, turned %d, resized %d (size unknown %d, dynamic or not %d, over the limit of 150 %d)",
			name.c_str(), int(mine.size()), onlySolid ? "solid " : "", reach, missing, added, turned, resized, unknownSize, changedKind, limited);
		if (expectSame)
			Output::Check(!mine.empty() && missing + added + turned + resized == 0, text + examples);
		else
			Output::Check(missing + added > 0, std::string("expected to be different: ") + text);
	}

	// Prints some of them
	int CountWrongSizes() const {
		std::string examples;
		int count = 0;
		for (const Object& object : objects) {
			if (object.hasWrongSize && ++count <= 3)
				AddExample(examples, "wrong size", object);
		}
		if (count)
			Output::Write("%s\n", examples.c_str() + 1);
		return count;
	}

	int CountWithin(float reach, bool onlySolid = false) const {
		return int(Within(camera, reach, onlySolid).size());
	}

	void Save(const std::string& path) const {
		FILE* const file = fopen(path.c_str(), "w");
		if (!file)
			return;
		for (const Object& o : objects)
			fprintf(file, "%d %.3f %.3f %.3f  %.4f %.4f %.4f  %.4f %.4f %.4f  %.4f %.4f %.4f  %d %d\n", o.model, o.position.x, o.position.y, o.position.z,
				o.up.x, o.up.y, o.up.z, o.at.x, o.at.y, o.at.z, o.size.x, o.size.y, o.size.z, o.isDynamic, o.isSolid);
		fclose(file);
	}

private:
	static inline bool wasFull = false;

	// The range is for width and length, then for the height. On slopes the game uses them for the axes of the world, so they get mixed
	static bool HasWrongSize(const Object& object, const float* range) {
		if (object.size.x == 0.0f)
			return false;
		float sizes[4] = { range[0], range[1], range[2], range[3] };
		if (At<short>(Game::ModelInfo(object.model) + 0x10) != -1)
			std::fill(std::begin(sizes), std::end(sizes), 1.0f); // What can be knocked over is never resized
		const auto isOutside = [](float size, const float* begin, const float* end) {
			return size < *std::min_element(begin, end) - 0.01f || size > *std::max_element(begin, end) + 0.01f;
		};
		const bool isOnSlope = object.at.z < 0.999f;
		return isOutside(object.size.x, sizes, sizes + (isOnSlope ? 4 : 2)) || isOutside(object.size.z / object.at.z, sizes + 2, sizes + 4);
	}

	static int NumLines() { return At<int>(0xBB7CB4); }
	static uintptr_t Line(int index) { return 0xBB7CB8 + index * 0x48; }

	static Object ReadObject(uintptr_t entity, int model) {
		Object object = { model, Game::Position(entity) };
		if (const uintptr_t matrix = At<uintptr_t>(entity + 0x14)) {
			object.right = At<Vector>(matrix);
			object.up = At<Vector>(matrix + 0x10);
			object.at = At<Vector>(matrix + 0x20);
		}
		else {
			const float heading = At<float>(entity + 0x10);
			object.right = { std::cos(heading), std::sin(heading), 0.0f };
			object.up = { -std::sin(heading), std::cos(heading), 0.0f };
			object.at = { 0.0f, 0.0f, 1.0f };
		}
		if (const uintptr_t renderWare = At<uintptr_t>(entity + 0x18)) {
			const uintptr_t matrix = At<uintptr_t>(renderWare + 4) + 0x10; // Of its frame
			object.size = { Length(At<Vector>(matrix)), Length(At<Vector>(matrix + 0x10)), At<Vector>(matrix + 0x20).z };
		}
		object.isDynamic = (At<uint8_t>(entity + 0x36) & 7) == 4;
		const uintptr_t collision = Game::ColModel(model);
		object.isLimited = At<short>(Game::ModelInfo(model) + 0x10) != -1;
		object.isSolid = (collision && At<uint8_t>(collision + 0x29) & 1) || object.isLimited;
		return object;
	}

	std::vector<Object> Within(Vector center, float reach, bool onlySolid) const {
		std::vector<Object> result;
		for (const Object& object : objects) {
			if ((object.isSolid || !onlySolid) && Distance(object.position, center) < reach)
				result.push_back(object);
		}
		std::sort(result.begin(), result.end(), [](const Object& a, const Object& b) { return a.position.x < b.position.x; });
		return result;
	}

	static int Find(const std::vector<Object>& sorted, const std::vector<bool>& isFound, const Object& object) {
		constexpr float TOLERANCE = 0.02f;
		auto candidate = std::lower_bound(sorted.begin(), sorted.end(), object.position.x - TOLERANCE, [](const Object& o, float x) { return o.position.x < x; });
		for (; candidate != sorted.end() && candidate->position.x <= object.position.x + TOLERANCE; ++candidate) {
			const int index = int(candidate - sorted.begin());
			if (!isFound[index] && candidate->model == object.model && Distance(candidate->position, object.position) < TOLERANCE)
				return index;
		}
		return -1;
	}

	static void AddExample(std::string& examples, const char* what, const Object& o) {
		if (examples.size() > 900)
			return;
		char text[200];
		snprintf(text, sizeof(text), "\n  %s: model %d at %.2f %.2f %.2f, size %.3f %.3f %.3f, dynamic %d, %.0f units away", what, o.model, o.position.x, o.position.y, o.position.z,
			o.size.x, o.size.y, o.size.z, o.isDynamic, Distance(o.position, Game::CameraPosition()));
		examples += text;
	}
};
