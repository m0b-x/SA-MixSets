// MixSets/SurfacePatch.h
#include "../../MixSets/SurfacePatch.h"
#include "Check.h"
#include <random>
#include <vector>

using namespace SurfacePatch;

namespace {
	float Area(const Patch& patch) {
		float area = 0.0f;
		for (int i = 2; i < patch.count; ++i)
			area += 0.5f * Length(Cross(patch.vertices[i - 1].position - patch.vertices[0].position, patch.vertices[i].position - patch.vertices[0].position));
		return area;
	}

	// A wall at x = 0 that can be seen from +x
	void GetWall(Triangle& lower, Triangle& upper, float size) {
		const Point a = { 0, -size, -size }, b = { 0, size, -size }, c = { 0, size, size }, d = { 0, -size, size };
		Check(lower.Set(a, c, b) && upper.Set(a, d, c), "the wall has an area");
		Check(lower.normal.x > 0.999f && upper.normal.x > 0.999f, "the wall is seen from the front");
	}

	void TestWall() {
		Triangle lower, upper;
		GetWall(lower, upper, 10.0f);
		const Point light = { 1.5f, 2.0f, 0.5f };
		const float radius = 2.5f;
		const Patch a = Light(lower, light, radius), b = Light(upper, light, radius);
		// Radius 2 on the wall, so a square of 4 x 4
		Check(std::fabs(Area(a) + Area(b) - 16.0f) < 0.01f, "both together are the whole square, not %g", Area(a) + Area(b));
		Check(std::fabs(a.brightness - 0.4f) < 0.001f && a.brightness == b.brightness, "brightness %g", a.brightness);

		// The texture goes on without a seam
		for (const Patch* patch : { &a, &b })
			for (int i = 0; i < patch->count; ++i) {
				const Vertex& v = patch->vertices[i];
				const float distance = Length(v.position - Point{ 0, light.y, light.z }) / 2.0f;
				const float inTexture = std::hypot(v.u - 0.5f, v.v - 0.5f) * 2.0f;
				Check(std::fabs(distance - inTexture) < 0.001f, "the texture is at %g instead of %g", inTexture, distance);
			}

		Check(!Light(lower, { -0.5f, 0, 0 }, radius).count, "nothing from behind");
		Check(!Light(lower, { 2.6f, 0, 0 }, radius).count, "nothing out of reach");
		Check(!Light(lower, { 1, 30, 0 }, radius).count, "nothing next to the wall");
		GetWall(lower, upper, 0.1f);
		Check(std::fabs(Area(Light(lower, { 1, 0, 0 }, radius)) - Area({ { { lower.corners[0] }, { lower.corners[1] }, { lower.corners[2] } }, 3 })) < 0.0001f, "a small triangle stays complete");
	}

	// Two walls which meet: at the edge, the light of both has to end at the same place
	void TestCorner() {
		Triangle a = {}, b = {};
		Check(a.Set({ 0, 0, 0 }, { 0, 0, 10 }, { 0, 10, 0 }) && b.Set({ 0, 0, 0 }, { 10, 0, 0 }, { 0, 0, 10 }), "the corner has an area");
		Check(a.normal.x > 0.999f && b.normal.y > 0.999f, "the corner is seen from inside");
		const Point light = { 1, 1, 2 };
		const float top[] = { Light(a, light, 2.0f).count ? 1.0f : 0.0f, Light(b, light, 2.0f).count ? 1.0f : 0.0f };
		Check(top[0] == 1.0f && top[1] == 1.0f, "both walls are lit");
		const Patch patchA = Light(a, light, 2.0f), patchB = Light(b, light, 2.0f);
		Check(std::fabs(patchA.brightness - patchB.brightness) < 0.001f, "equally");
		for (const Patch& patch : { patchA, patchB }) {
			float highest = 0.0f;
			for (int i = 0; i < patch.count; ++i)
				highest = (std::max)(highest, patch.vertices[i].position.z);
			Check(std::fabs(highest - (2.0f + std::sqrt(3.0f))) < 0.001f, "up to %g", highest);
		}
	}

