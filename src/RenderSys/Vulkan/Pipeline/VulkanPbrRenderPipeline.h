#pragma once
#include <RenderSys/Vulkan/VulkanContext.h>
#include <RenderSys/Vulkan/VulkanVertex.h>
#include <vector>

namespace RenderSys
{
namespace Vulkan 
{

class PbrRenderPipeline
{

public:
    // Doesn't take ownership of the layout, which can be shared with other pipelines
    PbrRenderPipeline(VkRenderPass renderPass, 
                        VkPipelineLayout pipelineLayout,
                        const Vulkan::VertexInputLayout& vertexInputLayout, 
                        const std::vector<VkPipelineShaderStageCreateInfo>& shaderStageInfos,
                        VkFrontFace frontFace);
    ~PbrRenderPipeline();

    PbrRenderPipeline(const PbrRenderPipeline&) = delete;
    PbrRenderPipeline& operator=(const PbrRenderPipeline&) = delete;
    PbrRenderPipeline(PbrRenderPipeline&&) = delete;
    PbrRenderPipeline& operator=(PbrRenderPipeline&&) = delete;

    VkPipeline GetPipeline() const { return m_Pipeline; }

private:
    void CreatePipeline(VkRenderPass renderPass, VkPipelineLayout pipelineLayout, const Vulkan::VertexInputLayout &vertexInputLayout,
                        const std::vector<VkPipelineShaderStageCreateInfo> &shaderStageInfos, VkFrontFace frontFace);

    VkPipeline m_Pipeline = VK_NULL_HANDLE;
};


} // namespace Vulkan
} // namespace RenderSys