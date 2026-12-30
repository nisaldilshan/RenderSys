#pragma once
#include <glm/ext.hpp>
#include <RenderSys/Buffer.h>
#include <RenderSys/Material.h>

namespace RenderSys
{

struct ModelVertex {
    glm::vec3 pos;
    glm::vec3 normal;
    glm::vec2 uv0;
    glm::vec2 uv1;
    glm::uvec4 joint0;
    glm::vec4 weight0;
    glm::vec4 color;
    glm::vec4 tangent; // xyz = direction, w = handedness (+1 or -1) for the bitangent
};

struct MeshData 
{
    MeshData() = default;
    ~MeshData() = default;
    MeshData(const MeshData&) = delete;
    MeshData &operator=(const MeshData&) = delete;
    MeshData(MeshData&&) = delete;
    MeshData &operator=(MeshData&&) = delete;

    const RenderSys::VertexBuffer getVertexBufferForRenderer() const
    {
        RenderSys::VertexBuffer buffer;
        buffer.resize(vertices.size());
        for (size_t i = 0; i < buffer.size(); i++)
        {
            buffer[i].position = vertices[i].pos;
            buffer[i].normal = vertices[i].normal;
            buffer[i].texcoord0 = vertices[i].uv0;
            buffer[i].tangent = vertices[i].tangent;
        }
        return buffer;
    }

    // For Renderer3D::SetSkinVertexData. Empty when the mesh is not skinned.
    std::vector<RenderSys::SkinVertex> getSkinVerticesForRenderer() const
    {
        std::vector<RenderSys::SkinVertex> skinVertices;
        if (m_isSkinned)
        {
            skinVertices.reserve(vertices.size());
            for (const ModelVertex& vertex : vertices)
                skinVertices.push_back({vertex.joint0, vertex.weight0});
        }
        return skinVertices;
    }

    std::vector<ModelVertex> vertices; // of a skinned mesh, in its bind pose
    std::vector<uint32_t> indices;
    bool m_isSkinned = false; // the vertices' joint0 and weight0 are set, and the entity has a SkinComponent
};
    
struct SubMesh
{
    uint32_t m_FirstIndex = 0;
    uint32_t m_FirstVertex = 0;
    uint32_t m_IndexCount = 0;
    uint32_t m_VertexCount = 0;
    std::shared_ptr<Material> m_Material = nullptr;
};

struct Mesh
{
    Mesh(std::shared_ptr<MeshData> modelData)
        : vertexBufferID(0)
        , m_meshData(modelData)
    {}

    ~Mesh() = default;
    Mesh(const Mesh&) = delete;
    Mesh &operator=(const Mesh&) = delete;
    Mesh(Mesh&&) = delete;
    Mesh &operator=(Mesh&&) = delete;

    uint32_t vertexBufferID = 0;
    std::shared_ptr<MeshData> m_meshData;
    std::vector<SubMesh> subMeshes;
};

} // namespace RenderSys
