// MixSets/ProcObjPlacement.h
#include "../../MixSets/ProcObjPlacement.h"
#include "Check.h"
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <random>

using namespace ProcObjPlacement;

namespace {
	struct Corners {
		Point a, b, c;
	};
	using Placements = std::vector<Placement>;

	const std::vector<Obstacle> noObstacles;

	float PerSpacing(float spacing) { return 1.0f / (spacing * spacing); }

	// Like the real ones: P_BUSHYDRY with five plants, and a mountain with trees, bushes and rocks
	const std::vector<Kind> BUSHY = {
		{ 0, 1, PerSpacing(11) }, { 1, 2, PerSpacing(12) }, { 2, 3, PerSpacing(23) }, { 3, 4, PerSpacing(8) }, { 4, 5, PerSpacing(10) }
	};
	const std::vector<Kind> MOUNTAIN = {
		{ 0, 1, PerSpacing(16), 0.5f, 0.75f, true, 1.0f }, { 1, 2, PerSpacing(10), 0.3f, 0.55f }, { 2, 3, PerSpacing(12), 0.3f, 0.55f },
		{ 3, 9, PerSpacing(19), -2.0f, -1.0f, true, 2.2f }
	};

	Ground MakeGround(const std::vector<Kind>& kinds, uint32_t seed = 7) {
		Ground ground;
		ground.Set(kinds, seed);
		return ground;
	}

	Placements Place(const Ground& ground, const Corners& t, const std::vector<Obstacle>& obstacles = noObstacles) {
		Placements result;
		ground.Place(t.a, t.b, t.c, [&]() -> const auto& { return obstacles; }, result);
		return result;
	}

	// A square which is tilted around the x axis, made of triangles with random corners
	std::vector<Corners> MakeMesh(float size, int cells, float degrees, unsigned randomSeed) {
		std::mt19937 random(randomSeed);
		std::uniform_real_distribution<float> offset(-0.2f, 0.2f); // With more, some triangles would be folded over others
		const float angle = degrees * 3.14159265f / 180.0f;
		std::vector<Point> points;
		for (int j = 0; j <= cells; ++j) {
			for (int i = 0; i <= cells; ++i) {
				const float x = (float(i) + (i % cells ? offset(random) : 0.0f)) * size / float(cells);
				const float y = (float(j) + (j % cells ? offset(random) : 0.0f)) * size / float(cells);
				points.push_back({ -2500.0f + x, 900.0f + y * std::cos(angle), y * std::sin(angle) });
			}
		}
		std::vector<Corners> mesh;
		const auto at = [&](int i, int j) { return points[j * (cells + 1) + i]; };
		for (int j = 0; j < cells; ++j) {
			for (int i = 0; i < cells; ++i) {
				mesh.push_back({ at(i, j), at(i, j + 1), at(i + 1, j) });
				mesh.push_back({ at(i + 1, j), at(i, j + 1), at(i + 1, j + 1) });
			}
		}
		return mesh;
	}

	Placements PlaceAll(const Ground& ground, const std::vector<Corners>& mesh) {
		Placements all;
		for (const Corners& triangle : mesh) {
			const Placements placements = Place(ground, triangle);
			all.insert(all.end(), placements.begin(), placements.end());
		}
		return all;
	}

	float Distance(const Point& a, const Point& b) {
		const Point d = a - b;
		return std::sqrt(Dot(d, d));
	}

	// Seen from above
	bool IsInside(const Point& p, const Corners& t) {
		const Point u = t.b - t.a, v = t.c - t.a, e = p - t.a;
		const float area = u.x * v.y - u.y * v.x;
		const float s = (e.x * v.y - e.y * v.x) / area, r = (e.y * u.x - e.x * u.y) / area;
		return s > -0.001f && r > -0.001f && s + r < 1.001f;
	}

	bool IsSame(const Placement& a, const Placement& b, float tolerance) {
		return a.id == b.id && a.seed == b.seed && Distance(a.position, b.position) <= tolerance;
	}

