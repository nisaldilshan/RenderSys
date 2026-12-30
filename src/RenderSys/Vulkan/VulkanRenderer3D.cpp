#include "VulkanRenderer3D.h"

#include "VulkanRendererUtils.h"
#include "VulkanMemAlloc.h"
#include "VulkanTexture.h"
#include "VulkanMaterial.h"
#include "VulkanResource.h"
#include "VulkanShadowMap.h"
#include "Pipeline/VulkanPbrRenderPipeline.h"
#include "Pipeline/VulkanShadowRenderPipeline.h"

#include <RenderSys/Components/MeshComponent.h>
#include <RenderSys/Components/TransformComponent.h>
#include <RenderSys/Components/TagAndIDComponents.h>
#include <RenderSys/Material.h>
#include <RenderSys/MaterialFeatures.h>

#include <array>
#include <atomic>
#include <cstring>
#include <iostream>

namespace RenderSys
{

namespace
{
// RenderMesh runs every frame, so each kind of skipped draw is reported only the first time it happens
void ReportSkippedMesh(std::atomic<bool>& reported, const std::string& meshName, const char* reason)
{
    if (!reported.exchange(true, std::memory_order_relaxed))
        std::cerr << "RenderMesh: skipped mesh '" << meshName << "': " << reason << std::endl;
}

// Creates a buffer that holds a copy of data. If that fails, returns false after logging, with buffer and memory null.
bool CreateFilledBuffer(const VkBufferUsageFlags usage, const void* data, const VkDeviceSize byteSize, VkBuffer& buffer, VmaAllocation& memory)
{
    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = byteSize;
    bufferInfo.usage = usage;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo vmaAllocInfo{};
    vmaAllocInfo.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
    if (vmaCreateBuffer(RenderSys::Vulkan::GetMemoryAllocator(), &bufferInfo, &vmaAllocInfo, &buffer, &memory, nullptr) != VK_SUCCESS)
    {
        std::cout << "vkCreateBuffer() failed!" << std::endl;
        return false;
    }

    void* mapped = nullptr;
    if (vmaMapMemory(RenderSys::Vulkan::GetMemoryAllocator(), memory, &mapped) != VK_SUCCESS)
    {
        std::cout << "vkMapMemory() failed" << std::endl;
        vmaDestroyBuffer(RenderSys::Vulkan::GetMemoryAllocator(), buffer, memory);
        buffer = VK_NULL_HANDLE;
        memory = VK_NULL_HANDLE;
        return false;
    }
    std::memcpy(mapped, data, byteSize);
    vmaUnmapMemory(RenderSys::Vulkan::GetMemoryAllocator(), memory);
    return true;
}
} // namespace

VulkanRenderer3D::VulkanRenderer3D()
{
}

VulkanRenderer3D::~VulkanRenderer3D()
{
}

bool VulkanRenderer3D::Init()
{
    CreateRenderPass();
    CreateCommandBuffers();
    CreateDefaultTextureSampler();
    RenderSys::CreateMaterialBindGroupPool();
    RenderSys::CreateMaterialBindGroupLayout();
    RenderSys::CreateResourceBindGroupPool();
    RenderSys::CreateResourceBindGroupLayout();
    m_gpuTimer.Init();
    return true;
}

void VulkanRenderer3D::CreateImageToRender(uint32_t width, uint32_t height)
{
    m_width = width;
    m_height = height;

    VkImageCreateInfo renderImageInfo{};
    renderImageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    renderImageInfo.imageType = VK_IMAGE_TYPE_2D;
    renderImageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
    renderImageInfo.extent = VkExtent3D{m_width, m_height, 1};
    renderImageInfo.mipLevels = 1;
    renderImageInfo.arrayLayers = 1;
    renderImageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    renderImageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    renderImageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT; // TRANSFER_SRC: GetRenderedImageData copies it out
    renderImageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    renderImageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;
    allocInfo.requiredFlags = VkMemoryPropertyFlags(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    if (vmaCreateImage(RenderSys::Vulkan::GetMemoryAllocator(), &renderImageInfo, &allocInfo, &m_ImageToRenderInto, &m_renderImageMemory, nullptr) != VK_SUCCESS) 
    {
        assert(false);
    }

    const auto finalRenderTargetView = RenderSys::Vulkan::CreateImageView(m_ImageToRenderInto, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT);
    m_finalRenderTarget = RenderSys::Vulkan::CreateRenderTarget(finalRenderTargetView, m_defaultTextureSampler);

    // CPU readback staging buffers are created lazily in GetRenderedImageDataToCPUSide().
}

void VulkanRenderer3D::CreateDepthImage()
{
    VkImageCreateInfo depthImageInfo{};
    depthImageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    depthImageInfo.imageType = VK_IMAGE_TYPE_2D;
    depthImageInfo.format = Vulkan::GetDepthFormat();
    depthImageInfo.extent = VkExtent3D{m_width, m_height, 1};
    depthImageInfo.mipLevels = 1;
    depthImageInfo.arrayLayers = 1;
    depthImageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    depthImageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    depthImageInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    depthImageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    depthImageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;
    allocInfo.requiredFlags = VkMemoryPropertyFlags(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    if (vmaCreateImage(RenderSys::Vulkan::GetMemoryAllocator(), &depthImageInfo, &allocInfo, &m_depthimage, &m_depthimageMemory, nullptr) != VK_SUCCESS) 
    {
        assert(false);
    }

    m_depthimageView = RenderSys::Vulkan::CreateImageView(m_depthimage, Vulkan::GetDepthFormat(), VK_IMAGE_ASPECT_DEPTH_BIT);
}

void VulkanRenderer3D::CreateShader(RenderSys::Shader& shader)
{
    assert(shader.type == RenderSys::ShaderType::SPIRV);
    auto shaderMapIter = m_shaderMap.find(shader.GetName());
    if (shaderMapIter != m_shaderMap.end())
    {
        std::cout << "Shader exists!, Name:" << shader.GetName() << std::endl;
        assert(false);
        return;
    }

    auto res = shader.Compile();
    assert(res);
    std::vector<uint32_t> compiledShader = shader.GetCompiledShader();
    

    VkShaderModuleCreateInfo shaderCreateInfo{};
    shaderCreateInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    shaderCreateInfo.codeSize = sizeof(uint32_t) * compiledShader.size();
    shaderCreateInfo.pCode = compiledShader.data();

    auto stageInfo = CreateShaderModule(shaderCreateInfo, shader.stage);
    if (stageInfo)
    {
        std::cout << "Created Shader module, Name:" << shader.GetName() << ", Ptr:" << stageInfo->module << std::endl;
        m_shaderMap.emplace(shader.GetName(), VulkanShaderData{*stageInfo, compiledShader});
    }
    else
    {
        assert(false);
    }
}

std::shared_ptr<VkPipelineShaderStageCreateInfo> VulkanRenderer3D::CreateShaderModule(const VkShaderModuleCreateInfo& shaderModuleCreateInfo, const RenderSys::ShaderStage& stage)
{
    VkShaderModule shaderModule = VK_NULL_HANDLE;
    if (vkCreateShaderModule(Vulkan::GetDevice(), &shaderModuleCreateInfo, nullptr, &shaderModule) != VK_SUCCESS) {
        std::cout << "could not load vertex shader" << std::endl;
        return nullptr;
    }

    if (shaderModule == VK_NULL_HANDLE) {
        std::cout << "error: could not load shaders" << std::endl;
        return nullptr;
    }

    VkShaderStageFlagBits shaderStageBits;
    if (stage == RenderSys::ShaderStage::Vertex) {
        shaderStageBits = VK_SHADER_STAGE_VERTEX_BIT;
    }
    else if (stage == RenderSys::ShaderStage::Fragment) {
        shaderStageBits = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    else {
        return nullptr;
    }
    auto stageInfo = std::make_shared<VkPipelineShaderStageCreateInfo>();
    stageInfo->sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stageInfo->stage = shaderStageBits;
    stageInfo->module = shaderModule;
    stageInfo->pName = "main"; // entrypoint

    return stageInfo;
}

void VulkanRenderer3D::DestroyImages()
{
    vkQueueWaitIdle(Vulkan::GetQueue());

    if (m_frameBuffer)
    {
        vkDeviceWaitIdle(Vulkan::GetDevice());
        vkDestroyFramebuffer(Vulkan::GetDevice(), m_frameBuffer, nullptr);
        m_frameBuffer = VK_NULL_HANDLE;
    }

    if (m_finalRenderTarget)
    {
        Vulkan::DestroyRenderTarget(*m_finalRenderTarget);
    }
    m_finalRenderTarget.reset();

    if (m_ImageToRenderInto != VK_NULL_HANDLE)
    {
        vmaDestroyImage(RenderSys::Vulkan::GetMemoryAllocator(), m_ImageToRenderInto, m_renderImageMemory);
        m_ImageToRenderInto = VK_NULL_HANDLE;
    }

    if (m_depthimageView != VK_NULL_HANDLE)
    {
        vkDestroyImageView(Vulkan::GetDevice(), m_depthimageView, nullptr);
        m_depthimageView = VK_NULL_HANDLE;
    }
    if (m_depthimage != VK_NULL_HANDLE)
    {
        vmaDestroyImage(RenderSys::Vulkan::GetMemoryAllocator(), m_depthimage, m_depthimageMemory);
        m_depthimage = VK_NULL_HANDLE;
    }

    if (m_cpuImageData) 
    {
        vmaDestroyBuffer(RenderSys::Vulkan::GetMemoryAllocator(), m_cpuImageData->stagingBuffer, m_cpuImageData->stagingBufferMemory);
        m_cpuImageData.reset();
    }
}

void VulkanRenderer3D::DestroyBindGroup()
{
    if (m_mainBindGroup && m_bindGroupPool)
    {
        vkDeviceWaitIdle(Vulkan::GetDevice());
        // when you destroy a descriptor pool, all descriptor sets allocated from that pool are automatically destroyed
        vkDestroyDescriptorPool(Vulkan::GetDevice(), m_bindGroupPool, nullptr);
        m_mainBindGroup = VK_NULL_HANDLE;
        m_bindGroupPool = VK_NULL_HANDLE;
    }

    if (m_pipelineLayout)
    {
        vkDestroyPipelineLayout(Vulkan::GetDevice(), m_pipelineLayout, nullptr);
        m_pipelineLayout = VK_NULL_HANDLE;
    }

    if (m_mainBindGroupLayout)
    {
        vkDestroyDescriptorSetLayout(Vulkan::GetDevice(), m_mainBindGroupLayout, nullptr);
        m_mainBindGroupLayout = VK_NULL_HANDLE;
    }
}

void VulkanRenderer3D::DestroyBuffers()
{
    for (auto [id, vertexIndexBufferInfo] : m_vertexIndexBufferInfoMap)
    {
        if (vertexIndexBufferInfo->m_vertexBuffer != VK_NULL_HANDLE && vertexIndexBufferInfo->m_vertexBufferMemory != VK_NULL_HANDLE)
        {
            vmaDestroyBuffer(RenderSys::Vulkan::GetMemoryAllocator(), vertexIndexBufferInfo->m_vertexBuffer, vertexIndexBufferInfo->m_vertexBufferMemory);
            vertexIndexBufferInfo->m_vertexBuffer = VK_NULL_HANDLE;
            vertexIndexBufferInfo->m_vertexBufferMemory = VK_NULL_HANDLE;
        }
    
        if (vertexIndexBufferInfo->m_indexBuffer != VK_NULL_HANDLE && vertexIndexBufferInfo->m_indexBufferMemory != VK_NULL_HANDLE)
        {
            vmaDestroyBuffer(RenderSys::Vulkan::GetMemoryAllocator(), vertexIndexBufferInfo->m_indexBuffer, vertexIndexBufferInfo->m_indexBufferMemory);
            vertexIndexBufferInfo->m_indexBuffer = VK_NULL_HANDLE;
            vertexIndexBufferInfo->m_indexBufferMemory = VK_NULL_HANDLE;
        }

        if (vertexIndexBufferInfo->m_skinVertexBuffer != VK_NULL_HANDLE)
        {
            vmaDestroyBuffer(RenderSys::Vulkan::GetMemoryAllocator(), vertexIndexBufferInfo->m_skinVertexBuffer, vertexIndexBufferInfo->m_skinVertexBufferMemory);
            vertexIndexBufferInfo->m_skinVertexBuffer = VK_NULL_HANDLE;
            vertexIndexBufferInfo->m_skinVertexBufferMemory = VK_NULL_HANDLE;
        }
    }
    m_vertexIndexBufferInfoMap.clear();

    for (auto& [_ , uniformBufferTuple] : m_uniformBuffers)
    {
        VkDescriptorBufferInfo& bufferInfo = std::get<0>(uniformBufferTuple);
        VmaAllocation& uniformBufferMemory = std::get<1>(uniformBufferTuple);
        vmaDestroyBuffer(RenderSys::Vulkan::GetMemoryAllocator(), bufferInfo.buffer, uniformBufferMemory);
    }
    m_uniformBuffers.clear();

    if (RenderSys::Vulkan::GetCommandPool())
    {
        // when you destroy a command pool, all command buffers allocated from that pool are automatically destroyed
        RenderSys::Vulkan::DestroyCommandPool();
    }   
    m_commandBuffer = VK_NULL_HANDLE; 
}

void VulkanRenderer3D::DestroyShaders()
{
    for (auto& [shaderName, shaderData] : m_shaderMap)
    {
        vkDestroyShaderModule(Vulkan::GetDevice(), shaderData.shaderStageInfo.module, nullptr);
    }

    m_shaderMap.clear();
}

void VulkanRenderer3D::CreateBindGroup(const std::vector<RenderSys::BindGroupLayoutEntry>& bindGroupLayoutEntries)
{
    assert(bindGroupLayoutEntries.size() >= 1);
    assert(!m_mainBindGroupLayout && !m_bindGroupPool && !m_mainBindGroup);

    std::unordered_map<VkDescriptorType, uint32_t> descriptorTypeCountMap;
    std::vector<VkDescriptorSetLayoutBinding> mainBindGroupBindings;
    for (const auto &bindGroupLayoutEntry : bindGroupLayoutEntries)
    {
        auto vkBinding = RenderSys::Vulkan::GetVulkanBindGroupLayoutEntry(bindGroupLayoutEntry);
        mainBindGroupBindings.push_back(vkBinding);

        auto mapIter = descriptorTypeCountMap.find(vkBinding.descriptorType);
        if (mapIter != descriptorTypeCountMap.end())
        {
            mapIter->second++;
        }
        else
        {
            descriptorTypeCountMap.insert({vkBinding.descriptorType, 1});
        }
    }

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = mainBindGroupBindings.size();
    layoutInfo.pBindings = mainBindGroupBindings.data();

    if (vkCreateDescriptorSetLayout(Vulkan::GetDevice(), &layoutInfo, nullptr, &m_mainBindGroupLayout) != VK_SUCCESS) {
        throw std::runtime_error("failed to create descriptor set layout!");
    }
    CreatePipelineLayout();

    std::vector<VkDescriptorPoolSize> poolSizes;
    poolSizes.reserve(descriptorTypeCountMap.size());
    for (const auto& [type, size] : descriptorTypeCountMap) {
        poolSizes.emplace_back(VkDescriptorPoolSize{type, size}); 
    }

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.poolSizeCount = poolSizes.size();
    poolInfo.pPoolSizes = poolSizes.data();
    poolInfo.maxSets = 1;

    if (vkCreateDescriptorPool(Vulkan::GetDevice(), &poolInfo, nullptr, &m_bindGroupPool) != VK_SUCCESS) {
        throw std::runtime_error("failed to create descriptor pool!");
    }

    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = m_bindGroupPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &m_mainBindGroupLayout;

    if (vkAllocateDescriptorSets(Vulkan::GetDevice(), &allocInfo, &m_mainBindGroup) != VK_SUCCESS) {
        throw std::runtime_error("failed to allocate descriptor sets!");
    }

    for (auto& bindGroupBinding : mainBindGroupBindings)
    {
        VkWriteDescriptorSet descriptorWrite{};
        descriptorWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        descriptorWrite.dstSet = m_mainBindGroup;
        descriptorWrite.dstBinding = bindGroupBinding.binding;
        descriptorWrite.dstArrayElement = 0;
        descriptorWrite.descriptorType = bindGroupBinding.descriptorType;
        descriptorWrite.descriptorCount = 1;
        descriptorWrite.pBufferInfo = nullptr;
        descriptorWrite.pImageInfo = nullptr;
        descriptorWrite.pTexelBufferView = nullptr; // Optional

        const auto& uniformBufferIter = m_uniformBuffers.find(bindGroupBinding.binding);
        if (uniformBufferIter != m_uniformBuffers.end())
        {
            VkDescriptorBufferInfo& bufferInfo = std::get<0>(uniformBufferIter->second);
            descriptorWrite.pBufferInfo = &bufferInfo;
        }
        
        const auto& textureIter = m_textures.find(bindGroupBinding.binding);
        VkDescriptorImageInfo imageInfo{};
        if (textureIter != m_textures.end())
        {
            imageInfo = *textureIter->second->GetDescriptorImageInfoAddr();
            if (imageInfo.sampler == VK_NULL_HANDLE)
            {
                imageInfo.sampler = m_defaultTextureSampler;
            }
            descriptorWrite.pImageInfo = &imageInfo;
        }

        if (descriptorWrite.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER)
        {
            assert(false);
            VkDescriptorImageInfo imageInfo{};
            imageInfo.sampler = m_defaultTextureSampler;
            descriptorWrite.pImageInfo = &imageInfo;
        }
        
        vkUpdateDescriptorSets(Vulkan::GetDevice(), 1, &descriptorWrite, 0, nullptr);
    }
}

void VulkanRenderer3D::CreateRenderPass()
{
    VkAttachmentDescription colorAtt{};
    colorAtt.format = VK_FORMAT_R8G8B8A8_UNORM;
    colorAtt.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAtt.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAtt.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    // Matches the layout CreateRenderTarget() declares for the ImGui descriptor set that
    // samples this image (VulkanRendererUtils.cpp); GENERAL here was a validation-hidden mismatch.
    colorAtt.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkAttachmentReference colorAttRef{};
    colorAttRef.attachment = 0;
    colorAttRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentDescription depthAtt{};
    depthAtt.flags = 0;
    depthAtt.format = Vulkan::GetDepthFormat();
    depthAtt.samples = VK_SAMPLE_COUNT_1_BIT;
    depthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depthAtt.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAtt.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depthAtt.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference depthAttRef{};
    depthAttRef.attachment = 1;
    depthAttRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpassDesc{};
    subpassDesc.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpassDesc.colorAttachmentCount = 1;
    subpassDesc.pColorAttachments = &colorAttRef;
    subpassDesc.pDepthStencilAttachment = &depthAttRef;

    // Incoming dependency: wait for any prior color attachment output and any prior frame's
    // fragment-shader read (ImGui or Walnut's no-ImGui fullscreen pass) before clearing/writing.
    VkSubpassDependency subpassDep{};
    subpassDep.srcSubpass = VK_SUBPASS_EXTERNAL;
    subpassDep.dstSubpass = 0;
    subpassDep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    subpassDep.srcAccessMask = 0;
    subpassDep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    subpassDep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    VkSubpassDependency depthDep{};
    depthDep.srcSubpass = VK_SUBPASS_EXTERNAL;
    depthDep.dstSubpass = 0;
    depthDep.srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    depthDep.srcAccessMask = 0;
    depthDep.dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    depthDep.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    // Outgoing dependency: the color attachment is read by ImGui's fragment shader (sampling it for
    // display) and by the transfer stage (GetRenderedImageDataToCPUSide's readback), both after this pass.
    VkSubpassDependency colorOutDep{};
    colorOutDep.srcSubpass = 0;
    colorOutDep.dstSubpass = VK_SUBPASS_EXTERNAL;
    colorOutDep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    colorOutDep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    colorOutDep.dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    colorOutDep.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;

    VkSubpassDependency dependencies[] = {subpassDep, depthDep, colorOutDep};
    VkAttachmentDescription attachments[] = {colorAtt, depthAtt};

    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = 2;
    renderPassInfo.pAttachments = attachments;
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpassDesc;
    renderPassInfo.dependencyCount = 3;
    renderPassInfo.pDependencies = dependencies;

    if (vkCreateRenderPass(Vulkan::GetDevice(), &renderPassInfo, nullptr, &m_renderpass) != VK_SUCCESS)
    {
        std::cout << "error; could not create renderpass" << std::endl;
        assert(false);
    }
}

void VulkanRenderer3D::CreateCommandBuffers()
{
    RenderSys::Vulkan::CreateCommandPool();

    VkCommandBufferAllocateInfo cmdBufAllocateInfo{};
    cmdBufAllocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmdBufAllocateInfo.commandPool = RenderSys::Vulkan::GetCommandPool();
    cmdBufAllocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmdBufAllocateInfo.commandBufferCount = 1;
    auto err = vkAllocateCommandBuffers(Vulkan::GetDevice(), &cmdBufAllocateInfo, &m_commandBuffer);
    Vulkan::CheckVkResult(err);
}

void VulkanRenderer3D::DestroyRenderPass()
{
    vkDeviceWaitIdle(Vulkan::GetDevice());
    vkDestroyRenderPass(Vulkan::GetDevice(), m_renderpass, nullptr);
}

std::vector<VkPipelineShaderStageCreateInfo> VulkanRenderer3D::GetShaderStages(const std::string& vertexShader, const std::string& fragmentShader) const
{
    std::vector<VkPipelineShaderStageCreateInfo> shaderStageInfos;
    for (const auto& name : {vertexShader, fragmentShader})
    {
        const auto shaderIter = m_shaderMap.find(name);
        if (shaderIter == m_shaderMap.end())
        {
            std::cout << "error: could not find " << name << " shader" << std::endl;
            assert(false);
            return {};
        }
        shaderStageInfos.push_back(shaderIter->second.shaderStageInfo);
    }
    return shaderStageInfos;
}

Vulkan::VertexInputLayout VulkanRenderer3D::GetSkinnedVertexInputLayout() const
{
    // Locations 5 and 6 are in_joints and in_weights in skin-transform.glsl
    Vulkan::VertexInputLayout layout = m_vertexInputLayout;
    layout.m_vertexBindingDescs.push_back({1, sizeof(RenderSys::SkinVertex), VK_VERTEX_INPUT_RATE_VERTEX});
    layout.m_vertexAttribDescs.push_back({5, 1, VK_FORMAT_R16G16B16A16_UINT, offsetof(RenderSys::SkinVertex, joints)});
    layout.m_vertexAttribDescs.push_back({6, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(RenderSys::SkinVertex, weights)});
    return layout;
}

void VulkanRenderer3D::CreatePipelineLayout()
{
    const std::array<VkDescriptorSetLayout, 3> descriptorSetLayouts{m_mainBindGroupLayout,
                                                                    RenderSys::GetMaterialBindGroupLayout(),
                                                                    RenderSys::GetResourceBindGroupLayout()};
    // The shadow pass needs the material properties too, for alpha-masked materials
    VkPushConstantRange pushConstantRange{};
    pushConstantRange.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    pushConstantRange.offset = 0;
    pushConstantRange.size = sizeof(RenderSys::MaterialProperties);

    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayoutInfo.setLayoutCount = static_cast<uint32_t>(descriptorSetLayouts.size());
    pipelineLayoutInfo.pSetLayouts = descriptorSetLayouts.data();
    pipelineLayoutInfo.pushConstantRangeCount = 1;
    pipelineLayoutInfo.pPushConstantRanges = &pushConstantRange;
    if (vkCreatePipelineLayout(Vulkan::GetDevice(), &pipelineLayoutInfo, nullptr, &m_pipelineLayout) != VK_SUCCESS) {
        throw std::runtime_error("failed to create pipeline layout!");
    }
}

void VulkanRenderer3D::CreatePipeline(RenderSys::Handedness cameraHandedness)
{
    const auto shaderStageInfos = GetShaderStages("Vertex", "Fragment");
    if (shaderStageInfos.empty())
        return;
    // The negative viewport undoes Vulkan's Y flip, so only a left-handed camera mirrors the counter-clockwise winding of right-handed data such as glTF
    const VkFrontFace vkFrontFace = cameraHandedness == RenderSys::Handedness::Right ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
    // Called again: the old pipelines may still be in use by the last frame
    if (m_pbrRenderPipeline)
    {
        vkDeviceWaitIdle(Vulkan::GetDevice());
        m_pbrRenderPipeline.reset();
        m_skinnedPbrRenderPipeline.reset();
    }
    m_pbrRenderPipeline = std::make_unique<RenderSys::Vulkan::PbrRenderPipeline>(m_renderpass, m_pipelineLayout, m_vertexInputLayout, shaderStageInfos, vkFrontFace);
    if (m_pbrRenderPipeline->GetPipeline() == VK_NULL_HANDLE){
        std::cout << "error: could not create pipeline" << std::endl;
        assert(false);
        return;
    }

    if (m_shaderMap.count("Skinned-Vertex"))
    {
        m_skinnedPbrRenderPipeline = std::make_unique<RenderSys::Vulkan::PbrRenderPipeline>(
            m_renderpass, m_pipelineLayout, GetSkinnedVertexInputLayout(), GetShaderStages("Skinned-Vertex", "Fragment"), vkFrontFace);
        if (m_skinnedPbrRenderPipeline->GetPipeline() == VK_NULL_HANDLE)
            m_skinnedPbrRenderPipeline.reset(); // RenderMesh then skips skinned meshes
    }
}

void VulkanRenderer3D::CreateFrameBuffer()
{
    assert(m_finalRenderTarget->view);
    assert(m_depthimageView);
    VkImageView frameBufferAttachments[] = { m_finalRenderTarget->view, m_depthimageView };
    VkFramebufferCreateInfo FboInfo{};
    FboInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    FboInfo.renderPass = m_renderpass;
    FboInfo.attachmentCount = 2;
    FboInfo.pAttachments = frameBufferAttachments;
    FboInfo.width = m_width;
    FboInfo.height = m_height;
    FboInfo.layers = 1;

    if (vkCreateFramebuffer(Vulkan::GetDevice(), &FboInfo, nullptr, &m_frameBuffer) != VK_SUCCESS) {
        std::cout << "error: failed to create framebuffer" << std::endl;
        return ;
    }
}

uint32_t VulkanRenderer3D::CreateVertexBuffer(const RenderSys::VertexBuffer& bufferData, RenderSys::VertexBufferLayout bufferLayout)
{
    std::cout << "Creating vertex buffer..." << std::endl;
    const auto bufferLength = bufferData.vertices.size() * sizeof(RenderSys::Vertex);
    assert(bufferLength > 0);
    assert(bufferLayout.arrayStride > 0);
    const uint64_t vertexCount = bufferLength/bufferLayout.arrayStride;
    assert(vertexCount > 0);

    if (m_vertexInputLayout.m_vertexAttribDescs.size() == 0)
    {
        m_vertexInputLayout.m_vertexBindingDescs.push_back({0, static_cast<uint32_t>(bufferLayout.arrayStride), VK_VERTEX_INPUT_RATE_VERTEX});
        for (size_t i = 0; i < bufferLayout.attributeCount; i++)
        {
            RenderSys::VertexAttribute attrib = bufferLayout.attributes[i];
            VkVertexInputAttributeDescription vkAttribute{};
            vkAttribute.binding = 0;
            vkAttribute.location = attrib.location;
            vkAttribute.format = RenderSys::Vulkan::RenderSysFormatToVulkanFormat(attrib.format);
            vkAttribute.offset = attrib.offset;
            m_vertexInputLayout.m_vertexAttribDescs.push_back(vkAttribute);
        }
    }
    
    auto vertexIndexBufferInfo = std::make_shared<Vulkan::VertexIndexBufferInfo>();
    vertexIndexBufferInfo->m_vertexCount = vertexCount;
    if (!CreateFilledBuffer(VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, bufferData.vertices.data(), bufferLength,
                            vertexIndexBufferInfo->m_vertexBuffer, vertexIndexBufferInfo->m_vertexBufferMemory))
        return 0;

    std::cout << "Vertex buffer: " << vertexIndexBufferInfo->m_vertexBuffer << std::endl;
    const uint32_t key = m_vertexIndexBufferInfoMap.size() + 1;
    auto res2 = m_vertexIndexBufferInfoMap.insert({key, vertexIndexBufferInfo});
    return res2.first->first;
}

void VulkanRenderer3D::CreateIndexBuffer(uint32_t vertexBufferID, const std::vector<uint32_t> &bufferData)
{
    std::cout << "Creating index buffer..." << std::endl;
    assert(bufferData.size() > 0);
    assert(sizeof(bufferData[0]) == 4); // because we are using type - VK_INDEX_TYPE_UINT32

    const auto& vertexIndexBufferInfoIter = m_vertexIndexBufferInfoMap.find(vertexBufferID);
    if (vertexIndexBufferInfoIter == m_vertexIndexBufferInfoMap.end())
    {
        std::cout << "Error: could not find vertexIndexBufferInfo!" << std::endl;
        assert(false);
        return;
    }
    auto vertexIndexBufferInfo = vertexIndexBufferInfoIter->second;
    vertexIndexBufferInfo->m_indexCount = bufferData.size();

    if (!CreateFilledBuffer(VK_BUFFER_USAGE_INDEX_BUFFER_BIT, bufferData.data(), bufferData.size() * sizeof(bufferData[0]),
                            vertexIndexBufferInfo->m_indexBuffer, vertexIndexBufferInfo->m_indexBufferMemory))
        return;

    std::cout << "Index buffer: " << vertexIndexBufferInfo->m_indexBuffer << std::endl;
}

void VulkanRenderer3D::CreateSkinVertexBuffer(uint32_t vertexBufferID, const std::vector<RenderSys::SkinVertex>& skinVertices)
{
    const auto vertexIndexBufferInfoIter = m_vertexIndexBufferInfoMap.find(vertexBufferID);
    if (vertexIndexBufferInfoIter == m_vertexIndexBufferInfoMap.end() || vertexIndexBufferInfoIter->second->m_vertexCount != skinVertices.size())
    {
        std::cerr << "SetSkinVertexData: there is no vertex buffer " << vertexBufferID << " with " << skinVertices.size() << " vertices" << std::endl;
        assert(false);
        return;
    }
    auto& vertexIndexBufferInfo = *vertexIndexBufferInfoIter->second;
    assert(vertexIndexBufferInfo.m_skinVertexBuffer == VK_NULL_HANDLE);
    if (!CreateFilledBuffer(VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, skinVertices.data(), skinVertices.size() * sizeof(RenderSys::SkinVertex),
                            vertexIndexBufferInfo.m_skinVertexBuffer, vertexIndexBufferInfo.m_skinVertexBufferMemory))
        std::cerr << "SetSkinVertexData: the mesh of vertex buffer " << vertexBufferID << " will be drawn without its skin" << std::endl;
}

void VulkanRenderer3D::SetClearColor(glm::vec4 clearColor)
{
    m_clearColor = {clearColor.x, clearColor.y, clearColor.z, clearColor.w};
}

void VulkanRenderer3D::CreateUniformBuffer(uint32_t binding, uint32_t sizeOfOneUniform)
{
    const auto& [uniformBufferIter, inserted] = m_uniformBuffers.insert(
                                                    {
                                                        binding, 
                                                        std::make_tuple(
                                                            VkDescriptorBufferInfo{VK_NULL_HANDLE, 0, sizeOfOneUniform}, 
                                                            VK_NULL_HANDLE, 
                                                            nullptr
                                                        )
                                                    }
                                                );
    if (!inserted)
    {
        return;
    }

    auto& uniformBufferTuple = (*uniformBufferIter).second;
    VkDescriptorBufferInfo& bufferInfo = std::get<0>(uniformBufferTuple);
    VmaAllocation& uniformBufferMemory = std::get<1>(uniformBufferTuple);
    auto* mappedBuffer = std::get<2>(uniformBufferTuple);
    static_assert(std::is_same_v<decltype(mappedBuffer), void*>);

    VkBufferCreateInfo bufferCreateInfo = {};
    bufferCreateInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferCreateInfo.size = sizeOfOneUniform;
    bufferCreateInfo.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    bufferCreateInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo vmaAllocInfo{};
    vmaAllocInfo.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;

    auto res = vmaCreateBuffer(RenderSys::Vulkan::GetMemoryAllocator(), &bufferCreateInfo, &vmaAllocInfo, &bufferInfo.buffer, &uniformBufferMemory, nullptr);
    if (res != VK_SUCCESS) {
        std::cout << "vkCreateBuffer() failed!" << std::endl;
        return;
    }
}

void VulkanRenderer3D::SetUniformData(uint32_t binding, const void* bufferData)
{
    auto uniformBufferIter = m_uniformBuffers.find(binding);
    if (uniformBufferIter == m_uniformBuffers.end())
    {
        assert(false);
    }
    auto& uniformBufferTuple = (*uniformBufferIter).second;
    VkDescriptorBufferInfo& bufferInfo = std::get<0>(uniformBufferTuple);
    auto& uniformBufferMemory = std::get<1>(uniformBufferTuple);
    auto* mappedBuffer = std::get<2>(uniformBufferTuple);
    const auto sizeOfOneUniform = bufferInfo.range;

    auto res = vmaMapMemory(RenderSys::Vulkan::GetMemoryAllocator(), uniformBufferMemory, &mappedBuffer);
    if (res != VK_SUCCESS) {
        std::cout << "vkMapMemory() failed" << std::endl;
        return;
    }

    // copy data to the buffer
    auto* ptr = static_cast<char*>(mappedBuffer);
    memcpy(static_cast<void*>(ptr), bufferData, sizeOfOneUniform);

    vmaUnmapMemory(RenderSys::Vulkan::GetMemoryAllocator(), uniformBufferMemory);

    VkWriteDescriptorSet descriptorWrite{};
    descriptorWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    descriptorWrite.dstSet = m_mainBindGroup;
    descriptorWrite.dstBinding = binding;
    descriptorWrite.dstArrayElement = 0;
    descriptorWrite.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    descriptorWrite.descriptorCount = 1;
    descriptorWrite.pBufferInfo = &bufferInfo;
    descriptorWrite.pImageInfo = nullptr;
    descriptorWrite.pTexelBufferView = nullptr; // Optional
    

    vkUpdateDescriptorSets(Vulkan::GetDevice(), 1, &descriptorWrite, 0, nullptr);
}

void VulkanRenderer3D::BindResources()
{
    BindPipeline(m_pbrRenderPipeline->GetPipeline());
}

void VulkanRenderer3D::BindPipeline(VkPipeline pipeline)
{
    if (pipeline != m_boundPipeline)
    {
        vkCmdBindPipeline(m_commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        m_boundPipeline = pipeline;
    }
}

void VulkanRenderer3D::Render()
{
    RenderIndexed();
}

void VulkanRenderer3D::RenderIndexed()
{
    if (m_mainBindGroup)
    {
        vkCmdBindDescriptorSets(m_commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineLayout, 0
                                    , 1, &m_mainBindGroup, 0, nullptr);
    }

    assert(m_vertexIndexBufferInfoMap.size() == 1);
    for (auto [id, vertexIndexBufferInfo] : m_vertexIndexBufferInfoMap)
    {
        VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(m_commandBuffer, 0, 1, &vertexIndexBufferInfo->m_vertexBuffer, &offset);
        if (vertexIndexBufferInfo->m_indexCount > 0)
        {
            assert(vertexIndexBufferInfo->m_indexBuffer != VK_NULL_HANDLE);
            vkCmdBindIndexBuffer(m_commandBuffer, vertexIndexBufferInfo->m_indexBuffer, offset, VK_INDEX_TYPE_UINT32);
        }
        if (vertexIndexBufferInfo->m_indexCount > 0)
        {
            vkCmdDrawIndexed(m_commandBuffer, vertexIndexBufferInfo->m_indexCount, 1, 0, 0, 0);
        }
        else
        {
            vkCmdDraw(m_commandBuffer, vertexIndexBufferInfo->m_vertexCount, 1, 0, 0);
        }
    }
}

void VulkanRenderer3D::RenderMesh(const RenderSys::MeshComponent& meshComponent, const uint32_t instanceCount, const bool shadowPass)
{
    if (instanceCount == 0)
        return;

    // These are checked at runtime and not only by assert: with NDEBUG, a mismatch would index m_SubMeshResources past
    // its end, and a missing vertex buffer would dereference the map's end iterator.
    const auto& mesh = meshComponent.m_Mesh;
    if (!mesh || mesh->subMeshes.size() != meshComponent.m_SubMeshResources.size())
    {
        // m_SubMeshResources is sized when the component is made, so a submesh added to the Mesh later ends up here
        static std::atomic<bool> reported{false};
        ReportSkippedMesh(reported, meshComponent.m_Name, "it has no Mesh, or the Mesh's submesh count does not match the component's resources");
        assert(false);
        return;
    }

    const auto vertexIndexBufferInfoIter = m_vertexIndexBufferInfoMap.find(mesh->vertexBufferID);
    if (vertexIndexBufferInfoIter == m_vertexIndexBufferInfoMap.end())
    {
        static std::atomic<bool> reported{false};
        ReportSkippedMesh(reported, meshComponent.m_Name, "no vertex buffer was uploaded for it");
        assert(false);
        return;
    }
    const Vulkan::VertexIndexBufferInfo& vertexIndexBufferInfo = *vertexIndexBufferInfoIter->second;

    if (vertexIndexBufferInfo.m_indexCount > 0 && vertexIndexBufferInfo.m_indexBuffer == VK_NULL_HANDLE)
    {
        static std::atomic<bool> reported{false};
        ReportSkippedMesh(reported, meshComponent.m_Name, "its index buffer could not be created");
        assert(false);
        return;
    }

    const bool isSkinned = vertexIndexBufferInfo.m_skinVertexBuffer != VK_NULL_HANDLE;
    if (isSkinned && !(shadowPass ? m_skinnedShadowRenderPipeline != nullptr : m_skinnedPbrRenderPipeline != nullptr))
    {
        static std::atomic<bool> reported{false};
        ReportSkippedMesh(reported, meshComponent.m_Name, "it is skinned, and there is no pipeline with a Skinned-Vertex (or, for shadows, Skinned-Shadow-Vertex) shader");
        return;
    }
    if (shadowPass)
        BindPipeline((isSkinned ? m_skinnedShadowRenderPipeline : m_shadowRenderPipeline)->GetPipeline());
    else
        BindPipeline((isSkinned ? m_skinnedPbrRenderPipeline : m_pbrRenderPipeline)->GetPipeline());

    VkDeviceSize offset = 0;
    if (isSkinned)
        vkCmdBindVertexBuffers(m_commandBuffer, 1, 1, &vertexIndexBufferInfo.m_skinVertexBuffer, &offset);
    vkCmdBindVertexBuffers(m_commandBuffer, 0, 1, &vertexIndexBufferInfo.m_vertexBuffer, &offset);
    if (vertexIndexBufferInfo.m_indexCount > 0)
        vkCmdBindIndexBuffer(m_commandBuffer, vertexIndexBufferInfo.m_indexBuffer, offset, VK_INDEX_TYPE_UINT32);

    assert(m_mainBindGroup != VK_NULL_HANDLE);
    for (size_t i = 0; i < mesh->subMeshes.size(); i++)
    {
        const auto& subMesh = mesh->subMeshes[i];
        const auto& resource = meshComponent.m_SubMeshResources[i];
        if (!resource)
        {
            // A mesh entity that was never instanced or copied has no instance buffer to draw from
            static std::atomic<bool> reported{false};
            ReportSkippedMesh(reported, meshComponent.m_Name, "it has no instance resource (it was never instanced or copied)");
            continue;
        }
        if (isSkinned && !resource->GetBuffer(Resource::SKELETAL_ANIMATION_BUFFER_INDEX))
        {
            // The skinned shader would read an unbound buffer
            static std::atomic<bool> reported{false};
            ReportSkippedMesh(reported, meshComponent.m_Name, "it is skinned and has no joint matrices: Scene::Update has not run since it was first instanced or copied, or its entity had no SkinComponent then");
            continue;
        }
        if (!subMesh.m_Material)
        {
            static std::atomic<bool> reported{false};
            ReportSkippedMesh(reported, meshComponent.m_Name, "a submesh has no material");
            assert(false);
            continue;
        }
        RenderSubMesh(subMesh, *resource, vertexIndexBufferInfo, meshComponent.m_FirstInstance, instanceCount);
    }
}

void VulkanRenderer3D::RenderSubMesh(const RenderSys::SubMesh& subMesh, const RenderSys::Resource& resource, const Vulkan::VertexIndexBufferInfo& vertexIndexBufferInfo,
                                     const uint32_t firstInstance, const uint32_t instanceCount)
{
    auto materialBindGroup = subMesh.m_Material->GetDescriptor()->GetPlatformDescriptor()->m_bindGroup;
    assert(materialBindGroup != VK_NULL_HANDLE);
    auto resourceBindGroup = resource.GetDescriptor()->GetPlatformDescriptor()->m_bindGroup;
    assert(resourceBindGroup != VK_NULL_HANDLE);
    const std::array<VkDescriptorSet, 3> descriptorsets{m_mainBindGroup, materialBindGroup, resourceBindGroup};

    vkCmdBindDescriptorSets(m_commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineLayout, 0
                                , static_cast<uint32_t>(descriptorsets.size()), descriptorsets.data()
                                , 0, nullptr);
    vkCmdPushConstants(m_commandBuffer, m_pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 
                    sizeof(RenderSys::MaterialProperties), &subMesh.m_Material->GetMaterialProperties());

    if (vertexIndexBufferInfo.m_indexCount > 0)
    {
        if (subMesh.m_IndexCount > 0)
        {
            vkCmdDrawIndexed(m_commandBuffer, subMesh.m_IndexCount, instanceCount, subMesh.m_FirstIndex, 0, firstInstance);
        }
        else
        {
            vkCmdDrawIndexed(m_commandBuffer, vertexIndexBufferInfo.m_indexCount, instanceCount, 0, 0, firstInstance);
        }
    }
    else
    {
        vkCmdDraw(m_commandBuffer, vertexIndexBufferInfo.m_vertexCount, instanceCount, 0, firstInstance);
    }
}

void VulkanRenderer3D::DrawPlane()
{
}

void VulkanRenderer3D::DrawCube()
{
}

uint64_t VulkanRenderer3D::GetDescriptorSet()
{
    return m_finalRenderTarget ? (uint64_t)m_finalRenderTarget->descriptorSet : 0;
}

void VulkanRenderer3D::BeginRenderPass()
{
    std::array<VkClearValue, 2> clearValues{};
    clearValues[0].color = m_clearColor;
    clearValues[1].depthStencil = {1.0f, 0};

    assert(m_frameBuffer);
    VkRenderPassBeginInfo rpInfo{};
    rpInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpInfo.renderPass = m_renderpass;
    rpInfo.renderArea.offset = {0, 0};
    rpInfo.renderArea.extent = { m_width, m_height };
    rpInfo.framebuffer = m_frameBuffer;
    rpInfo.clearValueCount = 2;
    rpInfo.pClearValues = clearValues.data();

    m_gpuTimer.BeginPass(m_commandBuffer, "Main");
    vkCmdBeginRenderPass(m_commandBuffer, &rpInfo, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = static_cast<float>(m_height);
    viewport.width = static_cast<float>(m_width);
    viewport.height = -1.0f * viewport.y;
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(m_commandBuffer, 0, 1, &viewport);

    VkRect2D scissor{{ 0, 0 }, { m_width, m_height }};
    vkCmdSetScissor(m_commandBuffer, 0, 1, &scissor);
}

void VulkanRenderer3D::EndRenderPass()
{
    vkCmdEndRenderPass(m_commandBuffer);
    m_gpuTimer.EndPass(m_commandBuffer);
}

// A view of the shadow map's depth that ImGui samples as greyscale: depth into r, g and b, and opaque alpha
static VkImageView createShadowMapImGuiView(const std::shared_ptr<RenderSys::Vulkan::ShadowMap>& shadowMap)
{
    VkImageViewCreateInfo viewInfo = {};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = shadowMap->GetShadowDepthImage();
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = Vulkan::GetDepthFormat();
    viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    viewInfo.subresourceRange.baseMipLevel = 0;
    viewInfo.subresourceRange.levelCount = 1;
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount = 1;
    viewInfo.components = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_ONE};

    VkImageView imageView = VK_NULL_HANDLE;
    if (vkCreateImageView(Vulkan::GetDevice(), &viewInfo, nullptr, &imageView) != VK_SUCCESS) {
        assert(false);
    }
    return imageView;
}

void VulkanRenderer3D::CreateShadowMap(uint32_t mapWidth, uint32_t mapHeight)
{
    assert(!m_shadowMap);
    // Binding 2 of the main bind group: a sampler2DShadow in the shaders
    CreateTexture(2, RenderSys::Texture::createShadowMapTexture(mapWidth, mapHeight));
    auto shadowMapTexIter = m_textures.find(2);
    assert(shadowMapTexIter != m_textures.end());
    m_shadowMap = std::make_shared<RenderSys::Vulkan::ShadowMap>(shadowMapTexIter->second);

    // The shadow pass leaves the map in DEPTH_STENCIL_READ_ONLY_OPTIMAL, where ImGui samples it too
    m_shadowMapImGuiTarget = Vulkan::CreateRenderTarget(createShadowMapImGuiView(m_shadowMap), m_defaultTextureSampler,
                                                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
}

void VulkanRenderer3D::CreateShadowPipeline(RenderSys::CullMode cullMode)
{
    assert(m_shadowMap);
    const auto shaderStageInfos = GetShaderStages("Shadow-Vertex", "Shadow-Fragment");
    if (shaderStageInfos.empty())
        return;

    VkCullModeFlags vkCullMode = VK_CULL_MODE_NONE;
    if (cullMode == RenderSys::CullMode::Front)
        vkCullMode = VK_CULL_MODE_FRONT_BIT;
    else if (cullMode == RenderSys::CullMode::Back)
        vkCullMode = VK_CULL_MODE_BACK_BIT;

    // Called again to change the cull mode: the old pipeline may still be in use by the last frame
    if (m_shadowRenderPipeline)
    {
        vkDeviceWaitIdle(Vulkan::GetDevice());
        m_shadowRenderPipeline.reset();
        m_skinnedShadowRenderPipeline.reset();
    }
    m_shadowRenderPipeline = std::make_unique<Vulkan::ShadowRenderPipeline>(
        m_shadowMap->GetShadowRenderPass(), m_pipelineLayout, m_vertexInputLayout, shaderStageInfos, vkCullMode);
    if (m_shaderMap.count("Skinned-Shadow-Vertex"))
    {
        m_skinnedShadowRenderPipeline = std::make_unique<Vulkan::ShadowRenderPipeline>(
            m_shadowMap->GetShadowRenderPass(), m_pipelineLayout, GetSkinnedVertexInputLayout(), GetShaderStages("Skinned-Shadow-Vertex", "Shadow-Fragment"), vkCullMode);
        if (m_skinnedShadowRenderPipeline->GetPipeline() == VK_NULL_HANDLE)
            m_skinnedShadowRenderPipeline.reset(); // RenderMesh then skips skinned meshes
    }
}

void VulkanRenderer3D::SetShadowDepthBias(float constantFactor, float slopeFactor)
{
    m_shadowDepthBiasConstant = constantFactor;
    m_shadowDepthBiasSlope = slopeFactor;
}

void VulkanRenderer3D::BeginShadowMapPass()
{
    if (!m_commandBuffer)
        return;

    m_gpuTimer.BeginPass(m_commandBuffer, "Shadow");

    VkRenderPassBeginInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    renderPassInfo.renderPass = m_shadowMap->GetShadowRenderPass();
    renderPassInfo.framebuffer = m_shadowMap->GetShadowFrameBuffer();

    renderPassInfo.renderArea.offset = {0, 0};
    renderPassInfo.renderArea.extent = m_shadowMap->GetShadowMapExtent();

    std::array<VkClearValue, static_cast<uint32_t>(Vulkan::ShadowMap::ShadowRenderTargets::NUMBER_OF_ATTACHMENTS)> clearValues{};
    clearValues[0].depthStencil = {1.0f, 0};
    renderPassInfo.clearValueCount = static_cast<uint32_t>(clearValues.size());
    renderPassInfo.pClearValues = clearValues.data();

    vkCmdBeginRenderPass(m_commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = static_cast<float>(m_shadowMap->GetShadowMapExtent().width);
    viewport.height = static_cast<float>(m_shadowMap->GetShadowMapExtent().height);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(m_commandBuffer, 0, 1, &viewport);
    VkRect2D scissor{{0, 0}, m_shadowMap->GetShadowMapExtent()};
    vkCmdSetScissor(m_commandBuffer, 0, 1, &scissor);
}

void VulkanRenderer3D::RenderShadowMap(entt::registry& entityRegistry)
{
    assert(m_shadowRenderPipeline);
    BindPipeline(m_shadowRenderPipeline->GetPipeline());
    // A clamp of 0 needs no depthBiasClamp device feature
    vkCmdSetDepthBias(m_commandBuffer, m_shadowDepthBiasConstant, 0.0f, m_shadowDepthBiasSlope);

    auto view = entityRegistry.view<RenderSys::MeshComponent,
                                                RenderSys::TransformComponent,
                                                RenderSys::InstanceTagComponent>();
    for (auto entity : view)
    {
        const auto& meshComponent = view.get<RenderSys::MeshComponent>(entity);
        const auto& instanceTag = view.get<RenderSys::InstanceTagComponent>(entity);
        RenderMesh(meshComponent, instanceTag.GetInstanceCount(), true);
    }
}

void VulkanRenderer3D::EndShadowMapPass()
{
    if (!m_commandBuffer)
        return;

    vkCmdEndRenderPass(m_commandBuffer);
    m_gpuTimer.EndPass(m_commandBuffer);
    m_shadowMapWritten = true;
}

void VulkanRenderer3D::DestroyTextures()
{
    m_textures.clear();
    
    if (m_defaultTextureSampler)
    {
        vkDestroySampler(Vulkan::GetDevice(), m_defaultTextureSampler, nullptr);
        m_defaultTextureSampler = VK_NULL_HANDLE;
    }
}

void VulkanRenderer3D::Destroy()
{
    RenderSys::DestroyResourceBindGroupLayout();
    RenderSys::DestroyResourceBindGroupPool();
    RenderSys::DestroyMaterialBindGroupLayout();
    RenderSys::DestroyMaterialBindGroupPool();

    DestroyShaders();
    DestroyBindGroup();
    DestroyBuffers();
    DestroyImages();
    if (m_shadowMapImGuiTarget)
    {
        Vulkan::DestroyRenderTarget(*m_shadowMapImGuiTarget); // DestroyImages waited for the GPU
        m_shadowMapImGuiTarget.reset();
    }
    DestroyTextures();
    DestroyRenderPass();

    m_pbrRenderPipeline.reset();
    m_skinnedPbrRenderPipeline.reset();
    m_shadowRenderPipeline.reset();
    m_skinnedShadowRenderPipeline.reset();
    m_shadowMap.reset();
    m_gpuTimer.Destroy();

    RenderSys::Vulkan::DestroyMemoryAllocator();
}

void VulkanRenderer3D::ResetCommandBuffer()
{
    auto err = vkResetCommandBuffer(m_commandBuffer, 0);
    Vulkan::CheckVkResult(err);

    VkCommandBufferBeginInfo begin_info{};
    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin_info.flags |= VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    err = vkBeginCommandBuffer(m_commandBuffer, &begin_info);
    Vulkan::CheckVkResult(err);
    m_boundPipeline = VK_NULL_HANDLE;
    m_gpuTimer.BeginFrame(m_commandBuffer);
}

void VulkanRenderer3D::SubmitCommandBuffer()
{
    m_gpuTimer.EndFrame(m_commandBuffer);
    auto err = vkEndCommandBuffer(m_commandBuffer);
    Vulkan::CheckVkResult(err);

    VkSubmitInfo end_info{};
    end_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    end_info.commandBufferCount = 1;
    end_info.pCommandBuffers = &m_commandBuffer;
    Vulkan::QueueSubmitAndWait(end_info);
    m_gpuTimer.ReadResults(); // the submit waited for the GPU, so the timestamps are ready
}

uint64_t VulkanRenderer3D::GetShadowMapImGuiTexture() const
{
    // 0 without a shadow map, before the first shadow pass, or when the host has no UI to show it in.
    // The UI draws after the frame's submit, which waits for the GPU, so the pass has run by then.
    return (m_shadowMapImGuiTarget && m_shadowMapWritten) ? (uint64_t)m_shadowMapImGuiTarget->descriptorSet : 0;
}

void VulkanRenderer3D::CreateImageCopyBuffers() 
{
    assert(m_cpuImageData == nullptr);
    m_cpuImageData = std::make_unique<VulkanCPUImageCopyData>();
    const VkDeviceSize imageSize = m_width * m_height * 4; // 4 bytes per pixel for R8G8B8A8_UNORM
    m_cpuImageData->imageData.resize(imageSize);

    // Create the Staging Buffer
    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = imageSize;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;

    VmaAllocationCreateInfo allocInfo{};
    // VMA_MEMORY_USAGE_GPU_TO_CPU is specifically for readback from GPU
    allocInfo.usage = VMA_MEMORY_USAGE_GPU_TO_CPU; 
    allocInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT; // Create it in mapped state for convenience

    if (vmaCreateBuffer(RenderSys::Vulkan::GetMemoryAllocator(), 
            &bufferInfo, &allocInfo, &m_cpuImageData->stagingBuffer, 
            &m_cpuImageData->stagingBufferMemory, &m_cpuImageData->stagingAllocInfo) != VK_SUCCESS)
    {
        std::cout << "Failed to create staging buffer!" << std::endl;
        assert(false);
    }
}

std::vector<uint8_t>& VulkanRenderer3D::GetRenderedImageDataToCPUSide()
{
    if (!m_cpuImageData)
        CreateImageCopyBuffers();

    auto currentCommandBuffer = RenderSys::Vulkan::BeginSingleTimeCommands(RenderSys::Vulkan::GetCommandPool());

    VkImageMemoryBarrier imageBarrier_toTransfer{};
    imageBarrier_toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    imageBarrier_toTransfer.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT; // Or whatever it was before
    imageBarrier_toTransfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    imageBarrier_toTransfer.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; // IMPORTANT: Use the layout the image is currently in
    imageBarrier_toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    imageBarrier_toTransfer.image = m_ImageToRenderInto;
    imageBarrier_toTransfer.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    vkCmdPipelineBarrier(currentCommandBuffer,
        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, // Stage where previous operations occurred
        VK_PIPELINE_STAGE_TRANSFER_BIT,    // Stage for the transfer operation
        0,
        0, nullptr,
        0, nullptr,
        1, &imageBarrier_toTransfer);

    // --- Execute the copy ---
    VkBufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;   // Tightly packed
    region.bufferImageHeight = 0; // Tightly packed
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = {0, 0, 0};
    region.imageExtent = {m_width, m_height, 1};

    vkCmdCopyImageToBuffer(currentCommandBuffer, 
        m_ImageToRenderInto, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_cpuImageData->stagingBuffer, 1, &region);

    // --- Transition image back to its original layout ---
    VkImageMemoryBarrier imageBarrier_toOriginal{};
    imageBarrier_toOriginal.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    imageBarrier_toOriginal.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    imageBarrier_toOriginal.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    imageBarrier_toOriginal.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    imageBarrier_toOriginal.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; // Transition back to what ImGui expects
    imageBarrier_toOriginal.image = m_ImageToRenderInto;
    imageBarrier_toOriginal.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    vkCmdPipelineBarrier(currentCommandBuffer,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, // Stage for next operations
        0,
        0, nullptr,
        0, nullptr,
        1, &imageBarrier_toOriginal);

    RenderSys::Vulkan::EndSingleTimeCommands(currentCommandBuffer, RenderSys::Vulkan::GetCommandPool());

    memcpy(m_cpuImageData->imageData.data(), 
            m_cpuImageData->stagingAllocInfo.pMappedData, m_cpuImageData->imageData.size());
    return m_cpuImageData->imageData;
}

void VulkanRenderer3D::CreateTexture(uint32_t binding, const std::shared_ptr<RenderSys::Texture> texture)
{
    assert(texture);
    const auto& [textureIter, inserted] = m_textures.insert(
                                                    {
                                                        binding, 
                                                        texture->GetPlatformTexture()
                                                    }
                                                );
    if (!inserted)
    {
        return;
    }
}

void VulkanRenderer3D::CreateDefaultTextureSampler()
{
    if (m_defaultTextureSampler)
        return;

    VkSamplerCreateInfo texSamplerInfo{};
    texSamplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    texSamplerInfo.magFilter = VK_FILTER_LINEAR;
    texSamplerInfo.minFilter = VK_FILTER_LINEAR;
    texSamplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    texSamplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    texSamplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    texSamplerInfo.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
    texSamplerInfo.unnormalizedCoordinates = VK_FALSE;
    texSamplerInfo.compareEnable = VK_FALSE;
    texSamplerInfo.compareOp = VK_COMPARE_OP_ALWAYS;
    texSamplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    texSamplerInfo.mipLodBias = 0.0f;
    texSamplerInfo.minLod = 0.0f;
    texSamplerInfo.maxLod = 0.0f;
    texSamplerInfo.anisotropyEnable = VK_FALSE;
    texSamplerInfo.maxAnisotropy = 1.0f;

    if (vkCreateSampler(Vulkan::GetDevice(), &texSamplerInfo, nullptr, &m_defaultTextureSampler) != VK_SUCCESS) {
        std::cout << "error: could not create sampler for texture" << std::endl;
    }
}

} // namespace GraphicsAPI