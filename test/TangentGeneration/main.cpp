// Checks the tangents that the glTF loader generates for normal-mapped primitives without TANGENT (TangentGenerator.h).
// TangentGeneration mirrored: loads a skinned model whose UVs are mirrored at a seam of shared vertices. The seam must
// split, the tangents must point where U grows with glTF's handedness, and the vertices added by the split must follow
// the skeleton like the ones they copy. The model is then drawn with getNormalFromNormalMaps
// (src/resources/Shaders/metallic-roughness.glsl): its normals must lean the way the normal map says on both sides of
// the seam, and equal the vertex normal where there are no tangents.
// TangentGeneration sponza: drops Sponza's stored tangents, which were made with MikkTSpace too, welds the vertices that
// only the tangents kept apart, generates new ones and compares them with the stored ones at every triangle corner.
// Needs a Vulkan device. Exits with 0 on success.
#include <RenderSys/Renderer3D.h>
#include <RenderSys/Vulkan/VulkanContext.h>
#include <RenderSys/Scene/Scene.h>
#include <RenderSys/Scene/Model.h>
#include <RenderSys/Scene/TangentGenerator.h>
#include <RenderSys/Components/MeshComponent.h>
#include <RenderSys/Material.h>
#include <RenderSys/MaterialFeatures.h>

#include <glm/ext.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace
{

// Two unit quads side by side in the XY plane, facing +Z, with a normal map and no tangents. They share the two vertices
// at x = 0. U is |x|, so it is mirrored there, and V grows down. Joint 0 holds the lower vertices still, and joint 1
// moves the upper ones by 3 along Z. The second primitive is the left quad's first triangle again, without indices.
const char* kModel = R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0, 1]}],
  "nodes": [
    {"name": "Quads", "mesh": 0, "skin": 0},
    {"name": "Lower", "children": [2]},
    {"name": "Upper"}
  ],
  "skins": [{"joints": [1, 2], "inverseBindMatrices": 6}],
  "meshes": [{"primitives": [
    {"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2, "JOINTS_0": 3, "WEIGHTS_0": 4}, "indices": 5, "material": 0},
    {"attributes": {"POSITION": 7, "NORMAL": 8, "TEXCOORD_0": 9}, "material": 0}
  ]}],
  "materials": [{"normalTexture": {"index": 0}}],
  "textures": [{"source": 0}],
  "images": [{"uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGNoaPgPAAODAgAApfuJAAAAAElFTkSuQmCC"}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 6, "type": "VEC3", "min": [-1, 0, 0], "max": [1, 1, 0]},
    {"bufferView": 1, "componentType": 5126, "count": 6, "type": "VEC3"},
    {"bufferView": 2, "componentType": 5126, "count": 6, "type": "VEC2"},
    {"bufferView": 3, "componentType": 5123, "count": 6, "type": "VEC4"},
    {"bufferView": 4, "componentType": 5126, "count": 6, "type": "VEC4"},
    {"bufferView": 5, "componentType": 5123, "count": 12, "type": "SCALAR"},
    {"bufferView": 6, "componentType": 5126, "count": 2, "type": "MAT4"},
    {"bufferView": 7, "componentType": 5126, "count": 3, "type": "VEC3", "min": [-1, 0, 0], "max": [0, 1, 0]},
    {"bufferView": 8, "componentType": 5126, "count": 3, "type": "VEC3"},
    {"bufferView": 9, "componentType": 5126, "count": 3, "type": "VEC2"}
  ],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 72},
    {"buffer": 0, "byteOffset": 72, "byteLength": 72},
    {"buffer": 0, "byteOffset": 144, "byteLength": 48},
    {"buffer": 0, "byteOffset": 192, "byteLength": 48},
    {"buffer": 0, "byteOffset": 240, "byteLength": 96},
    {"buffer": 0, "byteOffset": 336, "byteLength": 24},
    {"buffer": 0, "byteOffset": 360, "byteLength": 128},
    {"buffer": 0, "byteOffset": 488, "byteLength": 36},
    {"buffer": 0, "byteOffset": 524, "byteLength": 36},
    {"buffer": 0, "byteOffset": 560, "byteLength": 24}
  ],
  "buffers": [{"byteLength": 584, "uri": "data:application/octet-stream;base64,AACAvwAAAAAAAAAAAAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAACAvwAAgD8AAAAAAAAAAAAAgD8AAAAAAACAPwAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AACAPwAAgD8AAAAAAACAPwAAgD8AAIA/AACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAQAAAAAAAAABAAAAAAAAAAEAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAAAAABAAQAAAAEAAMAAQACAAUAAQAFAAQAAACAPwAAAAAAAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAAAAAACAPwAAgD8AAAAAAAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAAAABAQAAAgD8AAIC/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAgD8AAAAAAAAAAAAAgD8AAIA/AACAPwAAAAAAAIA/AAAAAAAAAAA="}]
})";
constexpr uint32_t kIndexedVertexCount = 6;

