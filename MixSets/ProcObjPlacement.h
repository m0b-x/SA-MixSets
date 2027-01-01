#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

/*
	ProcObjNaturalPlacement: where the procedural objects grow. Doesn't use anything from the game, like RigidPose.h.

	The game scatters every line of procobj.dat on its own, with more objects near the first corner of each triangle.
	Here all objects of a kind of ground share one grid that lies over the whole map, with at most one object per cell:
	  - The cells are so small that most stay empty. Each object is at a random place in the middle of its cell, so there
	    is always some space between two of them, also across the borders of the triangles.
	  - Patches: every kind has its own noise, from nothing to twice its density. On average it stays the same.
	  - Steep ground: cliffs have more surface than the map shows, so the grid lies on the side that faces them most.
	  - Plants move out of the way of rocks and trees. If they can't, they are left out: they would be inside of them.

	The result only depends on the triangle and the settings. The game creates and removes the objects all the time, and
	they have to come back at the same places.
*/
namespace ProcObjPlacement {
	struct Point {
		float x, y, z;
	};

	inline Point operator+(const Point& a, const Point& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
	inline Point operator-(const Point& a, const Point& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	inline Point operator*(const Point& a, float f) { return { a.x * f, a.y * f, a.z * f }; }
	inline float Dot(const Point& a, const Point& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	inline Point Cross(const Point& a, const Point& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }

	struct Kind {
		int id;             // Anything, it is returned with the objects
		uint32_t seed;      // Of its patches
		float density;      // Objects per square meter
		float steepest = -2.0f, flattest = -1.0f; // Up component of the normal where the first ones grow, and where all of them do
		bool isObstacle = false;
		float radius = 0.0f; // Of an obstacle, at the height of the ground
	};

	struct Obstacle {
		Point position;
		float radius;
	};

	struct Placement {
		int id;
		uint32_t seed; // For its size and rotation
		Point position;
	};

	constexpr float MAX_PATCH = 2.0f;        // Times the density
	constexpr float MIN_FACING = 0.57735f;   // The side which faces a triangle most has at least this much of its surface
	constexpr float CELL_BORDER = 0.2f;      // Part of a cell which stays empty, on each side
	constexpr int TRIES = 8;                 // To find a place next to an obstacle

	inline uint32_t Hash(uint32_t a, uint32_t b) {
		uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA6Bu;
		h = (h ^ h >> 16) * 0x7FEB352Du;
		h = (h ^ h >> 15) * 0x846CA68Bu;
		return h ^ h >> 16;
	}

	inline uint32_t Hash(int x, int y, uint32_t seed) { return Hash(Hash(uint32_t(x), seed), uint32_t(y)); }

	// 0 <= result < 1
	inline float Unit(uint32_t hash) { return float(hash >> 8) / 16777216.0f; }

	inline float SmoothStep(float t) { return t * t * (3.0f - 2.0f * t); }

	// 0 to MAX_PATCH, smooth, 1 on average
	inline float Patch(float x, float y, uint32_t seed) {
		const float floorX = std::floor(x), floorY = std::floor(y);
		const int ix = int(floorX), iy = int(floorY);
		const float fx = SmoothStep(x - floorX), fy = SmoothStep(y - floorY);
		const float top = Unit(Hash(ix, iy, seed)) * (1.0f - fx) + Unit(Hash(ix + 1, iy, seed)) * fx;
		const float bottom = Unit(Hash(ix, iy + 1, seed)) * (1.0f - fx) + Unit(Hash(ix + 1, iy + 1, seed)) * fx;
		const float noise = top * (1.0f - fy) + bottom * fy;
		return MAX_PATCH * SmoothStep(std::clamp((noise - 0.5f) * 2.0f + 0.5f, 0.0f, 1.0f)); // More contrast than the noise has
	}

	// One kind of ground, with everything that grows there
	class Ground {
	public:
		void Set(std::vector<Kind> newKinds, uint32_t newSeed) {
			kinds = std::move(newKinds);
			seed = newSeed;
			density = maxRadius = 0.0f;
			for (const Kind& kind : kinds) {
				density += kind.density;
				if (kind.isObstacle)
					maxRadius = (std::max)(maxRadius, kind.radius);
			}
			cell = density > 0.0f ? std::sqrt(MIN_FACING / (MAX_PATCH * density)) : 0.0f;
			patchSize = std::clamp(cell * 6.0f, 20.0f, 60.0f);
		}

		float CellSize() const { return cell; }

		// Replaces what is in `result`. getObstacles() returns what else is in the way, it is only called if that matters
		template<class GetObstacles>
		void Place(const Point& a, const Point& b, const Point& c, GetObstacles getObstacles, std::vector<Placement>& result) const {
			result.clear();
			if (density <= 0.0f)
				return;
			const Triangle triangle(a, b, c, *this);
			if (!triangle.isValid)
				return;

			static thread_local std::vector<Growth> plants; // No allocations for every triangle
			plants.clear();
			for (int y = triangle.minY; y <= triangle.maxY; ++y) {
				for (int x = triangle.minX; x <= triangle.maxX; ++x) {
					const Growth growth = Grow(triangle, x, y, true);
					if (!growth.kind)
						continue;
					if (growth.kind->isObstacle)
						result.push_back({ growth.kind->id, Hash(growth.hash, 1), growth.position });
					else
						plants.push_back(growth);
				}
			}
			if (plants.empty())
				return;

			const auto& others = getObstacles();
			for (const Growth& plant : plants) {
				Point position;
				if (FindPlace(triangle, plant, others, position))
					result.push_back({ plant.kind->id, Hash(plant.hash, 1), position });
			}
		}

	private:
		std::vector<Kind> kinds;
		uint32_t seed = 0;
		float density = 0.0f, maxRadius = 0.0f;
		float cell = 0.0f, patchSize = 20.0f;

		struct Triangle {
			bool isValid = false;
			Point origin, edge1, edge2, normal;
			float u[3], v[3];     // Corners, seen from the side
			float u1, v1, u2, v2; // Edges
			float inverse;
			float facing; // Part of the surface which is seen from there
			int side;
			uint32_t seed;
			int minX, maxX, minY, maxY; // Cells

			Triangle(const Point& a, const Point& b, const Point& c, const Ground& ground) : origin(a), edge1(b - a), edge2(c - a) {
				normal = Cross(edge2, edge1); // Like the game
				const float length = std::sqrt(Dot(normal, normal));
				if (!(length > 0.0001f))
					return;
				normal = normal * (1.0f / length);
				const float nx = std::fabs(normal.x), ny = std::fabs(normal.y), nz = std::fabs(normal.z);
				side = nz >= nx && nz >= ny ? 2 : nx >= ny ? 0 : 1;
				facing = side == 2 ? nz : side == 0 ? nx : ny;
				seed = Hash(ground.seed, uint32_t(side));
				Project(a, u[0], v[0]);
				Project(b, u[1], v[1]);
				Project(c, u[2], v[2]);
				u1 = u[1] - u[0], v1 = v[1] - v[0];
				u2 = u[2] - u[0], v2 = v[2] - v[0];
				const float determinant = u1 * v2 - v1 * u2;
				if (determinant == 0.0f)
					return;
				inverse = 1.0f / determinant;
				minX = CellOf((std::min)({ u[0], u[1], u[2] }), ground.cell);
				maxX = CellOf((std::max)({ u[0], u[1], u[2] }), ground.cell);
				minY = CellOf((std::min)({ v[0], v[1], v[2] }), ground.cell);
				maxY = CellOf((std::max)({ v[0], v[1], v[2] }), ground.cell);
				isValid = true;
			}

			// Turned a bit, rows along the streets would be easy to see
			void Project(const Point& p, float& resultU, float& resultV) const {
				constexpr float COS = 0.88295f, SIN = 0.46947f; // 28 degrees
				const float x = side == 0 ? p.y : p.x, y = side == 2 ? p.y : p.z;
				resultU = COS * x + SIN * y;
				resultV = COS * y - SIN * x;
			}

			// Two triangles which share this edge calculate exactly the same, so a point belongs to only one of them
			bool IsOnInnerSide(float pointU, float pointV, int from, int to, int opposite) const {
				if (u[from] > u[to] || (u[from] == u[to] && v[from] > v[to]))
					std::swap(from, to);
				const float edgeU = u[to] - u[from], edgeV = v[to] - v[from];
				const auto isLeft = [&](float x, float y) { return edgeU * (y - v[from]) - edgeV * (x - u[from]) >= 0.0f; };
				return isLeft(pointU, pointV) == isLeft(u[opposite], v[opposite]);
			}

			bool IsInside(float pointU, float pointV) const {
				return IsOnInnerSide(pointU, pointV, 0, 1, 2) && IsOnInnerSide(pointU, pointV, 1, 2, 0) && IsOnInnerSide(pointU, pointV, 2, 0, 1);
			}

			// On the plane of the triangle, also outside of it
			Point Locate(float pointU, float pointV) const {
				const float x = pointU - u[0], y = pointV - v[0];
				return origin + edge1 * ((x * v2 - y * u2) * inverse) + edge2 * ((y * u1 - x * v1) * inverse);
			}
		};

		struct Growth {
			const Kind* kind;
			uint32_t hash;
			int x, y;
			Point position;
		};

		static int CellOf(float coordinate, float cell) { return int(std::floor(coordinate / cell)); }

		void PlaceInCell(int x, int y, uint32_t hash, int attempt, float& u, float& v) const {
			constexpr float ROOM = 1.0f - 2.0f * CELL_BORDER;
			u = (float(x) + CELL_BORDER + ROOM * Unit(Hash(hash, 2 + 2 * attempt))) * cell;
			v = (float(y) + CELL_BORDER + ROOM * Unit(Hash(hash, 3 + 2 * attempt))) * cell;
		}

		// What grows in a cell, if anything does
		Growth Grow(const Triangle& triangle, int x, int y, bool mustBeInside) const {
			Growth growth = { nullptr, Hash(x, y, triangle.seed), x, y };
			const float chance = Unit(growth.hash), perDensity = cell * cell / triangle.facing;
			if (chance >= density * MAX_PATCH * perDensity)
				return growth; // Most cells, without the slow part
			float u, v;
			PlaceInCell(x, y, growth.hash, 0, u, v);
			if (mustBeInside && !triangle.IsInside(u, v))
				return growth;
			growth.position = triangle.Locate(u, v);
			float sum = 0.0f;
			for (const Kind& kind : kinds) {
				const float slope = std::clamp((triangle.normal.z - kind.steepest) / (kind.flattest - kind.steepest), 0.0f, 1.0f);
				if (slope <= 0.0f)
					continue;
				sum += kind.density * slope * perDensity * Patch(u / patchSize, v / patchSize, kind.seed);
				if (chance < sum) {
					growth.kind = &kind;
					break;
				}
			}
			return growth;
		}

		static bool IsBlocked(const Point& position, const std::vector<Obstacle>& obstacles) {
			return std::any_of(obstacles.begin(), obstacles.end(), [&](const Obstacle& obstacle) {
				const Point distance = position - obstacle.position;
				return Dot(distance, distance) < obstacle.radius * obstacle.radius;
			});
		}

		// Also looks for obstacles behind the borders of the triangle, as if the ground went on there
		bool FindPlace(const Triangle& triangle, const Growth& plant, const std::vector<Obstacle>& others, Point& position) const {
			static thread_local std::vector<Obstacle> nearby;
			nearby.clear();
			if (maxRadius > 0.0f) {
				const int reach = int(std::ceil(maxRadius / cell)) + 1;
				for (int y = plant.y - reach; y <= plant.y + reach; ++y) {
					for (int x = plant.x - reach; x <= plant.x + reach; ++x) {
						const Growth other = Grow(triangle, x, y, false);
						if (other.kind && other.kind->isObstacle && other.kind->radius > 0.0f)
							nearby.push_back({ other.position, other.kind->radius });
					}
				}
			}
			for (int attempt = 0; attempt < TRIES; ++attempt) {
				float u, v;
				PlaceInCell(plant.x, plant.y, plant.hash, attempt, u, v);
				if (!triangle.IsInside(u, v))
					continue;
				position = triangle.Locate(u, v);
				if (!IsBlocked(position, nearby) && !IsBlocked(position, others))
					return true;
			}
			return false;
		}
	};
}