	void TestHit() {
		Triangle lower, upper;
		GetWall(lower, upper, 1.0f);
		const auto hit = [&](const Point& from, const Point& to) { return (std::min)(FindHit(lower, from, to), FindHit(upper, from, to)); };
		Check(std::fabs(hit({ 3, 0.2f, 0 }, { -1, 0.2f, 0 }) - 0.75f) < 0.001f, "through the wall");
		Check(hit({ -1, 0.2f, 0 }, { 3, 0.2f, 0 }) > 1.0f, "from behind");
		Check(hit({ 3, 0, 0 }, { 1, 0, 0 }) > 1.0f, "ends before the wall");
		Check(hit({ 3, 5, 0 }, { -1, 5, 0 }) > 1.0f, "next to the wall");
		Check(hit({ -1, 0, 0 }, { -3, 0, 0 }) > 1.0f && hit({ -3, 0, 0 }, { -1, 0, 0 }) > 1.0f, "completely behind it");
	}

	void TestInReach() {
		const Point center = { 1, 2, 3 };
		const auto isInReach = [&](const Point& a, const Point& b, const Point& c) { return IsInReach(center, 1.0f, center + a, center + b, center + c); };
		Check(isInReach({ 0, 0, 0 }, { 5, 0, 0 }, { 0, 5, 0 }), "one corner inside");
		Check(isInReach({ -50, -50, 0 }, { 50, -50, 0 }, { 0, 50, 0 }), "a large triangle around it");
		for (const float side : { -1.1f, 1.1f }) {
			Check(!isInReach({ side, 0, 0 }, { side * 2, 5, 0 }, { side * 2, -5, 0 }), "next to it in x");
			Check(!isInReach({ 0, side, 0 }, { 5, side * 2, 0 }, { -5, side * 2, 0 }), "in y");
			Check(!isInReach({ 0, 0, side }, { 5, 0, side * 2 }, { -5, 0, side * 2 }), "in z");
		}
	}

	// The normal points exactly down
	void TestCeiling() {
		Triangle ceiling;
		Check(ceiling.Set({ -10, -10, 3 }, { 10, -10, 3 }, { 0, 20, 3 }) && ceiling.normal.z < -0.999f, "the ceiling is seen from below");
		const Patch patch = Light(ceiling, { 0, 0, 1.5f }, 2.5f);
		Check(std::fabs(Area(patch) - 16.0f) < 0.01f, "the whole square, not %g", Area(patch));
		Check(FindHit(ceiling, { 0, 0, 1 }, { 0, 0, 5 }) == 0.5f && FindHit(ceiling, { 30, 0, 1 }, { 30, 0, 5 }) > 1.0f, "in the way of the light");
	}

	size_t CountItems(const LitList& list) { return list.end() - list.begin(); }

	void TestList() {
		static LitList list;
		const Point light = { 1, 0, 0 };
		const float radius = 2.5f;
		Triangle lower, upper, far;
		GetWall(lower, upper, 1.0f);
		far.Set({ 0, 50, -40 }, { 0, 90, 40 }, { 0, 90, -40 });
		Check(far.normal.x > 0.999f && std::fabs(far.Distance(light) - lower.Distance(light)) < 0.001f, "the far triangle is on the same plane");
		list.Find(std::vector{ far }, light, radius);
		Check(!CountItems(list), "a large triangle far away on the same plane doesn't count");

		// More of them than the list can have
		std::vector<Triangle> triangles(LitList::MAX_ITEMS * 3, far);
		triangles.push_back(lower);
		triangles.push_back(upper);
		list.Find(triangles, light, radius);
		Check(CountItems(list) == 2 && list.begin()->isVisible && !list.begin()->center.isHidden, "the wall is lit, %zu parts", CountItems(list));

		triangles.clear();
		for (size_t i = 0; i < LitList::MAX_ITEMS * 3; ++i) {
			const float y = -1.0f + i * 0.02f;
			far.Set({ 0, y, 0 }, { 0, y + 0.02f, 0.02f }, { 0, y + 0.02f, 0 });
			triangles.insert(triangles.end(), { far, far });
		}
		list.Find(triangles, light, radius);
		Check(CountItems(list) == LitList::MAX_ITEMS, "%zu parts at most", CountItems(list));
	}

