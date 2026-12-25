// Checks OptimizeTriangleList (src/RenderSys/Scene/MeshOptimizer.h), which the glTF loader runs on every primitive.
// Whatever it reorders or merges, the mesh must keep the same triangles: the same corner vertices, bit for bit, in
// the same winding. The input is a bumpy grid with its triangles shuffled, given once as an unindexed soup, once
// indexed with an unused vertex. Also checks keepTriangleOrder, and that invalid indices are refused.
// Needs no Vulkan device. Exits with 0 on success.
#include <RenderSys/Scene/MeshOptimizer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

namespace
{

using RenderSys::ModelVertex;
using Bytes = std::array<unsigned char, sizeof(ModelVertex)>;
using Triangle = std::array<Bytes, 3>;

struct TestMesh
{
    std::vector<ModelVertex> vertices;
    std::vector<uint32_t> indices;
};

constexpr uint32_t kGridSize = 40; // vertices per side
constexpr size_t kGridVertices = kGridSize * kGridSize;

int g_failures = 0;

void Check(bool condition, const char* test, const char* what)
{
    if (condition)
        return;
    std::printf("FAILED %s: %s\n", test, what);
    ++g_failures;
}

TestMesh MakeShuffledGrid()
{
    TestMesh mesh;
    for (uint32_t y = 0; y < kGridSize; ++y)
        for (uint32_t x = 0; x < kGridSize; ++x)
        {
            ModelVertex vertex{};
            vertex.pos = glm::vec3(x, std::sin(0.7f * x) * std::cos(0.4f * y), y);
            vertex.normal = glm::normalize(glm::vec3(0.1f * x, 1.0f, 0.1f * y));
            vertex.uv0 = glm::vec2(x, y) / float(kGridSize - 1);
            mesh.vertices.push_back(vertex);
        }

    std::vector<std::array<uint32_t, 3>> triangles;
    for (uint32_t y = 0; y + 1 < kGridSize; ++y)
        for (uint32_t x = 0; x + 1 < kGridSize; ++x)
        {
            const uint32_t i = y * kGridSize + x;
            triangles.push_back({i, i + kGridSize, i + 1});
            triangles.push_back({i + 1, i + kGridSize, i + kGridSize + 1});
        }
    std::shuffle(triangles.begin(), triangles.end(), std::mt19937(1));
    for (const auto& triangle : triangles)
        mesh.indices.insert(mesh.indices.end(), triangle.begin(), triangle.end());
    return mesh;
}

TestMesh Unindex(const TestMesh& mesh)
{
    TestMesh soup;
    for (const uint32_t index : mesh.indices)
    {
        soup.indices.push_back(static_cast<uint32_t>(soup.vertices.size()));
        soup.vertices.push_back(mesh.vertices[index]);
    }
    return soup;
}

// The mesh's triangles by content, each starting at its smallest corner so that a rotation compares equal but a
// flipped winding does not
std::vector<Triangle> Triangles(const TestMesh& mesh)
{
    std::vector<Triangle> triangles(mesh.indices.size() / 3);
    for (size_t i = 0; i < triangles.size(); ++i)
    {
        for (size_t corner = 0; corner < 3; ++corner)
            std::memcpy(triangles[i][corner].data(), &mesh.vertices.at(mesh.indices[3 * i + corner]), sizeof(ModelVertex));
        std::rotate(triangles[i].begin(), std::min_element(triangles[i].begin(), triangles[i].end()), triangles[i].end());
    }
    return triangles;
}

bool SameSurface(const TestMesh& a, const TestMesh& b)
{
    auto trianglesA = Triangles(a), trianglesB = Triangles(b);
    std::sort(trianglesA.begin(), trianglesA.end());
    std::sort(trianglesB.begin(), trianglesB.end());
    return trianglesA == trianglesB;
}

// How many vertices a GPU with a 16-entry FIFO vertex cache would shade
size_t ShadedVertices(const TestMesh& mesh)
{
    std::array<uint32_t, 16> cache;
    cache.fill(~0u);
    size_t shaded = 0;
    for (const uint32_t index : mesh.indices)
        if (std::find(cache.begin(), cache.end(), index) == cache.end())
            cache[shaded++ % cache.size()] = index;
    return shaded;
}

bool SameVertices(const TestMesh& a, const TestMesh& b)
{
    return a.vertices.size() == b.vertices.size() &&
           std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(ModelVertex)) == 0;
}

} // namespace

int main()
{
    const TestMesh grid = MakeShuffledGrid();
    const TestMesh soup = Unindex(grid);

    {
        const char* test = "unindexed soup";
        TestMesh mesh = soup;
        Check(OptimizeTriangleList(mesh.vertices, mesh.indices), test, "refused");
        Check(mesh.vertices.size() == kGridVertices, test, "not welded to the grid's vertices");
        Check(SameSurface(mesh, soup), test, "triangles changed");
        std::printf("%s: %zu -> %zu vertices, %zu -> %zu shaded\n", test, soup.vertices.size(), mesh.vertices.size(),
                    ShadedVertices(soup), ShadedVertices(mesh));
        Check(ShadedVertices(mesh) < 2 * kGridVertices, test, "triangles are not in a cache-friendly order");
    }
    {
        const char* test = "indexed with an unused vertex";
        TestMesh input = grid;
        input.vertices.push_back(ModelVertex{});
        TestMesh mesh = input;
        Check(OptimizeTriangleList(mesh.vertices, mesh.indices), test, "refused");
        Check(mesh.vertices.size() == kGridVertices, test, "the unused vertex was not dropped");
        Check(SameSurface(mesh, input), test, "triangles changed");
        Check(2 * ShadedVertices(mesh) < ShadedVertices(input), test, "shuffled triangles were not reordered");
    }
    {
        const char* test = "keepTriangleOrder";
        TestMesh mesh = soup;
        Check(OptimizeTriangleList(mesh.vertices, mesh.indices, true), test, "refused");
        Check(mesh.vertices.size() == kGridVertices, test, "not welded to the grid's vertices");
        Check(Triangles(mesh) == Triangles(soup), test, "triangles changed or moved");
    }
    {
        const char* test = "invalid indices";
        const std::vector<std::vector<uint32_t>> invalid = {{}, {0, 1}, {0, 1, uint32_t(kGridVertices)}};
        for (const auto& indices : invalid)
        {
            TestMesh mesh{grid.vertices, indices};
            Check(!OptimizeTriangleList(mesh.vertices, mesh.indices), test, "accepted");
            Check(SameVertices(mesh, grid) && mesh.indices == indices, test, "the mesh changed");
        }
    }

    std::printf(g_failures == 0 ? "MeshOptimizer: all checks passed\n" : "MeshOptimizer: %d checks failed\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
