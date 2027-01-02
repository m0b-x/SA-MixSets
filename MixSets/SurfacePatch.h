#pragma once
#include <algorithm>
#include <cmath>
#include <span>

// The maths of SurfaceLight: which part of a triangle a round light reaches. Doesn't use anything from the game.
namespace SurfacePatch {
	struct Point {
		float x, y, z;

		friend Point operator+(const Point& a, const Point& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
		friend Point operator-(const Point& a, const Point& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
		friend Point operator*(const Point& a, float factor) { return { a.x * factor, a.y * factor, a.z * factor }; }
	};

	using Axis = float Point::*;

	inline float Dot(const Point& a, const Point& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	inline Point Cross(const Point& a, const Point& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
	inline float Length(const Point& a) { return std::sqrt(Dot(a, a)); }

	struct Triangle {
		Point corners[3];
		Point normal; // Towards the side which can be seen

		// With the order of the corners in the collision of the game. False if it has no area
		bool Set(const Point& a, const Point& b, const Point& c) {
			const Point cross = Cross(c - a, b - a);
			const float length = Length(cross);
			if (!(length > 0.0001f))
				return false;
			corners[0] = a;
			corners[1] = b;
			corners[2] = c;
			normal = cross * (1.0f / length);
			return true;
		}

		float Distance(const Point& point) const { return Dot(point - corners[0], normal); }
	};

	// False if the triangle is completely on one side of the cube. Quick, most triangles of a model are far away
	inline bool IsInReach(const Point& center, float radius, const Point& a, const Point& b, const Point& c) {
		for (const Axis axis : { &Point::x, &Point::y, &Point::z }) {
			const float min = center.*axis - radius, max = center.*axis + radius;
			if (a.*axis < min && b.*axis < min && c.*axis < min || a.*axis > max && b.*axis > max && c.*axis > max)
				return false;
		}
		return true;
	}

	// The two sides of a box along an axis, each one with the corners in the order of a triangle's
	inline void GetSides(const Point& min, const Point& max, Axis axis, Point (&sides)[2][4]) {
		static constexpr int CORNERS[2][2][4] = { { { 0, 2, 6, 4 }, { 1, 5, 7, 3 } }, { { 0, 4, 5, 1 }, { 2, 3, 7, 6 } } };
		for (int side = 0; side < 2; ++side)
			for (int i = 0; i < 4; ++i) {
				const int corner = CORNERS[axis == &Point::x ? 0 : 1][side][i];
				sides[side][i] = { corner & 1 ? max.x : min.x, corner & 2 ? max.y : min.y, corner & 4 ? max.z : min.z };
			}
	}

	// Would light on a side of a box be in the air? Many boxes are only a rough shape. Checks 9 points of the part around the center
	class DrawnSide {
	public:
		DrawnSide(const Point (&side)[4], Axis axis, const Point& center, float radius) : axis(axis), sideways(axis == &Point::x ? &Point::y : &Point::x), plane(side[0].*axis) {
			outside = Cross(side[2] - side[0], side[1] - side[0]).*axis < 0.0f ? -1.0f : 1.0f;
			const auto [minU, maxU] = std::minmax({ side[0].*sideways, side[2].*sideways });
			const float fromU = (std::max)(minU, center.*sideways - radius), toU = (std::min)(maxU, center.*sideways + radius);
			constexpr float GROUND = 1.0f; // Boxes often go on below the ground
			const float fromZ = (std::max)((std::min)(side[0].z, side[2].z), center.z - GROUND), toZ = (std::min)((std::max)(side[0].z, side[2].z), center.z + radius);
			isInReach = fromU < toU && fromZ < toZ;
			for (int i = 0; i < 9; ++i) {
				points[i].*axis = plane;
				points[i].*sideways = fromU + (toU - fromU) * (i % 3 * 2 + 1) / 6.0f;
				points[i].z = fromZ + (toZ - fromZ) * (i / 3 * 2 + 1) / 6.0f;
			}
		}

		// A triangle of the drawn model
		void Add(const Point& a, const Point& b, const Point& c) {
			constexpr float MAX_BEHIND = 0.1f, MAX_IN_FRONT = 1.0f; // For example a pillar in front of the wall, it hides the light there
			const auto isClose = [&](const Point& point) {
				const float distance = (point.*axis - plane) * outside;
				return distance >= -MAX_BEHIND && distance <= MAX_IN_FRONT;
			};
			if (!isClose(a) || !isClose(b) || !isClose(c))
				return;
			const auto getSide = [&](const Point& from, const Point& to, const Point& p) {
				return (to.*sideways - from.*sideways) * (p.z - from.z) - (to.z - from.z) * (p.*sideways - from.*sideways);
			};
			for (int i = 0; i < 9; ++i) {
				const float s[3] = { getSide(a, b, points[i]), getSide(b, c, points[i]), getSide(c, a, points[i]) };
				if ((s[0] >= 0.0f && s[1] >= 0.0f && s[2] >= 0.0f) || (s[0] <= 0.0f && s[1] <= 0.0f && s[2] <= 0.0f))
					isFound[i] = true;
			}
		}

		// Small windows don't matter
		bool IsDrawn() const { return isInReach && std::ranges::count(isFound, true) >= 7; }

	private:
		Axis axis, sideways;
		float plane, outside;
		bool isInReach;
		Point points[9];
		bool isFound[9] = {};
	};

	// For a point on its plane. Seen along the largest axis of the normal, that is quick
	inline bool IsInside(const Triangle& triangle, const Point& point) {
		const float x = std::fabs(triangle.normal.x), y = std::fabs(triangle.normal.y), z = std::fabs(triangle.normal.z);
		const Axis u = x >= y && x >= z ? &Point::y : &Point::x;
		const Axis v = z >= x && z >= y ? &Point::y : &Point::z;
		const Point* const c = triangle.corners;
		const auto getSide = [&](const Point& a, const Point& b) { return (point.*u - a.*u) * (b.*v - a.*v) - (point.*v - a.*v) * (b.*u - a.*u); };
		const float sides[3] = { getSide(c[0], c[1]), getSide(c[1], c[2]), getSide(c[2], c[0]) };
		return (sides[0] >= 0.0f && sides[1] >= 0.0f && sides[2] >= 0.0f) || (sides[0] <= 0.0f && sides[1] <= 0.0f && sides[2] <= 0.0f);
	}

	// Where the line goes through the triangle from its front to its back, 0-1. More than 1 if it doesn't
	inline float FindHit(const Triangle& triangle, const Point& from, const Point& to) {
		constexpr float NONE = 2.0f;
		const float before = triangle.Distance(from), after = triangle.Distance(to);
		if (before <= 0.0f || after >= 0.0f)
			return NONE;
		const float share = before / (before - after);
		return IsInside(triangle, from + (to - from) * share) ? share : NONE;
	}

	struct Vertex {
		Point position;
		float u, v; // 0-1, the light is at 0.5
		bool isHidden = false; // Something is between it and the light
	};

	// The part of a triangle inside of the square around the light
	struct Patch {
		static constexpr int MAX_CORNERS = 12; // Each cut can add one
		Vertex vertices[MAX_CORNERS]; // A convex polygon
		int count = 0; // 0 if the light doesn't reach it
		float brightness; // 0-1, less the further away the light is
	};

	// Keeps the part of the polygon where the value isn't negative
	template<class GetValue>
	void Cut(Patch& patch, const GetValue& getValue) {
		Vertex input[Patch::MAX_CORNERS];
		const int count = patch.count;
		std::copy_n(patch.vertices, count, input);
		patch.count = 0;
		for (int i = 0; i < count; ++i) {
			const Vertex& current = input[i];
			const Vertex& next = input[(i + 1) % count];
			const float inside = getValue(current), nextInside = getValue(next);
			if (inside >= 0.0f)
				patch.vertices[patch.count++] = current;
			if ((inside >= 0.0f) != (nextInside >= 0.0f)) {
				const float share = inside / (inside - nextInside);
				patch.vertices[patch.count++] = {
					current.position + (next.position - current.position) * share,
					current.u + (next.u - current.u) * share,
					current.v + (next.v - current.v) * share
				};
			}
		}
	}

	inline Patch Light(const Triangle& triangle, const Point& light, float radius) {
		Patch patch;
		const float distance = triangle.Distance(light);
		if (distance <= 0.0f || distance >= radius)
			return patch;

		// The sphere of the light cuts a circle out of the plane. It meets the circles of the neighbours at the edges
		const float circle = std::sqrt(radius * radius - distance * distance);
		const Point center = light - triangle.normal * distance;
		const Point& n = triangle.normal;
		const Point sideways = std::fabs(n.z) < 0.9f ? Point{ -n.y, n.x, 0.0f } : Point{ 0.0f, -n.z, n.y };
		const Point axisU = sideways * (1.0f / (Length(sideways) * circle));
		const Point axisV = Cross(n, axisU);

		patch.brightness = 1.0f - distance / radius;
		patch.count = 3;
		for (int i = 0; i < 3; ++i) {
			const Point offset = triangle.corners[i] - center;
			patch.vertices[i] = { triangle.corners[i], Dot(offset, axisU), Dot(offset, axisV) };
		}
		for (float Vertex::* axis : { &Vertex::u, &Vertex::v })
			for (float side : { -1.0f, 1.0f })
				Cut(patch, [&](const Vertex& vertex) { return 1.0f - side * (vertex.*axis); });
		for (int i = 0; i < patch.count; ++i) {
			patch.vertices[i].u = patch.vertices[i].u * 0.5f + 0.5f;
			patch.vertices[i].v = patch.vertices[i].v * 0.5f + 0.5f;
		}
		return patch;
	}

	inline Vertex GetCenter(const Patch& patch) {
		Vertex sum = {};
		for (int i = 0; i < patch.count; ++i) {
			sum.position = sum.position + patch.vertices[i].position;
			sum.u += patch.vertices[i].u;
			sum.v += patch.vertices[i].v;
		}
		const float share = 1.0f / patch.count;
		return { sum.position * share, sum.u * share, sum.v * share };
	}

	// Everything that one light reaches, with its shadows
	class LitList {
	public:
		static constexpr size_t MAX_ITEMS = 128;

		struct Item {
			const Triangle* triangle;
			Patch patch;
			Vertex center;
			bool isVisible = false; // At least a part of it
			const Item* nextOnPlane = nullptr;
		};

		// The list points to these triangles
		template<class Triangles>
		void Find(const Triangles& triangles, const Point& light, float radius) {
			count = numPlanes = 0;
			for (const Triangle& triangle : triangles) {
				const Patch patch = Light(triangle, light, radius);
				if (patch.count < 3)
					continue; // Most of them. The plane of a triangle can be close although the triangle itself is far away
				if (count == MAX_ITEMS)
					break;
				const size_t first = count;
				items[count++] = { &triangle, patch, GetCenter(patch) };
				CutOutLitParts(first);
				if (count > first)
					AddToPlane(items[first]);
			}
			FindShadows(light, radius);
		}

		const Item* begin() const { return items; }
		const Item* end() const { return items + count; }

	private:
		struct Plane {
			Point normal;
			float offset;
			const Item* first;
		};

		static bool IsOnWall(const Plane& plane, const Point& point) {
			for (const Item* item = plane.first; item; item = item->nextOnPlane)
				if (IsInside(*item->triangle, point))
					return true;
			return false;
		}

		// Some maps have a wall twice, or walls that overlap. Each point must be lit once
		void CutOutLitParts(size_t first) {
			const Point center = items[first].center.position, normal = items[first].triangle->normal;
			for (const Plane& plane : std::span(planes, numPlanes)) {
				const bool isSame = std::fabs(Dot(center, plane.normal) - plane.offset) < 0.03f && Dot(plane.normal, normal) > 0.99f;
				for (const Item* lit = isSame ? plane.first : nullptr; lit; lit = lit->nextOnPlane)
					for (size_t i = count; i-- > first;) // New parts are added behind it
						CutOut(*lit->triangle, i);
			}
		}

		// Replaces the item with its parts next to the triangle. Neighbours that only touch it aren't changed
		void CutOut(const Triangle& lit, size_t index) {
			constexpr float MIN_WIDTH = 0.01f;
			const Item& item = items[index];
			const std::span corners(item.patch.vertices, item.patch.count);
			Point inwards[3];
			const auto getDepth = [&](const Vertex& vertex, int side) { return Dot(vertex.position - lit.corners[side], inwards[side]); };
			for (int side = 0; side < 3; ++side) {
				const Point edge = lit.corners[(side + 1) % 3] - lit.corners[side];
				inwards[side] = Cross(edge, lit.normal) * (1.0f / Length(edge));
				if (std::ranges::all_of(corners, [&](const Vertex& vertex) { return getDepth(vertex, side) < MIN_WIDTH; }))
					return;
			}
			if (corners.size() + 3 > Patch::MAX_CORNERS)
				return;

			const Triangle* const triangle = item.triangle;
			Patch inside = item.patch, parts[3];
			for (int side = 0; side < 3; ++side) {
				float min = 0.0f, max = 0.0f;
				for (const Vertex& vertex : std::span(inside.vertices, inside.count)) {
					min = (std::min)(min, getDepth(vertex, side));
					max = (std::max)(max, getDepth(vertex, side));
				}
				if (max < MIN_WIDTH)
					return;
				if (min > -MIN_WIDTH)
					continue;
				parts[side] = inside;
				Cut(parts[side], [&](const Vertex& vertex) { return -getDepth(vertex, side); });
				Cut(inside, [&](const Vertex& vertex) { return getDepth(vertex, side); });
			}
			items[index] = items[--count];
			for (const Patch& part : parts)
				if (part.count && count < MAX_ITEMS)
					items[count++] = { triangle, part, GetCenter(part) };
		}

		// Interiors have many triangles on few planes
		void AddToPlane(Item& item) {
			const Point& normal = item.triangle->normal;
			const float offset = Dot(item.triangle->corners[0], normal);
			Plane* const plane = std::find_if(planes, planes + numPlanes, [&](const Plane& p) {
				return std::fabs(p.offset - offset) < 0.005f && Dot(p.normal, normal) > 0.99999f;
			});
			if (plane == planes + numPlanes)
				planes[numPlanes++] = { normal, offset, nullptr };
			item.nextOnPlane = plane->first;
			plane->first = &item;
		}

		// Only the corners and the center of each patch are checked. The brightness in between changes gradually
		void FindShadows(const Point& light, float radius) {
			numPlanes = std::remove_if(planes, planes + numPlanes, [&](const Plane& plane) { return !HasSomethingBehind(*plane.first->triangle); }) - planes;
			const auto isHidden = [&](const Point& point) {
				const Point end = light + (point - light) * 0.95f; // Not the surface of the point itself
				return std::any_of(planes, planes + numPlanes, [&](const Plane& plane) {
					const float before = Dot(light, plane.normal) - plane.offset, after = Dot(end, plane.normal) - plane.offset;
					return after < 0.0f && IsOnWall(plane, light + (end - light) * (before / (before - after)));
				});
			};

			for (Item& item : std::span(items, count)) {
				const std::span corners(item.patch.vertices, item.patch.count);
				int numChecked = 0, numHidden = 0;
				float size = 0.0f;
				for (Vertex& corner : corners) {
					size = (std::max)(size, Length(corner.position - item.center.position));
					if (IsAtBorder(corner))
						continue;
					corner.isHidden = isHidden(corner.position);
					numHidden += corner.isHidden;
					++numChecked;
				}
				// Walls of many small triangles have enough corners
				item.center.isHidden = !numChecked || size > radius * 0.5f ? isHidden(item.center.position) : numHidden * 2 > numChecked;
				item.isVisible = !item.center.isHidden || numHidden < numChecked;
				for (Vertex& corner : corners)
					if (IsAtBorder(corner))
						corner.isHidden = item.center.isHidden;
			}
		}

		// The light is black there anyway
		static bool IsAtBorder(const Vertex& vertex) {
			const float u = vertex.u - 0.5f, v = vertex.v - 0.5f;
			return u * u + v * v > 0.24f;
		}

		bool HasSomethingBehind(const Triangle& triangle) const {
			return std::any_of(begin(), end(), [&](const Item& item) {
				return std::any_of(item.patch.vertices, item.patch.vertices + item.patch.count, [&](const Vertex& vertex) { return triangle.Distance(vertex.position) < -0.01f; });
			});
		}

		Item items[MAX_ITEMS];
		Plane planes[MAX_ITEMS];
		size_t count = 0, numPlanes = 0;
	};
}
