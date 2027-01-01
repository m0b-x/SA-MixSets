#include "../../MixSets/PlantMesh.h"
#include "Check.h"
#include <functional>
#include <random>
#include <set>

using namespace PlantMesh;

namespace {
	std::mt19937 generator(1);

	int Random(int min, int max) { return std::uniform_int_distribution(min, max)(generator); }
	float RandomFloat() { return std::uniform_real_distribution(-3.0f, 3.0f)(generator); }

	// Few different numbers, so that many vertices are the same
	Model CreateModel(int numMaterials) {
		Model model;
		for (int i = Random(3, 60); i > 0; --i)
			model.vertices.push_back({ { float(Random(0, 2)), float(Random(0, 2)), float(Random(0, 1)) }, { float(Random(0, 1)), 0.5f }, Color(Random(0, 1)), 7 });
		std::set<int> materials;
		for (int i = Random(1, 3); i > 0; --i)
			materials.insert(Random(0, numMaterials - 1));
		for (int material : materials) {
			Part part = { material };
			for (int i = Random(1, 20) * 3; i > 0; --i)
				part.corners.push_back(uint16_t(Random(0, int(model.vertices.size()) - 1)));
			model.parts.push_back(part);
		}
		return model;
	}

	Transform RandomTransform() {
		const auto point = [] { return Point{ RandomFloat(), RandomFloat(), RandomFloat() }; };
		return { point(), point(), point(), { RandomFloat() * 10, RandomFloat() * 10, RandomFloat() } };
	}

	void TestJoinVertices() {
		for (int i = 0; i < 200; ++i) {
			const Model before = CreateModel(4);
			Model after = before;
			after.JoinVertices();

			const auto less = [](const Vertex& a, const Vertex& b) { return memcmp(&a, &b, sizeof(Vertex)) < 0; };
			const std::set<Vertex, decltype(less)> different(before.vertices.begin(), before.vertices.end(), less);
			Check(after.vertices.size() == different.size(), "%zu vertices instead of %zu", after.vertices.size(), different.size());

			bool isSame = after.parts.size() == before.parts.size();
			for (size_t part = 0; isSame && part < before.parts.size(); ++part) {
				const auto& a = before.parts[part].corners;
				const auto& b = after.parts[part].corners;
				isSame = a.size() == b.size();
				for (size_t corner = 0; isSame && corner < a.size(); ++corner)
					isSame = memcmp(&before.vertices[a[corner]], &after.vertices[b[corner]], sizeof(Vertex)) == 0;
			}
			Check(isSame, "the joined model looks different");
		}
	}

	// Two flat zigzag strips, connected by repeated corners. All of their triangles have to show the same side
	void TestTriangles() {
		for (int i = 0; i < 200; ++i) {
			const int counts[] = { Random(3, 40), Random(3, 40) };
			std::vector<uint16_t> strip;
			int vertex = 0;
			for (int count : counts) {
				if (vertex > 0)
					strip.insert(strip.end(), strip.size() % 2 + 1, strip.back());
				if (vertex > 0)
					strip.push_back(uint16_t(vertex));
				for (int end = vertex + count; vertex < end; ++vertex)
					strip.push_back(uint16_t(vertex));
			}
			// The second one has to start with the same side as the first one
			const auto y = [&](int v) { return v < counts[0] ? v % 2 : (v - counts[0]) % 2; };
			const auto x = [&](int v) { return v < counts[0] ? v / 2 : 1000 + (v - counts[0]) / 2; };

			const std::vector<uint16_t> triangles = GetTriangles(strip.data(), strip.size(), true);
			Check(triangles.size() == size_t(counts[0] + counts[1] - 4) * 3, "%zu corners for strips of %d and %d", triangles.size(), counts[0], counts[1]);
			for (size_t t = 0; t + 2 < triangles.size(); t += 3) {
				const int a = triangles[t], b = triangles[t + 1], c = triangles[t + 2];
				const int area = (x(b) - x(a)) * (y(c) - y(a)) - (x(c) - x(a)) * (y(b) - y(a));
				Check(area == -1, "triangle %zu has the wrong side or size (%d)", t / 3, area);
			}

			Check(GetTriangles(triangles.data(), triangles.size(), false) == triangles, "a list has changed");
			Check(GetTriangles(triangles.data(), triangles.size() - 1, false).size() == triangles.size() - 3, "an incomplete triangle is used");
		}
		Check(GetTriangles(nullptr, 0, true).empty() && GetTriangles(nullptr, 0, false).empty(), "triangles without corners");
	}