	void TestTwice() {
		static LitList list;
		Triangle lower, upper, lowerAgain;
		GetWall(lower, upper, 1.0f);
		const auto& c = lower.corners;
		lowerAgain.Set(c[1], c[2], c[0]);
		list.Find(std::vector{ lower, upper, lowerAgain, lower }, { 1, 0, 0 }, 2.5f);
		Check(CountItems(list) == 2, "a wall that is there twice is lit once, not %zu parts", CountItems(list));

		Triangle back;
		back.Set(c[0], c[2], c[1]);
		// Both go through the same point
		Triangle across;
		across.Set(Point{ c[0].y, c[0].x, c[0].z }, Point{ c[1].y, c[1].x, c[1].z }, Point{ c[2].y, c[2].x, c[2].z });
		list.Find(std::vector{ lower, across }, { 0.5f, across.normal.y * 0.5f, 0 }, 2.5f);
		Check(std::fabs(across.normal.y) > 0.999f && CountItems(list) == 2, "walls that cross are both lit");
		const auto count = [&](float x) { list.Find(std::vector{ lower, back }, { x, 0, 0 }, 2.5f); return CountItems(list); };
		Check(count(1) == 1 && count(-1) == 1, "both sides of a thin wall are kept");
	}

	bool IsInside(const Patch& patch, const Point& point) {
		int numLeft = 0, numRight = 0;
		for (int i = 0; i < patch.count; ++i) {
			const Point& a = patch.vertices[i].position;
			const Point& b = patch.vertices[(i + 1) % patch.count].position;
			((b.y - a.y) * (point.z - a.z) - (b.z - a.z) * (point.y - a.y) > 0.0f ? numLeft : numRight)++;
		}
		return !numLeft || !numRight;
	}

	using Triangles = std::vector<Triangle>;

	Triangles Join(Triangles a, const Triangles& b) {
		a.insert(a.end(), b.begin(), b.end());
		return a;
	}

	Triangles GetWall(float y1, float y2, float z1, float z2, float x = 0.0f) {
		Triangles wall(2);
		wall[0].Set({ x, y1, z1 }, { x, y2, z2 }, { x, y2, z1 });
		wall[1].Set({ x, y1, z1 }, { x, y1, z2 }, { x, y2, z2 });
		return wall;
	}

	// For walls at about x = 0, completely in the light. Returns the area of all parts
	float CheckLitOnce(const Triangles& triangles, const char* name, int maxWrong = 0) {
		static LitList list;
		list.Find(triangles, { 1, 0, 0 }, 5.0f);
		int numTwice = 0, numDark = 0;
		for (float y = -2.0f; y < 2.0f; y += 0.0513f)
			for (float z = -2.0f; z < 2.0f; z += 0.0517f) {
				const bool isWall = std::ranges::any_of(triangles, [&](const Triangle& triangle) { return IsInside(triangle, { 0, y, z }); });
				const auto numLit = std::ranges::count_if(list, [&](const auto& item) { return IsInside(item.patch, { 0, y, z }); });
				numTwice += numLit > 1;
				numDark += isWall && !numLit;
			}
		Check(numTwice + numDark <= maxWrong, "%s: %d points are lit twice, %d are dark", name, numTwice, numDark);
		float area = 0.0f;
		for (const auto& item : list)
			area += Area(item.patch);
		return area;
	}

	void TestOverlap() {
		const Triangles wall = GetWall(-1, 1, -1, 1);
		const auto check = [&](const Triangles& other, float area, const char* name) {
			for (const Triangles& both : { Join(wall, other), Join(other, wall) }) {
				const float found = CheckLitOnce(both, name);
				Check(std::fabs(found - area) < 0.001f, "%s: the area is %g, not %g", name, found, area);
			}
		};
		check(wall, 4, "the same wall");
		check(GetWall(0.3f, 1.7f, -0.5f, 1.5f), 4 + 2.8f - 1.05f, "a partial overlap");
		check(GetWall(0.3f, 1.7f, -0.5f, 1.5f, 0.02f), 4 + 2.8f - 1.05f, "2 cm in front");
		check(GetWall(-0.5f, 0.2f, -0.3f, 0.4f), 4, "one inside of the other");
		check(GetWall(-1.5f, 1.5f, -0.2f, 0.2f), 4.4f, "a cross");

		// The corner of the second one is in the middle of an edge
		static LitList list;
		const Triangles neighbours = Join(GetWall(1, 1.5f, -1, 1), GetWall(-1, 0, 1, 1.5f));
		check(neighbours, 5.5f, "neighbours");
		list.Find(Join(wall, neighbours), { 1, 0, 0 }, 5.0f);
		Check(CountItems(list) == 6, "neighbours aren't cut, %zu parts", CountItems(list));
		Triangle spike; // Only its corner touches the edge of the wall
		spike.Set({ 0, 1, 0 }, { 0, 1.5f, 1 }, { 0, 1.5f, -1 });
		list.Find(Join({ spike }, wall), { 1, 0, 0 }, 5.0f);
		Check(spike.normal.x > 0.999f && CountItems(list) == 3, "a corner doesn't cut, %zu parts", CountItems(list));
		list.Find(Join(wall, GetWall(-1, 1, -1, 1, 0.1f)), { 1, 0, 0 }, 5.0f);
		Check(CountItems(list) == 4, "walls 10 cm apart are both kept");

		std::mt19937 random(2);
		std::uniform_real_distribution<float> position(-1.9f, 1.9f);
		const auto point = [&] { return Point{ 0, position(random), position(random) }; };
		for (int i = 0; i < 500; ++i) {
			Triangles triangles;
			while (triangles.size() < 4) {
				Triangle triangle;
				if (triangle.Set(point(), point(), point()) && triangle.normal.x > 0.0f)
					triangles.push_back(triangle);
			}
			CheckLitOnce(triangles, "random triangles", 40); // Of 6000. Strips of less than 1 cm aren't cut
		}
	}

