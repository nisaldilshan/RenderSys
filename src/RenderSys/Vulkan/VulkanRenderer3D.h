#pragma once

#include <array>
#include <stdint.h>
#include <stddef.h>
#include <glm/ext.hpp>
#include <vk_mem_alloc.h>
#include <RenderSys/Vulkan/VulkanContext.h>
#include <RenderSys/RenderUtil.h>
#include <RenderSys/Shader.h>
#include <RenderSys/Buffer.h>
#include <RenderSys/Texture.h>
#include <RenderSys/Scene/Mesh.h>
#include <RenderSys/Components/MeshComponent.h>
#include <RenderSys/Vulkan/VulkanVertex.h>
#include <RenderSys/Vulkan/VulkanRendererUtils.h>
#include <RenderSys/Vulkan/VulkanGpuTimer.h>
#include <RenderSys/GpuTiming.h>
#include <entt/entt.hpp>


namespace RenderSys
{
namespace Vulkan
{

class ShadowMap;
class PbrRenderPipeline;
class ShadowRenderPipeline;

} // namespace Vulkan

struct VulkanCPUImageCopyData
{
    VkBuffer stagingBuffer = VK_NULL_HANDLE;
    VmaAllocation stagingBufferMemory = VK_NULL_HANDLE;
    std::vector<uint8_t> imageData;
    VmaAllocationInfo stagingAllocInfo; // To get the mapped pointer
};

struct VulkanShaderData 
{
    VkPipelineShaderStageCreateInfo shaderStageInfo;
    std::vector<uint32_t> compiledShader;
};

class VulkanRenderer3D
{
public:
    VulkanRenderer3D();
    ~VulkanRenderer3D();

    bool Init();
    void CreateImageToRender(uint32_t width, uint32_t height);
    void CreateDepthImage();
    void CreateShader(RenderSys::Shader& shader);
    void CreatePipeline(RenderSys::Handedness cameraHandedness);
    void CreateFrameBuffer();
    uint32_t CreateVertexBuffer(const RenderSys::VertexBuffer& bufferData, RenderSys::VertexBufferLayout bufferLayout);
    void CreateIndexBuffer(uint32_t vertexBufferID, const std::vector<uint32_t> &bufferData);
    void CreateSkinVertexBuffer(uint32_t vertexBufferID, const std::vector<RenderSys::SkinVertex>& skinVertices);
    void SetClearColor(glm::vec4 clearColor);
    void CreateBindGroup(const std::vector<RenderSys::BindGroupLayoutEntry>& bindGroupLayoutEntries);
    void CreateUniformBuffer(uint32_t binding, uint32_t sizeOfOneUniform);
    // Textures get created as a part of main bindgroup
    void CreateTexture(uint32_t binding, const std::shared_ptr<RenderSys::Texture> texture);
    void SetUniformData(uint32_t binding, const void* bufferData);
    void BindResources();
    void Render();
    void RenderIndexed();
    void RenderMesh(const RenderSys::MeshComponent& meshComponent, const uint32_t instanceCount, const bool shadowPass = false);
    void DrawPlane();
    void DrawCube();
    uint64_t GetDescriptorSet();
    void BeginRenderPass();
    void EndRenderPass();

    void CreateShadowMap(uint32_t mapWidth, uint32_t mapHeight);
    void CreateShadowPipeline(RenderSys::CullMode cullMode);
    void SetShadowDepthBias(float constantFactor, float slopeFactor);
    void BeginShadowMapPass();
    void RenderShadowMap(entt::registry& entityRegistry);
    void EndShadowMapPass();

    void DestroyImages();
    void Destroy();
    void ResetCommandBuffer();
    void SubmitCommandBuffer();

    uint64_t GetShadowMapImGuiTexture() const;
    std::vector<uint8_t>& GetRenderedImageDataToCPUSide();