bool Expect(bool condition, const char* what)
{
    printf("  %s: %s\n", what, condition ? "ok" : "WRONG");
    return condition;
}

bool Near(const glm::vec4& a, const glm::vec4& b)
{
    return glm::all(glm::lessThanEqual(glm::abs(a - b), glm::vec4(1e-5f)));
}

// The mirrored model's tangent at a triangle corner, from the side of the seam its triangle is on
glm::vec4 ExpectedTangent(bool isRight)
{
    // +Y is up in the normal map and in the model, so cross(N, T) * w must be +Y on both sides
    return isRight ? glm::vec4(1, 0, 0, 1) : glm::vec4(-1, 0, 0, -1);
}

bool CheckMirroredMesh(const RenderSys::Mesh& mesh)
{
    const auto& vertices = mesh.m_meshData->vertices;
    const auto& indices = mesh.m_meshData->indices;
    if (!Expect(mesh.subMeshes.size() == 2 && indices.size() == 12, "two primitives, 12 indices"))
        return false;

    // The two seam vertices split, and their copies extend the first primitive
    bool ok = Expect(mesh.subMeshes[0].m_VertexCount == kIndexedVertexCount + 2, "the seam's two vertices are split");
    ok &= Expect(mesh.subMeshes[1].m_VertexCount == 3 && vertices.size() == kIndexedVertexCount + 2 + 3, "the primitive without indices keeps its three vertices");
    if (!ok)
        return false;

    const std::array<uint16_t, 12> loadedIndices = {0, 1, 4, 0, 4, 3, 1, 2, 5, 1, 5, 4};
    bool samePositions = true, tangentsMatch = true;
    for (size_t i = 0; i < indices.size(); i++)
    {
        const RenderSys::ModelVertex& vertex = vertices[indices[i]];
        const RenderSys::ModelVertex& loaded = vertices[loadedIndices[i]]; // the original vertices keep their places
        samePositions &= vertex.pos == loaded.pos && vertex.normal == loaded.normal && vertex.uv0 == loaded.uv0;
        const bool match = Near(vertex.tangent, ExpectedTangent(i >= 6));
        if (!match)
            printf("    corner %zu: tangent (% .3f % .3f % .3f % .3f)\n", i, vertex.tangent.x, vertex.tangent.y, vertex.tangent.z, vertex.tangent.w);
        tangentsMatch &= match;
    }
    ok &= Expect(samePositions, "splitting leaves the triangles where they were");
    ok &= Expect(tangentsMatch, "tangents and handedness on both sides of the seam");

    bool unindexedMatches = true;
    for (size_t v = kIndexedVertexCount + 2; v < vertices.size(); v++)
        unindexedMatches &= Near(vertices[v].tangent, ExpectedTangent(false));
    return Expect(unindexedMatches, "tangents of the primitive without indices") && ok;
}

// Every vertex of the skinned primitive, copies included, must move with the joint of its height
bool CheckSkinning(RenderSys::Model& model, const RenderSys::Mesh& mesh)
{
    const auto& vertices = mesh.m_meshData->vertices;
    RenderSys::VertexBuffer skinned = mesh.m_meshData->getVertexBufferForRenderer();
    model.applyVertexSkinningOnCPU(skinned);
    bool ok = true;
    for (size_t v = 0; v < mesh.subMeshes[0].m_VertexCount; v++)
    {
        const glm::vec3 expected = vertices[v].pos + glm::vec3(0, 0, vertices[v].pos.y > 0.5f ? 3 : 0);
        const bool match = glm::distance(skinned[v].position, expected) < 1e-5f;
        if (!match)
            printf("    vertex %zu: z %.3f, expected %.3f\n", v, skinned[v].position.z, expected.z);
        ok &= match;
    }
    return Expect(ok, "split vertices follow their joints");
}

