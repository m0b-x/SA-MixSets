#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <vector>

/*
	Joins many plants into one mesh, for FarPlants. Doesn't use anything from the game, like RigidPose.h.

	The plants have to be added in the order in which they become too far away to be seen, the last ones first. Then what
	has to be drawn of each material is always the beginning of its triangles, and the mesh never has to change for that.
*/
namespace PlantMesh {
	struct Point {
		float x, y, z;
	};

	struct TexCoord {
		float u, v;
	};

	using Color = uint32_t;

	struct Vertex {
		Point position;
		TexCoord texCoord;
		Color day, night;
	};
	static_assert(sizeof(Vertex) == 28); // Nothing in between, they are compared as bytes

	struct Transform {
		Point right, up, at, position;

		Point operator()(const Point& p) const {
			return { right.x * p.x + up.x * p.y + at.x * p.z + position.x, right.y * p.x + up.y * p.y + at.y * p.z + position.y,
				right.z * p.x + up.z * p.y + at.z * p.z + position.z };
		}
	};

	// Three corners for each triangle. In a strip, those without an area only connect its pieces
	inline std::vector<uint16_t> GetTriangles(const uint16_t* indices, size_t count, bool isStrip) {
		if (!isStrip)
			return { indices, indices + count / 3 * 3 };
		std::vector<uint16_t> triangles;
		for (size_t i = 0; i + 2 < count; ++i) {
			const uint16_t a = indices[i], b = indices[i + 1 + (i & 1)], c = indices[i + 2 - (i & 1)];
			if (a != b && b != c && a != c)
				triangles.insert(triangles.end(), { a, b, c });
		}
		return triangles;
	}

	// While the camera is this close to the center of the mesh, a plant is certainly closer than its draw distance
	inline float GetKey(float drawDistance, float distanceToCenter) { return drawDistance - distanceToCenter; }

	// How many plants can be drawn from a distance to the center. The keys are sorted from high to low
	inline size_t CountDrawn(const std::vector<float>& keys, float distance) {
		return std::ranges::partition_point(keys, [&](float key) { return key >= distance; }) - keys.begin();
	}

	// Everything with the same material
	struct Part {
		int material = 0;
		std::vector<uint16_t> corners; // Vertices, three for each triangle
	};

	struct Model {
		std::vector<Vertex> vertices;
		std::vector<Part> parts;

		// The files have most vertices several times, up to ten. Here only once: less memory, and less work for the graphics card
		void JoinVertices() {
			std::vector<uint16_t> order(vertices.size()), newIndex(vertices.size());
			std::iota(order.begin(), order.end(), uint16_t(0));
			const auto compare = [&](int a, int b) { return memcmp(&vertices[a], &vertices[b], sizeof(Vertex)); };
			std::ranges::sort(order, [&](int a, int b) { return compare(a, b) < 0; });

			std::vector<Vertex> joined;
			for (size_t i = 0; i < order.size(); ++i) {
				if (i == 0 || compare(order[i - 1], order[i]) != 0)
					joined.push_back(vertices[order[i]]);
				newIndex[order[i]] = uint16_t(joined.size() - 1);
			}
			vertices = std::move(joined);
			for (Part& part : parts) {
				for (uint16_t& corner : part.corners)
					corner = newIndex[corner];
			}
		}
	};

	// Used again and again, then it needs no new memory
	class Mesh {
	public:
		std::vector<Point> positions;
		std::vector<TexCoord> texCoords;
		std::vector<Color> day, night;
		std::vector<Part> parts;
		size_t numParts = 0; // In the order of their first plant. Behind them are unused ones

		void Clear() {
			positions.clear();
			texCoords.clear();
			day.clear();
			night.clear();
			plants.clear();
			numParts = 0;
		}

		// At most 0xFFFF, the corners have 16 bits
		bool HasRoom(const Model& model, size_t maxVertices) const { return positions.size() + model.vertices.size() <= maxVertices; }

		void Add(const Model& model, const Transform& transform) {
			const size_t first = positions.size(), count = model.vertices.size();
			positions.resize(first + count);
			texCoords.resize(first + count);
			day.resize(first + count);
			night.resize(first + count);
			for (size_t i = 0; i < count; ++i) {
				const Vertex& vertex = model.vertices[i];
				positions[first + i] = transform(vertex.position);
				texCoords[first + i] = vertex.texCoord;
				day[first + i] = vertex.day;
				night[first + i] = vertex.night;
			}
			for (const Part& source : model.parts) {
				std::vector<uint16_t>& corners = parts[FindPart(source.material)].corners;
				const size_t firstCorner = corners.size();
				corners.resize(firstCorner + source.corners.size());
				std::ranges::transform(source.corners, corners.begin() + firstCorner, [&](uint16_t corner) { return uint16_t(corner + first); });
			}
			plants.push_back(&model);
		}

		// Everything is inside of this distance to the origin
		float GetRadius() const {
			float squared = 0.0f;
			for (const Point& p : positions)
				squared = (std::max)(squared, p.x * p.x + p.y * p.y + p.z * p.z);
			return std::sqrt(squared);
		}

		// For each plant: how many triangles each part has up to the end of this plant
		void CountTriangles(std::vector<int>& ends) {
			ends.assign(plants.size() * numParts, 0);
			for (size_t plant = 0; plant < plants.size(); ++plant) {
				int* const row = &ends[plant * numParts];
				if (plant > 0)
					std::copy(row - numParts, row, row);
				for (const Part& part : plants[plant]->parts)
					row[FindPart(part.material)] += int(part.corners.size() / 3);
			}
		}

	private:
		std::vector<const Model*> plants;

		size_t FindPart(int material) {
			for (size_t i = 0; i < numParts; ++i) {
				if (parts[i].material == material)
					return i;
			}
			if (numParts == parts.size())
				parts.emplace_back();
			parts[numParts].material = material;
			parts[numParts].corners.clear();
			return numParts++;
		}
	};
}
