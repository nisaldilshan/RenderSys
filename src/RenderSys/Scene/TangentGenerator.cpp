#include "TangentGenerator.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <mikktspace.h>

namespace RenderSys
{

namespace
{

// What the MikkTSpace callbacks read and write. A corner is one of the three ends of a triangle.
struct TangentJob
{
    const std::vector<ModelVertex>& vertices;
    const uint32_t* indices;
    size_t cornerCount;
    std::vector<glm::vec4> cornerTangents;

    const ModelVertex& GetVertex(int face, int corner) const { return vertices[indices[3 * static_cast<size_t>(face) + corner]]; }
};

TangentJob& GetJob(const SMikkTSpaceContext* context)
{
    return *static_cast<TangentJob*>(context->m_pUserData);
}

// MikkTSpace leaves a made-up tangent, which can even be parallel to the normal, where the UVs give no direction
bool IsUsable(const glm::vec3& tangent, const glm::vec3& normal)
{
    const float length = glm::length(tangent);
    return std::isfinite(length) && length > 0.5f && std::abs(glm::dot(tangent, glm::normalize(normal))) < 0.5f;
}

} // namespace

bool GenerateTangents(std::vector<ModelVertex>& vertices, std::vector<uint32_t>& indices, size_t firstIndex,
                      std::vector<uint32_t>* copiedFrom)
{
    if (firstIndex >= indices.size() || (indices.size() - firstIndex) % 3 != 0 ||
        (indices.size() - firstIndex) / 3 > static_cast<size_t>(std::numeric_limits<int>::max()))
        return false;
    const auto [lowest, highest] = std::minmax_element(indices.begin() + firstIndex, indices.end());
    const uint32_t firstVertex = *lowest;
    const uint32_t lastVertex = *highest;
    if (lastVertex >= vertices.size())
        return false;

    const size_t cornerCount = indices.size() - firstIndex;
    TangentJob job{vertices, indices.data() + firstIndex, cornerCount, std::vector<glm::vec4>(cornerCount, glm::vec4(0.0f))};

    SMikkTSpaceInterface callbacks{};
    callbacks.m_getNumFaces = [](const SMikkTSpaceContext* context) { return static_cast<int>(GetJob(context).cornerCount / 3); };
    callbacks.m_getNumVerticesOfFace = [](const SMikkTSpaceContext*, const int) { return 3; };
    callbacks.m_getPosition = [](const SMikkTSpaceContext* context, float out[], const int face, const int corner) {
        const glm::vec3& pos = GetJob(context).GetVertex(face, corner).pos;
        std::copy_n(&pos.x, 3, out);
    };
    callbacks.m_getNormal = [](const SMikkTSpaceContext* context, float out[], const int face, const int corner) {
        const glm::vec3& normal = GetJob(context).GetVertex(face, corner).normal;
        std::copy_n(&normal.x, 3, out);
    };
    callbacks.m_getTexCoord = [](const SMikkTSpaceContext* context, float out[], const int face, const int corner) {
        const glm::vec2& uv = GetJob(context).GetVertex(face, corner).uv0;
        std::copy_n(&uv.x, 2, out);
    };
    callbacks.m_setTSpaceBasic = [](const SMikkTSpaceContext* context, const float tangent[], const float sign, const int face, const int corner) {
        TangentJob& job = GetJob(context);
        const glm::vec3 direction(tangent[0], tangent[1], tangent[2]);
        // MikkTSpace's bitangent points where V grows. glTF's V grows down the image while +Y of a normal map points up,
        // so its handedness is the opposite one.
        if (IsUsable(direction, job.GetVertex(face, corner).normal))
            job.cornerTangents[3 * static_cast<size_t>(face) + corner] = glm::vec4(direction, -sign);
    };

    SMikkTSpaceContext context{&callbacks, &job};
    if (!genTangSpaceDefault(&context))
        return false;

    // Per vertex of this triangle list: the vertices made from it so far, as a chain that starts with itself. nextVersion
    // holds the link of vertex firstVertex + i at i, and those of the appended vertices after them.
    constexpr uint32_t kNone = std::numeric_limits<uint32_t>::max();
    const uint32_t vertexRange = lastVertex - firstVertex + 1;
    const auto firstCopy = static_cast<uint32_t>(vertices.size());
    std::vector<bool> hasTangent(vertexRange, false);
    std::vector<uint32_t> nextVersion(vertexRange, kNone);
    const auto linkOf = [&](uint32_t vertex) -> uint32_t& {
        return nextVersion[vertex < firstCopy ? vertex - firstVertex : vertexRange + (vertex - firstCopy)];
    };

    for (size_t corner = 0; corner < cornerCount; corner++)
    {
        uint32_t& index = indices[firstIndex + corner];
        const uint32_t original = index;
        const glm::vec4& tangent = job.cornerTangents[corner];
        if (!hasTangent[original - firstVertex])
        {
            hasTangent[original - firstVertex] = true;
            vertices[original].tangent = tangent;
            continue;
        }

        uint32_t version = original;
        while (vertices[version].tangent != tangent && linkOf(version) != kNone)
            version = linkOf(version);
        if (vertices[version].tangent != tangent)
        {
            const auto copy = static_cast<uint32_t>(vertices.size());
            ModelVertex vertex = vertices[original];
            vertex.tangent = tangent;
            vertices.push_back(vertex);
            linkOf(version) = copy;
            nextVersion.push_back(kNone);
            if (copiedFrom)
                copiedFrom->push_back(original);
            version = copy;
        }
        index = version;
    }
    return true;
}

} // namespace RenderSys
