// Checks transformNormal (src/resources/Shaders/normal-transform.glsl), which the instanced vertex shaders use to move
// vertex normals into world space. Each case draws one triangle whose vertex shader transforms a normal and writes
// it as a colour; the read-back colour must match the inverse transpose of the model matrix, computed here on the
// CPU. The cases cover non-uniform scale, shear (a rotation under a non-uniform scale), a mirror and a small uniform
// scale. Multiplying by the model matrix, as the shaders did before, fails the first three.
// Needs a Vulkan device. Exits with 0 on success.
#include <RenderSys/Renderer3D.h>
#include <RenderSys/Vulkan/VulkanContext.h>

#include <glm/ext.hpp>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace
{

struct Uniforms
{
    glm::mat4 modelMatrix;
    glm::vec4 normal;
};
static_assert(sizeof(Uniforms) % 16 == 0);

constexpr uint32_t kWidth = 64;
constexpr uint32_t kHeight = 64;

const char* kVertexShader = R"(
    #version 450 core
    #include "normal-transform.glsl"
    layout(binding = 0) uniform Uniforms { mat4 modelMatrix; vec4 normal; } ubo;
    layout(location = 0) in vec3 aPos;
    layout(location = 0) flat out vec3 out_normal;
    void main()
    {
        gl_Position = vec4(aPos, 1.0);
        out_normal = transformNormal(ubo.modelMatrix, ubo.normal.xyz);
    }
)";

// The unit normal, from [-1, 1] to [0, 1] per channel
const char* kFragmentShader = R"(
    #version 450
    layout(location = 0) flat in vec3 in_normal;
    layout(location = 0) out vec4 FragColor;
    void main() { FragColor = vec4(normalize(in_normal) * 0.5 + 0.5, 1.0); }
)";

struct Case
{
    const char* name;
    glm::mat4 modelMatrix;
    glm::vec3 normal;
};

glm::mat4 Rotate(float degrees, const glm::vec3& axis) { return glm::rotate(glm::mat4(1.0f), glm::radians(degrees), axis); }
glm::mat4 Scale(float x, float y, float z) { return glm::scale(glm::mat4(1.0f), glm::vec3(x, y, z)); }

std::vector<Case> Cases()
{
    return {
        {"non-uniform scale (1, 4, 1)", Scale(1, 4, 1), glm::normalize(glm::vec3(1, 1, 0))},
        {"shear: scale (1, 3, 1) * rotate 45 deg about Z", Scale(1, 3, 1) * Rotate(45, {0, 0, 1}), {1, 0, 0}},
        {"mirror: scale (-1, 1, 2) * rotate 30 deg about Y", Scale(-1, 1, 2) * Rotate(30, {0, 1, 0}), glm::normalize(glm::vec3(1, 0, 1))},
        {"uniform scale 0.05 * rotate 60 deg about X", Rotate(60, {1, 0, 0}) * Scale(0.05f, 0.05f, 0.05f), {0, 1, 0}},
    };
}

void RenderFrame(RenderSys::Renderer3D& renderer, const Uniforms& uniforms)
{
    renderer.BeginFrame();
    renderer.BeginRenderPass();
    renderer.SetUniformBufferData(0, &uniforms, 0);
    renderer.BindResources();
    renderer.RenderIndexed(0);
    renderer.EndRenderPass();
    renderer.EndFrame();
}

bool CheckCase(RenderSys::Renderer3D& renderer, const Case& c)
{
    RenderFrame(renderer, Uniforms{c.modelMatrix, glm::vec4(c.normal, 0.0f)});

    const glm::vec3 expected = glm::normalize(glm::transpose(glm::inverse(glm::mat3(c.modelMatrix))) * c.normal);
    const glm::vec3 modelOnly = glm::normalize(glm::mat3(c.modelMatrix) * c.normal);

    const std::vector<uint8_t>& image = renderer.GetRenderedImageData();
    if (image.size() != kWidth * kHeight * 4)
    {
        printf("  read back %zu bytes, expected %u\n", image.size(), kWidth * kHeight * 4);
        return false;
    }
    const uint8_t* pixel = &image[((kHeight / 2) * kWidth + kWidth / 2) * 4];
    const glm::vec3 actual = glm::vec3(pixel[0], pixel[1], pixel[2]) / 255.0f * 2.0f - 1.0f;

    // 8-bit channels hold the normal to about 0.008; allow two steps
    const bool match = glm::all(glm::lessThanEqual(glm::abs(actual - expected), glm::vec3(0.016f)));
    printf("  %s\n    gpu (% .3f % .3f % .3f), inverse transpose (% .3f % .3f % .3f): %s\n"
           "    (model matrix alone would give (% .3f % .3f % .3f))\n",
           c.name, actual.x, actual.y, actual.z, expected.x, expected.y, expected.z, match ? "ok" : "MISMATCH",
           modelOnly.x, modelOnly.y, modelOnly.z);
    return match;
}