	void TestSides() {
		Point sides[2][4];
		for (const bool isX : { true, false }) {
			const Point max = { isX ? 0.05f : 0.6f, isX ? 0.6f : 0.05f, 2.0f }, min = { -max.x, -max.y, 0.0f };
			GetSides(min, max, isX ? &Point::x : &Point::y, sides);
			float sum = 0.0f;
			for (const auto& s : sides) {
				Triangle a, b;
				Check(a.Set(s[0], s[1], s[2]) && b.Set(s[0], s[2], s[3]), "both triangles have an area");
				Check(Dot(a.normal, b.normal) > 0.999f && std::fabs(a.Distance({ 0, 0, 1 }) + 0.05f) < 0.0001f, "they are seen from outside");
				sum += isX ? a.normal.x : a.normal.y;
				Check(std::fabs(isX ? a.normal.x : a.normal.y) > 0.999f, "the sides along the axis");
				Check(std::fabs(Length(Cross(s[1] - s[0], s[3] - s[0])) - 2.4f) < 0.001f, "complete");
			}
			Check(std::fabs(sum) < 0.001f, "one in each direction");
		}
	}

	// A house with a box as collision
	void TestDrawnSide() {
		for (const bool isX : { true, false }) {
			const auto point = [&](float away, float sideways, float z) { return isX ? Point{ away, sideways, z } : Point{ sideways, away, z }; };
			const Axis axis = isX ? &Point::x : &Point::y;
			const Point min = { -10, -10, 0 }, max = { 10, 10, 8 };
			Point sides[2][4];
			GetSides(min, max, axis, sides);
			// Is the wall found if this is drawn?
			const auto isDrawn = [&](float away, float from, float to, float top, const Point& center) {
				DrawnSide drawn(sides[1], axis, center, 3.0f);
				const Point a = point(away, from, 0), b = point(away, to, 0), c = point(away, to, top), d = point(away, from, top);
				drawn.Add(a, b, c);
				drawn.Add(a, d, c); // Seen from the other side, the order doesn't matter
				return drawn.IsDrawn();
			};
			const Point center = point(11, 2, 1.5f);
			Check(isDrawn(10, -10, 10, 8, center), "the drawn wall is at the box");
			Check(isDrawn(10.08f, -10, 10, 8, center) && isDrawn(9.92f, -10, 10, 8, center), "or some centimeters away");
			Check(isDrawn(10.7f, -10, 10, 8, center), "a pillar is in front of it");
			Check(!isDrawn(12, -10, 10, 8, center), "but the next house doesn't count");
			Check(!isDrawn(9.5f, -10, 10, 8, center) && !isDrawn(-10, -10, 10, 8, center), "not half a meter, and not the other side");
			Check(!isDrawn(10, -10, 1, 8, center), "the house ends before the box");
			Check(isDrawn(10, -10, 1, 8, point(11, -5, 1.5f)), "but not there");
			Check(!isDrawn(10, -10, 10, 1, center), "only a low wall is drawn");
			Check(!isDrawn(10, -10, 10, 8, point(11, 20, 1.5f)) && !isDrawn(10, -10, 10, 8, point(11, 2, 30)), "nothing is close");
			GetSides(point(-10, -10, -5), max, axis, sides);
			Check(isDrawn(10, -10, 10, 8, center), "the box goes on below the ground");
			DrawnSide empty(sides[1], axis, center, 3.0f);
			Check(!empty.IsDrawn(), "nothing is drawn");
		}
	}