	bool AreSame(const Placements& a, const Placements& b, float tolerance = 0.0f) {
		return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](const Placement& x, const Placement& y) { return IsSame(x, y, tolerance); });
	}

	void SortBySeed(Placements& placements) {
		std::ranges::sort(placements, {}, [](const Placement& p) { return std::pair(p.seed, p.position.x); });
	}

	// Both have to be sorted
	size_t CountDifferent(const Placements& a, const Placements& b) {
		size_t count = 0, i = 0, j = 0;
		while (i < a.size() && j < b.size()) {
			if (IsSame(a[i], b[j], 0.02f))
				++i, ++j;
			else {
				++count;
				++(std::pair(a[i].seed, a[i].position.x) < std::pair(b[j].seed, b[j].position.x) ? i : j);
			}
		}
		return count + (a.size() - i) + (b.size() - j);
	}

	size_t CountTwice(const Placements& sorted) {
		size_t count = 0;
		for (size_t i = 1; i < sorted.size(); ++i)
			count += sorted[i - 1].seed == sorted[i].seed && Distance(sorted[i - 1].position, sorted[i].position) < 0.02f;
		return count;
	}

	// ---- Tests

	// The game creates and removes the objects all the time, in any order
	void TestSameEveryTime() {
		const std::vector<Corners> mesh = MakeMesh(900.0f, 30, 20.0f, 1);
		const Ground ground = MakeGround(MOUNTAIN);
		std::vector<Placements> first;
		size_t count = 0;
		for (const Corners& triangle : mesh) {
			first.push_back(Place(ground, triangle));
			count += first.back().size();
		}
		Check(count > 5000, "only %zu objects, that says nothing", count);

		const Ground again = MakeGround(MOUNTAIN); // After a reload or a savegame
		for (size_t i = mesh.size(); i-- > 0;)
			Check(AreSame(first[i], Place(again, mesh[i])), "triangle %zu has other objects the second time", i);

		const Ground other = MakeGround(MOUNTAIN, 8); // Another surface
		size_t same = 0;
		for (size_t i = 0; i < mesh.size(); ++i)
			same += !first[i].empty() && AreSame(first[i], Place(other, mesh[i]));
		Check(same == 0, "%zu triangles have the same objects with another surface", same);
	}

	// If this fails, all plants in the world of the players have moved. Only change these numbers if that is intended
	void TestKnownPlaces() {
		const Placement known[] = {
			{ 0, 0x2EEF7A6A, { -993.055f, -2595.797f, 81.235f } },
			{ 3, 0xD0AD8AA0, { -977.626f, -2588.353f, 83.578f } },
			{ 0, 0x5C94110A, { -995.777f, -2577.532f, 84.979f } },
			{ 3, 0x4EA9162C, { -998.531f, -2572.779f, 85.853f } },
			{ 0, 0x01368B19, { -1000.435f, -2568.515f, 86.664f } },
			{ 2, 0x08B50904, { -993.776f, -2593.152f, 81.762f } },
			{ 2, 0x1D61BCF5, { -989.472f, -2590.531f, 82.531f } },
			{ 2, 0x50257911, { -991.937f, -2584.243f, 83.744f } },
			{ 1, 0x31207A9B, { -992.760f, -2580.243f, 84.553f } },
			{ 1, 0xBFD0582E, { -989.692f, -2579.749f, 84.809f } },
			{ 1, 0xD2A239FE, { -998.720f, -2579.139f, 84.493f } },
			{ 2, 0xBC2FEE06, { -993.746f, -2572.977f, 86.047f } },
			{ 2, 0x871310D1, { -1003.182f, -2575.281f, 85.092f } },
			{ 2, 0x664E649B, { -1002.068f, -2574.066f, 85.405f } },
			{ 1, 0x0CE1A2FB, { -1006.088f, -2571.145f, 85.827f } }
		};
		const Placements placements = Place(MakeGround(MOUNTAIN), { { -1000, -2600, 80 }, { -1010, -2560, 88 }, { -962, -2590, 84 } });
		Check(placements.size() == std::size(known), "%zu objects instead of %zu", placements.size(), std::size(known));
		for (size_t i = 0; i < (std::min)(placements.size(), std::size(known)); ++i) {
			const Placement& p = placements[i];
			Check(IsSame(p, known[i], 0.01f), "object %zu is { %d, 0x%08X, { %.3ff, %.3ff, %.3ff } }", i, p.id, p.seed, p.position.x, p.position.y, p.position.z);
		}
	}

	// As many as procobj.dat says, and never two at the same place
	void TestDensityAndDistance() {
		const float SIZE = 1500.0f;
		for (const float degrees : { 0.0f, 30.0f, 54.0f }) {
			const std::vector<Corners> mesh = MakeMesh(SIZE, 100, degrees, 3);
			const float up = std::cos(degrees * 3.14159265f / 180.0f);
			for (const auto& kinds : { BUSHY, MOUNTAIN }) {
				const Ground ground = MakeGround(kinds);
				const Placements all = PlaceAll(ground, mesh);
				for (const Kind& kind : kinds) {
					const float slope = std::clamp((up - kind.steepest) / (kind.flattest - kind.steepest), 0.0f, 1.0f);
					const float expected = kind.density * slope * SIZE * SIZE;
					const float count = float(std::ranges::count(all, kind.id, &Placement::id));
					// Plants without room between rocks are left out
					Check(count > expected * 0.85f && count < expected * 1.1f, "%.0f degrees: %.0f of kind %d instead of %.0f", degrees, count, kind.id, expected);
				}

				const float allowed = 2.0f * CELL_BORDER * ground.CellSize() - 0.01f;
				float closest = 1000.0f;
				std::map<std::pair<int, int>, std::vector<Point>> buckets;
				for (const Placement& p : all) {
					const int x = int(std::floor(p.position.x / 10.0f)), y = int(std::floor(p.position.y / 10.0f));
					for (int i = -1; i <= 1; ++i) {
						for (int j = -1; j <= 1; ++j) {
							for (const Point& other : buckets[{ x + i, y + j }])
								closest = (std::min)(closest, Distance(p.position, other));
						}
					}
					buckets[{ x, y }].push_back(p.position);
				}
				Check(closest >= allowed, "%.0f degrees: two objects are only %.3f apart, at least %.3f expected", degrees, closest, allowed);
			}
		}
		for (const Placement& p : PlaceAll(MakeGround(MOUNTAIN), MakeMesh(SIZE, 100, 80.0f, 3)))
			Check(p.id == 3, "kind %d grows on a cliff", p.id);
	}

	// The shape of the triangles makes no difference, and none is missing or there twice at their borders
	void TestBorders() {
		const Ground ground = MakeGround({ { 0, 1, PerSpacing(1.5f) }, { 1, 2, PerSpacing(2) } });
		for (const float degrees : { 0.0f, 25.0f, 70.0f }) {
			Placements coarse = PlaceAll(ground, MakeMesh(600.0f, 7, degrees, 11)), fine = PlaceAll(ground, MakeMesh(600.0f, 400, degrees, 12));
			SortBySeed(coarse);
			SortBySeed(fine);
			Check(coarse.size() > 200000, "only %zu objects, that says nothing", coarse.size());
			Check(CountTwice(coarse) + CountTwice(fine) == 0, "%.0f degrees: some objects are there twice", degrees);
			// On slopes the normals aren't exactly the same, so a few of them are just above or below the density
			const size_t numDifferent = CountDifferent(coarse, fine), allowed = degrees == 0.0f ? 0 : 10;
			Check(numDifferent <= allowed, "%.0f degrees: %zu objects are missing or new on small triangles", degrees, numDifferent);
		}
	}

	// Plants stay away from rocks and trees, also from those on the next triangle and those which the game has placed
	void TestObstacles() {
		const Ground ground = MakeGround({ { 0, 1, PerSpacing(19), -2.0f, -1.0f, true, 2.2f }, { 1, 2, PerSpacing(6) } });
		const std::vector<Corners> mesh = MakeMesh(600.0f, 60, 0.0f, 9);
		const Placements all = PlaceAll(ground, mesh);
		std::vector<Point> plants, rocks;
		for (const Placement& p : all)
			(p.id == 0 ? rocks : plants).push_back(p.position);
		Check(rocks.size() > 800 && plants.size() > 8000, "only %zu rocks and %zu plants, that says nothing", rocks.size(), plants.size());
		for (const Corners& triangle : mesh) {
			for (const Placement& p : Place(ground, triangle))
				Check(IsInside(p.position, triangle), "an object has moved out of its triangle, at %.2f %.2f", p.position.x, p.position.y);
		}
		for (const Point& plant : plants)
			Check(std::ranges::none_of(rocks, [&](const Point& rock) { return Distance(plant, rock) < 2.2f; }), "a plant is inside a rock at %.2f %.2f", plant.x, plant.y);

		const Ground onlyPlants = MakeGround({ { 1, 2, PerSpacing(2) } });
		const Corners triangle = { { 0, 0, 0 }, { 0, 40, 0 }, { 40, 0, 0 } };
		const std::vector<Obstacle> original = { { { 10, 10, 0 }, 6.0f }, { { 20, 8, 0 }, 3.0f } };
		const Placements around = Place(onlyPlants, triangle, original), before = Place(onlyPlants, triangle);
		const auto isInside = [&](const Placement& p) { return std::ranges::any_of(original, [&](const Obstacle& o) { return Distance(p.position, o.position) < o.radius; }); };
		Check(std::ranges::any_of(before, isInside), "nothing was in the way, that says nothing");
		Check(std::ranges::none_of(around, isInside) && !around.empty(), "a plant is inside an original rock");

		int numCalls = 0;
		Placements result;
		MakeGround({ { 0, 1, 0.05f, -2.0f, -1.0f, true, 1.0f } }).Place(triangle.a, triangle.b, triangle.c, [&]() -> const auto& { ++numCalls; return noObstacles; }, result);
		Check(!result.empty() && numCalls == 0, "the slow search for original obstacles ran without any plants");
	}

	// The original game puts more of them next to the first corner
	void TestCorners() {
		const Ground ground = MakeGround({ { 0, 1, 0.05f } });
		std::mt19937 random(1);
		std::uniform_real_distribution<float> coordinate(-3000.0f, 3000.0f);
		int quarters[4] = {}, count = 0;
		for (int i = 0; i < 20000; ++i) {
			const Point a = { coordinate(random), coordinate(random), 5.0f };
			const Corners triangle = { a, a + Point{ 3, 20, 0 }, a + Point{ 20, 3, 0 } };
			for (const Placement& p : Place(ground, triangle)) {
				const Point e = p.position - a;
				const float s = (e.x * 3 - e.y * 20) / (3 * 3 - 20 * 20), t = (e.y * 3 - e.x * 20) / (3 * 3 - 20 * 20);
				Check(IsInside(p.position, triangle), "an object is outside of its triangle");
				++count;
				++quarters[s + t < 0.5f ? 0 : s > 0.5f ? 1 : t > 0.5f ? 2 : 3];
			}
		}
		for (const int quarter : quarters)
			Check(std::fabs(float(quarter) / float(count) - 0.25f) < 0.01f, "a quarter of the triangle has %.3f of the objects", float(quarter) / float(count));
	}

	// Each object gets its own size and rotation from its seed
	void TestSeeds() {
		Placements all = PlaceAll(MakeGround(BUSHY), MakeMesh(3000.0f, 60, 0.0f, 5));
		SortBySeed(all);
		const auto repeated = std::ranges::unique(all, {}, &Placement::seed).size();
		Check(all.size() > 200000 && repeated < 40, "%zu of %zu seeds are there twice", repeated, all.size());
		double sum = 0.0;
		for (const Placement& p : all)
			sum += Unit(p.seed);
		Check(std::fabs(sum / double(all.size()) - 0.5) < 0.01, "the seeds aren't random, they are %.3f on average", sum / double(all.size()));
	}

	// Dense and empty places, with the same amount as before
	void TestPatches() {
		double sum = 0.0;
		int numEmpty = 0, numDense = 0, count = 0;
		for (float x = -300.0f; x < 300.0f; x += 0.37f) {
			for (float y = -50.0f; y < 50.0f; y += 0.41f) {
				const float patch = Patch(x, y, 4);
				Check(patch >= 0.0f && patch <= MAX_PATCH, "a patch has %.3f times the density", patch);
				sum += patch;
				numEmpty += patch < 0.1f;
				numDense += patch > 1.7f;
				++count;
			}
		}
		Check(std::fabs(sum / count - 1.0) < 0.05, "%.3f times the density on average", sum / count);
		Check(numEmpty > count / 20 && numDense > count / 20, "there are no patches");
	}

	void TestNothing() {
		const Ground ground = MakeGround({ { 1, 2, 0.5f, 0.3f, 0.55f } });
		const Point a = { 0, 0, 0 }, b = { 0, 30, 0 }, c = { 30, 0, 0 };
		const float nan = std::numeric_limits<float>::quiet_NaN();
		Check(!Place(ground, { a, b, c }).empty(), "nothing grows on flat ground");
		Check(Place(ground, { a, c, b }).empty(), "plants grow on a ceiling");
		Check(Place(ground, { a, a, b }).empty(), "objects on a triangle without a surface");
		Check(Place(ground, { a, b, { nan, 0, 0 } }).empty(), "objects on a broken triangle");
		Check(Place(MakeGround({}), { a, b, c }).empty(), "objects without any kinds");
		Check(Place(MakeGround({ { 1, 2, 0.0f } }), { a, b, c }).empty(), "objects with a density of 0");
	}

	void PrintTime() {
		const std::vector<Corners> mesh = MakeMesh(1500.0f, 100, 10.0f, 3);
		const Ground ground = MakeGround(MOUNTAIN);
		const auto start = std::chrono::steady_clock::now();
		const size_t count = PlaceAll(ground, mesh).size();
		const double microseconds = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
		printf("  %.1f microseconds per triangle with %.1f objects\n", microseconds / double(mesh.size()), double(count) / double(mesh.size()));
	}
}

int main() {
	TestSameEveryTime();
	TestKnownPlaces();
	TestDensityAndDistance();
	TestBorders();
	TestObstacles();
	TestCorners();
	TestSeeds();
	TestPatches();
	TestNothing();
	PrintTime();
	return Summary("ProcObjPlacement");
}