bool RenderAndCheck()
{
    auto renderer = std::make_unique<RenderSys::Renderer3D>();
    renderer->Init();

    RenderSys::Shader vertexShader("Vertex", kVertexShader);
    vertexShader.type = RenderSys::ShaderType::SPIRV;
    vertexShader.stage = RenderSys::ShaderStage::Vertex;
    vertexShader.SetIncludeDirectory(std::string(RESOURCE_DIR) + "/Shaders");
    renderer->SetShader(vertexShader);

    RenderSys::Shader fragmentShader("Fragment", kFragmentShader);
    fragmentShader.type = RenderSys::ShaderType::SPIRV;
    fragmentShader.stage = RenderSys::ShaderStage::Fragment;
    renderer->SetShader(fragmentShader);

    // One triangle over the centre of the image
    RenderSys::VertexBuffer vertices;
    vertices.resize(3);
    vertices[0].position = {-0.9f, -0.9f, 0.5f};
    vertices[1].position = { 0.9f, -0.9f, 0.5f};
    vertices[2].position = { 0.0f,  0.9f, 0.5f};

    RenderSys::VertexAttribute positionAttribute;
    positionAttribute.location = 0;
    positionAttribute.format = RenderSys::VertexFormat::Float32x3;
    positionAttribute.offset = offsetof(RenderSys::Vertex, position);

    RenderSys::VertexBufferLayout vertexLayout;
    vertexLayout.attributeCount = 1;
    vertexLayout.attributes = &positionAttribute;
    vertexLayout.arrayStride = sizeof(RenderSys::Vertex);
    vertexLayout.stepMode = RenderSys::VertexStepMode::Vertex;
    const auto vertexBufferID = renderer->SetVertexBufferData(vertices, vertexLayout);
    // Both windings, so the check does not depend on the renderer's cull mode
    renderer->SetIndexBufferData(vertexBufferID, {0, 1, 2, 0, 2, 1});

    std::vector<RenderSys::BindGroupLayoutEntry> bindings(1);
    bindings[0].setDefault();
    bindings[0].binding = 0;
    bindings[0].visibility = RenderSys::ShaderStage::Vertex;
    bindings[0].buffer.type = RenderSys::BufferBindingType::Uniform;
    bindings[0].buffer.minBindingSize = sizeof(Uniforms);
    bindings[0].buffer.hasDynamicOffset = false;
    renderer->CreateUniformBuffer(0, sizeof(Uniforms), 1);
    renderer->CreateBindGroup(bindings);
    renderer->CreatePipeline();

    renderer->SetClearColor({0.0f, 0.0f, 0.0f, 1.0f});
    renderer->OnResize(kWidth, kHeight);

    bool ok = true;
    for (const Case& c : Cases())
        ok &= CheckCase(*renderer, c);

    renderer->Destroy();
    return ok;
}

} // namespace

int main()
{
    RenderSys::Vulkan::ContextCreateInfo createInfo;
    createInfo.applicationName = "NormalTransform";
    createInfo.validation = true;
    if (!RenderSys::Vulkan::CreateContext(createInfo))
        return EXIT_FAILURE;

    const bool ok = RenderAndCheck();
    const uint32_t validationErrors = RenderSys::Vulkan::GetValidationErrorCount();
    RenderSys::Vulkan::DestroyContext();

    printf("normals %s, validation errors: %u\n", ok ? "match" : "DIFFER", validationErrors);
    return ok && validationErrors == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
