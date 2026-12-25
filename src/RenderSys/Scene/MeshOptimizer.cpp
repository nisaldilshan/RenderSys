#include "MeshOptimizer.h"

#include <algorithm>
#include <utility>
#include <meshoptimizer.h>

namespace RenderSys
{

// Vertices are compared byte by byte, so padding, whose bytes are undefined, would keep equal ones apart
static_assert(sizeof(ModelVertex) == 2 * sizeof(glm::vec3) + 2 * sizeof(glm::vec2) + sizeof(glm::uvec4) + 3 * sizeof(glm::vec4),
              "ModelVertex must not have padding");

bool OptimizeTriangleList(std::vector<ModelVertex>& vertices, std::vector<uint32_t>& indices, bool keepTriangleOrder)
{
    // meshoptimizer only asserts these
    const size_t loadedVertexCount = vertices.size();
    if (indices.empty() || indices.size() % 3 != 0 ||
        std::any_of(indices.begin(), indices.end(), [&](uint32_t index) { return index >= loadedVertexCount; }))
        return false;

    std::vector<uint32_t> remap(vertices.size());
    const size_t uniqueCount = meshopt_generateVertexRemap(remap.data(), indices.data(), indices.size(),
                                                           vertices.data(), vertices.size(), sizeof(ModelVertex));
    std::vector<ModelVertex> welded(uniqueCount);
    meshopt_remapVertexBuffer(welded.data(), vertices.data(), vertices.size(), sizeof(ModelVertex), remap.data());
    meshopt_remapIndexBuffer(indices.data(), indices.data(), indices.size(), remap.data());
    vertices = std::move(welded);

    if (!keepTriangleOrder)
    {
        meshopt_optimizeVertexCache(indices.data(), indices.data(), indices.size(), vertices.size());
        // May give up 5% of the vertex cache's gain to draw outward-facing clusters first (meshoptimizer's advice)
        constexpr float kOverdrawThreshold = 1.05f;
        std::vector<uint32_t> ordered(indices.size()); // this step cannot run in place
        meshopt_optimizeOverdraw(ordered.data(), indices.data(), indices.size(), &vertices[0].pos.x, vertices.size(),
                                 sizeof(ModelVertex), kOverdrawThreshold);
        indices = std::move(ordered);
    }

    std::vector<ModelVertex> fetched(vertices.size());
    fetched.resize(meshopt_optimizeVertexFetch(fetched.data(), indices.data(), indices.size(), vertices.data(),
                                               vertices.size(), sizeof(ModelVertex)));
    vertices = std::move(fetched);
    return true;
}

} // namespace RenderSys