bool CheckGeneratorEdgeCases()
{
    std::vector<RenderSys::ModelVertex> vertices(3);
    vertices[1].pos = {1, 0, 0};
    vertices[2].pos = {0, 1, 0};
    for (auto& vertex : vertices)
    {
        vertex.normal = {1, 0, 0}; // parallel to the tangent that MikkTSpace makes up
        vertex.tangent = glm::vec4(7.0f);
    }

    std::vector<uint32_t> tooFew = {0, 1};
    std::vector<uint32_t> outOfRange = {0, 1, 3};
    std::vector<uint32_t> none;
    bool ok = Expect(!RenderSys::GenerateTangents(vertices, tooFew) && !RenderSys::GenerateTangents(vertices, outOfRange) &&
                     !RenderSys::GenerateTangents(vertices, none) && vertices.size() == 3 && vertices[0].tangent == glm::vec4(7.0f),
                     "invalid triangle lists are refused and left alone");

    std::vector<uint32_t> indices = {0, 1, 2}; // all UVs are (0, 0)
    ok &= Expect(RenderSys::GenerateTangents(vertices, indices) && vertices.size() == 3 &&
                 std::all_of(vertices.begin(), vertices.end(), [](const auto& vertex) { return glm::vec3(vertex.tangent) == glm::vec3(0.0f); }),
                 "UVs without a direction give zero tangents");
    return ok;
}

struct Uniforms
{
    glm::vec4 texNormal; // what the normal map would hold, unpacked. w = 0 draws as if the mesh had no tangents.
};

constexpr uint32_t kWidth = 64;
constexpr uint32_t kHeight = 64;

const char* kVertexShader = R"(
    #version 450 core
    layout(location = 0) in vec3 aPos;
    layout(location = 1) in vec3 aNormal;
    layout(location = 2) in vec4 aTangent;
    layout(location = 0) out vec3 out_normal;
    layout(location = 1) out vec4 out_tangent;
    void main()
    {
        gl_Position = vec4(aPos.x, aPos.y - 0.5, 0.5, 1.0);
        out_normal = aNormal;
        out_tangent = aTangent;
    }
)";

// The unit normal, from [-1, 1] to [0, 1] per channel
const char* kFragmentShader = R"(
    #version 450
    #include "metallic-roughness.glsl"
    layout(binding = 0) uniform Uniforms { vec4 texNormal; } ubo;
    layout(location = 0) in vec3 in_normal;
    layout(location = 1) in vec4 in_tangent;
    layout(location = 0) out vec4 FragColor;
    void main() { FragColor = vec4(getNormalFromNormalMaps(ubo.texNormal.xyz, in_normal, in_tangent * ubo.texNormal.w) * 0.5 + 0.5, 1.0); }
)";

// Draws the mesh and compares the normals left and right of the seam
bool CheckDrawnNormals(RenderSys::Renderer3D& renderer, uint32_t vertexBufferID, const glm::vec4& texNormal,
                       const glm::vec3& expectedLeft, const glm::vec3& expectedRight, const char* what)
{
    const Uniforms uniforms{texNormal};
    renderer.BeginFrame();
    renderer.BeginRenderPass();
    renderer.SetUniformBufferData(0, &uniforms, 0);
    renderer.BindResources();
    renderer.RenderIndexed(vertexBufferID);
    renderer.EndRenderPass();
    renderer.EndFrame();

    const std::vector<uint8_t>& image = renderer.GetRenderedImageData();
    if (!Expect(image.size() == kWidth * kHeight * 4, "image is read back"))
        return false;
    const auto normalAt = [&](uint32_t x) {
        const uint8_t* pixel = &image[((kHeight / 2) * kWidth + x) * 4];
        return glm::vec3(pixel[0], pixel[1], pixel[2]) / 255.0f * 2.0f - 1.0f;
    };
    const glm::vec3 left = normalAt(kWidth / 4);
    const glm::vec3 right = normalAt(3 * kWidth / 4);
    // 8-bit channels hold the normal to about 0.008; allow two steps
    const bool match = glm::all(glm::lessThanEqual(glm::abs(left - expectedLeft), glm::vec3(0.016f))) &&
                       glm::all(glm::lessThanEqual(glm::abs(right - expectedRight), glm::vec3(0.016f)));
    printf("    left (% .2f % .2f % .2f), right (% .2f % .2f % .2f)\n", left.x, left.y, left.z, right.x, right.y, right.z);
    return Expect(match, what);
}