	// A wall of small squares, and a board in front of its left half
	void TestShadow() {
		static LitList list;
		const Point light = { 1.5f, 0, 0 };
		std::vector<Triangle> triangles;
		const auto addSquare = [&](float x, float y, float z, float size) {
			const Point a = { x, y, z }, b = { x, y + size, z }, c = { x, y + size, z + size }, d = { x, y, z + size };
			Triangle lower, upper;
			lower.Set(a, c, b);
			upper.Set(a, d, c);
			triangles.insert(triangles.end(), { lower, upper });
		};
		for (float y = -2.0f; y < 2.0f; y += 0.5f)
			for (float z = -1.0f; z < 1.0f; z += 0.5f) // Less than MAX_ITEMS
				addSquare(0.0f, y, z, 0.5f);
		addSquare(0.5f, -4.0f, -2.0f, 4.0f);
		list.Find(triangles, light, 2.5f);
		int numHidden = 0, numVisible = 0;
		for (const auto& item : list) {
			const bool isBoard = item.triangle->corners[0].x > 0.1f;
			const float y = item.center.position.y;
			if (!isBoard && y < -0.5f) {
				Check(!item.isVisible, "the wall behind the board is dark at %g", y);
				++numHidden;
			}
			else if (isBoard || y > 0.5f) {
				Check(item.isVisible && !item.center.isHidden, "light at %g", y);
				++numVisible;
			}
		}
		Check(numHidden > 20 && numVisible > 20, "%d hidden and %d visible parts", numHidden, numVisible);

		// The same with a wall of two large triangles
		triangles.clear();
		addSquare(0.0f, -10.0f, -10.0f, 20.0f);
		addSquare(0.5f, -4.0f, -2.0f, 4.0f);
		list.Find(triangles, light, 2.5f);
		for (const auto& item : list)
			for (int i = 0; i < item.patch.count; ++i) {
				const Vertex& vertex = item.patch.vertices[i];
				if (vertex.position.x < 0.1f && std::fabs(vertex.position.y) > 0.5f && std::hypot(vertex.u - 0.5f, vertex.v - 0.5f) < 0.48f)
					Check(vertex.isHidden == (vertex.position.y < 0.0f), "the corner at %g %g", vertex.position.y, vertex.position.z);
			}
		Check(CountItems(list) == 4, "%zu parts", CountItems(list));
	}

	void TestRandom() {
		std::mt19937 random(1);
		std::uniform_real_distribution<float> position(-4.0f, 4.0f);
		const auto point = [&] { return Point{ position(random), position(random), position(random) }; };
		int lit = 0;
		for (int i = 0; i < 200'000; ++i) {
			Triangle triangle;
			if (!triangle.Set(point(), point(), point()))
				continue;
			const Patch patch = Light(triangle, point(), 2.5f);
			lit += patch.count > 0;
			if (!patch.count)
				continue;
			bool ok = patch.count >= 1 && patch.count <= 7 && patch.brightness > 0.0f && patch.brightness <= 1.0f;
			for (int j = 0; j < patch.count; ++j) {
				const Vertex& v = patch.vertices[j];
				ok = ok && !v.isHidden && v.u > -0.001f && v.u < 1.001f && v.v > -0.001f && v.v < 1.001f && std::fabs(triangle.Distance(v.position)) < 0.01f;
			}
			// The center is on the triangle and inside of the texture
			const Vertex center = GetCenter(patch);
			ok = ok && std::fabs(triangle.Distance(center.position)) < 0.01f && center.u > -0.001f && center.u < 1.001f && center.v > -0.001f && center.v < 1.001f;
			Check(ok, "random triangle %d with %d corners", i, patch.count);
		}
		Check(lit > 10'000, "only %d triangles were lit", lit);

		Triangle flat;
		Check(!flat.Set({ 1, 1, 1 }, { 2, 2, 2 }, { 3, 3, 3 }) && !flat.Set({}, {}, {}), "triangles without an area");
	}
}

int main() {
	TestWall();
	TestCorner();
	TestHit();
	TestInReach();
	TestCeiling();
	TestList();
	TestTwice();
	TestOverlap();
	TestSides();
	TestDrawnSide();
	TestShadow();
	TestRandom();
	return Summary("SurfaceShape");
}