    bool IsGpuTimingSupported() const { return m_gpuTimer.IsSupported(); }
    void SetGpuTimingEnabled(bool enabled) { m_gpuTimer.SetEnabled(enabled); }
    bool IsGpuTimingEnabled() const { return m_gpuTimer.IsEnabled(); }
    const GpuFrameTimings& GetGpuTimings() const { return m_gpuTimer.GetTimings(); }

private:
    void RenderSubMesh(const RenderSys::SubMesh& subMesh, const RenderSys::Resource& resource, const Vulkan::VertexIndexBufferInfo& vertexIndexBufferInfo,
                       const uint32_t firstInstance, const uint32_t instanceCount);
    void BindPipeline(VkPipeline pipeline);
    // The stages of a pipeline, from the shaders set under these names. Empty, after logging, if one is missing.
    std::vector<VkPipelineShaderStageCreateInfo> GetShaderStages(const std::string& vertexShader, const std::string& fragmentShader) const;
    Vulkan::VertexInputLayout GetSkinnedVertexInputLayout() const; // m_vertexInputLayout and the SkinVertex buffer
    void CreatePipelineLayout();
    void CreateDefaultTextureSampler();
    void CreateRenderPass();
    void CreateCommandBuffers();
    std::shared_ptr<VkPipelineShaderStageCreateInfo> CreateShaderModule(const VkShaderModuleCreateInfo& shaderModuleCreateInfo, const RenderSys::ShaderStage& stage);
    void CreateImageCopyBuffers();
    void DestroyRenderPass();
    void DestroyBuffers();
    void DestroyShaders();
    void DestroyTextures();
    void DestroyBindGroup();

    uint32_t m_width = 0;
    uint32_t m_height = 0;
    VkImage m_ImageToRenderInto = VK_NULL_HANDLE;
    VmaAllocation m_renderImageMemory = VK_NULL_HANDLE;
    VkImage m_depthimage = VK_NULL_HANDLE;
    VmaAllocation m_depthimageMemory = VK_NULL_HANDLE;
    VkImageView m_depthimageView = VK_NULL_HANDLE;

    VkSampler m_defaultTextureSampler = VK_NULL_HANDLE;
    std::unique_ptr<Vulkan::RenderTarget> m_finalRenderTarget;
    std::unordered_map<std::string, VulkanShaderData> m_shaderMap;

    std::unique_ptr<Vulkan::PbrRenderPipeline> m_pbrRenderPipeline;
    std::unique_ptr<Vulkan::PbrRenderPipeline> m_skinnedPbrRenderPipeline; // null without a (working) "Skinned-Vertex" shader
    VkPipeline m_boundPipeline = VK_NULL_HANDLE; // in m_commandBuffer

    VkFramebuffer m_frameBuffer = VK_NULL_HANDLE;
    VkRenderPass m_renderpass = VK_NULL_HANDLE;
    VkCommandBuffer m_commandBuffer = VK_NULL_HANDLE;

    Vulkan::VertexInputLayout m_vertexInputLayout;
    std::unordered_map<uint32_t, std::shared_ptr<Vulkan::VertexIndexBufferInfo>> m_vertexIndexBufferInfoMap;

    VkDescriptorPool m_bindGroupPool = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_mainBindGroupLayout = VK_NULL_HANDLE;
    VkDescriptorSet m_mainBindGroup = VK_NULL_HANDLE;
    // Shared by all the pipelines, skinned or not, main and shadow pass. Made with the main bind group.
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;

    std::unordered_map<uint32_t, std::shared_ptr<RenderSys::VulkanTexture>> m_textures;
    // map bindingNumber to tuple -> <VkDescriptorBufferInfo, uniformBufferMemory, mappedBuffer>
    std::unordered_map<uint32_t, std::tuple<VkDescriptorBufferInfo, VmaAllocation, void*>> m_uniformBuffers;
    VkClearColorValue m_clearColor = { 0.0f, 0.0f, 0.0f, 1.0f };

    std::shared_ptr<RenderSys::Vulkan::ShadowMap> m_shadowMap;
    std::unique_ptr<Vulkan::ShadowRenderPipeline> m_shadowRenderPipeline;
    std::unique_ptr<Vulkan::ShadowRenderPipeline> m_skinnedShadowRenderPipeline; // null without a (working) "Skinned-Shadow-Vertex" shader
    float m_shadowDepthBiasConstant = 0.0f;
    float m_shadowDepthBiasSlope = 0.0f;
    // The shadow map's depth as greyscale for ImGui::Image, through a plain (non-compare) sampler.
    // It lives as long as the shadow map, unlike the viewport images that a resize recreates.
    std::unique_ptr<Vulkan::RenderTarget> m_shadowMapImGuiTarget;
    bool m_shadowMapWritten = false; // until a shadow pass has run, the map is in no layout a sampler may read
    std::unique_ptr<VulkanCPUImageCopyData> m_cpuImageData;
    Vulkan::GpuTimer m_gpuTimer;
};

}