bool DrawAndCheck(RenderSys::Renderer3D& renderer, const RenderSys::Mesh& mesh)
{
    const std::string shaderDirectory = std::string(RESOURCE_DIR) + "/Shaders";
    RenderSys::Shader vertexShader("Vertex", kVertexShader);
    vertexShader.type = RenderSys::ShaderType::SPIRV;
    vertexShader.stage = RenderSys::ShaderStage::Vertex;
    renderer.SetShader(vertexShader);
    RenderSys::Shader fragmentShader("Fragment", kFragmentShader);
    fragmentShader.type = RenderSys::ShaderType::SPIRV;
    fragmentShader.stage = RenderSys::ShaderStage::Fragment;
    fragmentShader.SetIncludeDirectory(shaderDirectory);
    renderer.SetShader(fragmentShader);

    std::vector<RenderSys::VertexAttribute> attributes(3);
    attributes[0].location = 0;
    attributes[0].format = RenderSys::VertexFormat::Float32x3;
    attributes[0].offset = offsetof(RenderSys::Vertex, position);
    attributes[1].location = 1;
    attributes[1].format = RenderSys::VertexFormat::Float32x3;
    attributes[1].offset = offsetof(RenderSys::Vertex, normal);
    attributes[2].location = 2;
    attributes[2].format = RenderSys::VertexFormat::Float32x4;
    attributes[2].offset = offsetof(RenderSys::Vertex, tangent);
    RenderSys::VertexBufferLayout layout;
    layout.attributeCount = static_cast<uint32_t>(attributes.size());
    layout.attributes = attributes.data();
    layout.arrayStride = sizeof(RenderSys::Vertex);
    layout.stepMode = RenderSys::VertexStepMode::Vertex;

    // Both windings, so the check does not depend on the renderer's cull mode
    std::vector<uint32_t> indices = mesh.m_meshData->indices;
    indices.insert(indices.end(), mesh.m_meshData->indices.rbegin(), mesh.m_meshData->indices.rend());
    const uint32_t vertexBufferID = renderer.SetVertexBufferData(mesh.m_meshData->getVertexBufferForRenderer(), layout);
    renderer.SetIndexBufferData(vertexBufferID, indices);

    std::vector<RenderSys::BindGroupLayoutEntry> bindings(1);
    bindings[0].setDefault();
    bindings[0].binding = 0;
    bindings[0].visibility = RenderSys::ShaderStage::Fragment;
    bindings[0].buffer.type = RenderSys::BufferBindingType::Uniform;
    bindings[0].buffer.minBindingSize = sizeof(Uniforms);
    bindings[0].buffer.hasDynamicOffset = false;
    renderer.CreateUniformBuffer(0, sizeof(Uniforms), 1);
    renderer.CreateBindGroup(bindings);
    renderer.CreatePipeline();
    renderer.SetClearColor({0.0f, 0.0f, 0.0f, 1.0f});
    renderer.OnResize(kWidth, kHeight);

    bool ok = CheckDrawnNormals(renderer, vertexBufferID, {0, 0.6f, 0.8f, 1}, {0, 0.6f, 0.8f}, {0, 0.6f, 0.8f}, "green leans up on both sides");
    ok &= CheckDrawnNormals(renderer, vertexBufferID, {0.6f, 0, 0.8f, 1}, {-0.6f, 0, 0.8f}, {0.6f, 0, 0.8f}, "red leans where U grows");
    ok &= CheckDrawnNormals(renderer, vertexBufferID, {0.6f, 0, 0.8f, 0}, {0, 0, 1}, {0, 0, 1}, "without tangents the vertex normal is used");
    return ok;
}

bool RunMirrored(RenderSys::Renderer3D& renderer)
{
    const auto modelPath = std::filesystem::temp_directory_path() / "rendersys_tangent_generation.gltf";
    std::ofstream(modelPath) << kModel;

    bool ok = CheckGeneratorEdgeCases();
    RenderSys::Scene scene;
    RenderSys::Model model(scene);
    const bool loaded = model.load(modelPath);
    std::filesystem::remove(modelPath);
    if (!Expect(loaded, "the model loads"))
        return false;

    const auto view = scene.m_Registry.view<RenderSys::MeshComponent>();
    if (!Expect(view.begin() != view.end(), "the model has a mesh"))
        return false;
    const RenderSys::Mesh& mesh = *view.get<RenderSys::MeshComponent>(view.front()).m_Mesh;
    if (!CheckMirroredMesh(mesh))
        return false;
    ok &= CheckSkinning(model, mesh);
    ok &= DrawAndCheck(renderer, mesh);
    return ok;
}

struct Agreement
{
    size_t corners = 0;
    size_t sameDirection = 0; // within about 2.6 degrees
    size_t sameHandedness = 0;
    size_t welded = 0;
    size_t split = 0;
    size_t failed = 0;
    double milliseconds = 0.0;
};

