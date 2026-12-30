#pragma once
#include <RenderSys/Vulkan/VulkanContext.h>
#include <RenderSys/Vulkan/VulkanVertex.h>
#include <vector>

namespace RenderSys
{
namespace Vulkan 
{

class ShadowRenderPipeline
{

public:
    // The depth bias is dynamic state: set it with vkCmdSetDepthBias after binding the pipeline.
    // Doesn't take ownership of the layout, which can be shared with other pipelines.
    ShadowRenderPipeline(VkRenderPass renderPass,
                        VkPipelineLayout pipelineLayout,
                        const Vulkan::VertexInputLayout& vertexInputLayout,
                        const std::vector<VkPipelineShaderStageCreateInfo>& shaderStageInfos,
                        VkCullModeFlags cullMode);
    ~ShadowRenderPipeline();

    ShadowRenderPipeline(const ShadowRenderPipeline&) = delete;
    ShadowRenderPipeline& operator=(const ShadowRenderPipeline&) = delete;
    ShadowRenderPipeline(ShadowRenderPipeline&&) = delete;
    ShadowRenderPipeline& operator=(ShadowRenderPipeline&&) = delete;

    VkPipeline GetPipeline() const { return m_Pipeline; }

private:
    void CreatePipeline(VkRenderPass renderPass, VkPipelineLayout pipelineLayout, const Vulkan::VertexInputLayout &vertexInputLayout,
                        const std::vector<VkPipelineShaderStageCreateInfo> &shaderStageInfos,
                        VkCullModeFlags cullMode);

    VkPipeline m_Pipeline;
};


} // namespace Vulkan
} // namespace RenderSys