	// No plant may be drawn from further away than its draw distance, and all which aren't drawn have to be at the end
	void TestKeys() {
		const auto length = [](const Point& a, const Point& b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); };
		const auto point = [](float size) { return Point{ RandomFloat() * size, RandomFloat() * size, RandomFloat() * size }; };
		struct Plant {
			Point position;
			float drawDistance, key;
		};
		for (int i = 0; i < 200; ++i) {
			const Point center = point(10.0f);
			std::vector<Plant> plants(Random(1, 50));
			for (Plant& plant : plants) {
				plant = { point(10.0f), float(Random(100, 300)) };
				plant.key = GetKey(plant.drawDistance, length(plant.position, center));
			}
			std::ranges::sort(plants, std::greater(), &Plant::key);
			std::vector<float> keys;
			for (const Plant& plant : plants)
				keys.push_back(plant.key);

			for (int j = 0; j < 50; ++j) {
				const Point camera = point(100.0f);
				const float distance = length(camera, center);
				const size_t count = CountDrawn(keys, distance);
				for (size_t plant = 0; plant < count; ++plant)
					Check(length(camera, plants[plant].position) < plants[plant].drawDistance + 0.01f, "a plant is too far away");
				Check((count == 0 || keys[count - 1] >= distance) && (count == keys.size() || keys[count] < distance), "%zu of %zu plants", count, keys.size());
			}
		}
	}

	// Each plant has to be complete, and has to be drawn exactly as long as it should be
	void TestMesh(Mesh& mesh) {
		std::vector<Model> models;
		for (int i = 0; i < 6; ++i)
			models.push_back(CreateModel(5));
		struct Plant {
			const Model* model;
			Transform transform;
		};
		std::vector<Plant> plants;
		mesh.Clear();
		float radius = 0.0f;
		for (int i = Random(1, 40); i > 0; --i) {
			plants.push_back({ &models[Random(0, 5)], RandomTransform() });
			mesh.Add(*plants.back().model, plants.back().transform);
			for (const Vertex& vertex : plants.back().model->vertices) {
				const Point p = plants.back().transform(vertex.position);
				radius = (std::max)(radius, std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z));
			}
		}
		std::vector<int> ends;
		mesh.CountTriangles(ends);
		Check(ends.size() == plants.size() * mesh.numParts, "%zu counts for %zu plants and %zu parts", ends.size(), plants.size(), mesh.numParts);
		Check(std::abs(mesh.GetRadius() - radius) < 0.001f, "radius %f instead of %f", mesh.GetRadius(), radius);

		const std::vector<int> nothing(mesh.numParts, 0);
		for (size_t plant = 0; plant < plants.size(); ++plant) {
			const auto& [model, transform] = plants[plant];
			const int* const before = plant == 0 ? nothing.data() : &ends[(plant - 1) * mesh.numParts];
			const int* const end = &ends[plant * mesh.numParts];
			bool isEmpty = false;
			for (size_t i = 0; i < mesh.numParts; ++i) {
				Check(!(isEmpty && end[i] > 0), "an unused part is in front of a used one");
				isEmpty = end[i] == 0;

				const auto source = std::ranges::find(model->parts, mesh.parts[i].material, &Part::material);
				const size_t numCorners = source == model->parts.end() ? 0 : source->corners.size();
				Check(size_t(end[i] - before[i]) * 3 == numCorners, "%d triangles of a plant instead of %zu", end[i] - before[i], numCorners / 3);
				for (size_t c = 0; c < numCorners; ++c) {
					const uint16_t index = mesh.parts[i].corners[before[i] * 3 + c];
					const Vertex& vertex = model->vertices[source->corners[c]];
					const Point position = transform(vertex.position);
					if (memcmp(&mesh.positions[index], &position, sizeof(Point)) || memcmp(&mesh.texCoords[index], &vertex.texCoord, sizeof(TexCoord))
						|| mesh.day[index] != vertex.day || mesh.night[index] != vertex.night) {
						Check(false, "vertex %zu of plant %zu is wrong", c, plant);
						return;
					}
				}
			}
			for (const Part& part : model->parts)
				Check(std::any_of(mesh.parts.begin(), mesh.parts.begin() + mesh.numParts, [&](const Part& other) { return other.material == part.material; }), "a material is missing");
		}
	}

	void TestLimits() {
		Mesh mesh;
		Model model;
		model.vertices.resize(0xFFFF / 5);
		model.parts = { { 0, { 0, 1, uint16_t(model.vertices.size() - 1) } } };
		int count = 0;
		for (; mesh.HasRoom(model, 0xFFFF) && count < 10; ++count)
			mesh.Add(model, { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, {} });
		Check(count == 5 && mesh.positions.size() == 0xFFFF, "%d plants with %zu vertices", count, mesh.positions.size());
		Check(mesh.parts[0].corners.back() == 0xFFFE, "the last corner is %d", mesh.parts[0].corners.back());

		const Point* const before = mesh.positions.data();
		mesh.Clear();
		for (int i = 0; i < count; ++i)
			mesh.Add(model, { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, {} });
		Check(mesh.positions.data() == before, "it needed new memory");
	}
}

int main() {
	TestTriangles();
	TestKeys();
	TestJoinVertices();
	Mesh mesh; // Always the same one
	for (int i = 0; i < 300; ++i)
		TestMesh(mesh);
	TestLimits();
	return Summary("PlantMesh");
}