void CompareSubMesh(const RenderSys::MeshData& data, const RenderSys::SubMesh& subMesh, Agreement& agreement)
{
    // Rebuild the primitive without tangents, as an exporter that leaves them out would write it
    const auto lessBytes = [](const RenderSys::ModelVertex& a, const RenderSys::ModelVertex& b) { return std::memcmp(&a, &b, sizeof(a)) < 0; };
    std::map<RenderSys::ModelVertex, uint32_t, decltype(lessBytes)> unique(lessBytes);
    std::vector<RenderSys::ModelVertex> vertices;
    std::vector<uint32_t> indices;
    for (uint32_t i = 0; i < subMesh.m_IndexCount; i++)
    {
        RenderSys::ModelVertex vertex = data.vertices[data.indices[subMesh.m_FirstIndex + i]];
        vertex.tangent = glm::vec4(0.0f);
        const auto [entry, isNew] = unique.emplace(vertex, static_cast<uint32_t>(vertices.size()));
        if (isNew)
            vertices.push_back(vertex);
        indices.push_back(entry->second);
    }
    const size_t weldedCount = vertices.size();

    const auto start = std::chrono::steady_clock::now();
    if (!RenderSys::GenerateTangents(vertices, indices))
        agreement.failed++;
    agreement.milliseconds += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    agreement.welded += weldedCount;
    agreement.split += vertices.size() - weldedCount;

    for (uint32_t i = 0; i < subMesh.m_IndexCount; i++)
    {
        const glm::vec4& stored = data.vertices[data.indices[subMesh.m_FirstIndex + i]].tangent;
        const glm::vec4& generated = vertices[indices[i]].tangent;
        agreement.corners++;
        agreement.sameDirection += glm::dot(glm::vec3(stored), glm::vec3(generated)) > 0.999f;
        agreement.sameHandedness += stored.w == generated.w;
    }
}

bool RunSponza()
{
    RenderSys::Scene scene;
    RenderSys::Model model(scene);
    if (!Expect(model.load(RESOURCE_DIR "/Models/Sponza/glTF/Sponza.gltf"), "Sponza loads"))
        return false;

    Agreement agreement;
    const auto view = scene.m_Registry.view<RenderSys::MeshComponent>();
    for (const auto entity : view)
    {
        const RenderSys::Mesh& mesh = *view.get<RenderSys::MeshComponent>(entity).m_Mesh;
        for (const RenderSys::SubMesh& subMesh : mesh.subMeshes)
            if (subMesh.m_Material && (subMesh.m_Material->GetMaterialProperties().m_features & RenderSys::HAS_NORMAL_MAP))
                CompareSubMesh(*mesh.m_meshData, subMesh, agreement);
    }

    const double direction = 100.0 * agreement.sameDirection / std::max<size_t>(agreement.corners, 1);
    const double handedness = 100.0 * agreement.sameHandedness / std::max<size_t>(agreement.corners, 1);
    printf("  %zu corners: direction agrees at %.3f %%, handedness at %.3f %%\n"
           "  %zu vertices without tangents, %zu added by splitting, %.0f ms\n",
           agreement.corners, direction, handedness, agreement.welded, agreement.split, agreement.milliseconds);
    bool ok = Expect(agreement.corners > 700000 && agreement.failed == 0, "every normal-mapped primitive gets tangents");
    ok &= Expect(direction > 99.0, "directions agree with the stored tangents");
    ok &= Expect(handedness > 99.0, "handedness agrees with the stored tangents");
    return ok;
}

} // namespace

int main(int argc, char** argv)
{
    const std::string part = argc == 2 ? argv[1] : "";
    if (part != "mirrored" && part != "sponza")
    {
        printf("usage: TangentGeneration mirrored|sponza\n");
        return EXIT_FAILURE;
    }

    RenderSys::Vulkan::ContextCreateInfo createInfo;
    createInfo.applicationName = "TangentGeneration";
    createInfo.validation = true;
    if (!RenderSys::Vulkan::CreateContext(createInfo))
        return EXIT_FAILURE;

    auto renderer = std::make_unique<RenderSys::Renderer3D>();
    renderer->Init(); // loading textures needs its command pool
    const bool ok = part == "mirrored" ? RunMirrored(*renderer) : RunSponza();
    renderer->Destroy();
    renderer.reset();
    const uint32_t validationErrors = RenderSys::Vulkan::GetValidationErrorCount();
    const bool validationOn = RenderSys::Vulkan::IsValidationEnabled();
    RenderSys::Vulkan::DestroyContext();

    printf("tangents %s, validation %s, errors: %u\n", ok ? "match" : "DIFFER", validationOn ? "on" : "off", validationErrors);
    return ok && validationErrors == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
