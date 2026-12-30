#pragma once
#include <vk_mem_alloc.h>
#include <vector>

namespace RenderSys
{
namespace Vulkan
{

struct VertexInputLayout
{
    std::vector<VkVertexInputBindingDescription> m_vertexBindingDescs;
    std::vector<VkVertexInputAttributeDescription> m_vertexAttribDescs;
};

struct VertexIndexBufferInfo
{
    VertexIndexBufferInfo() = default;
    ~VertexIndexBufferInfo() = default;
    VertexIndexBufferInfo(const VertexIndexBufferInfo&) = delete;
    VertexIndexBufferInfo& operator=(const VertexIndexBufferInfo&) = delete;
    VertexIndexBufferInfo(VertexIndexBufferInfo&&) = delete;
    VertexIndexBufferInfo& operator=(VertexIndexBufferInfo&&) = delete;
    VkBuffer m_vertexBuffer = VK_NULL_HANDLE;
    VmaAllocation m_vertexBufferMemory = VK_NULL_HANDLE;
    uint32_t m_vertexCount = 0;
    VkBuffer m_skinVertexBuffer = VK_NULL_HANDLE; // of a skinned mesh only: a SkinVertex per vertex
    VmaAllocation m_skinVertexBufferMemory = VK_NULL_HANDLE;
    VkBuffer m_indexBuffer = VK_NULL_HANDLE;
    VmaAllocation m_indexBufferMemory = VK_NULL_HANDLE;
    uint32_t m_indexCount = 0;
};

} // namespace Vulkan

} // namespace RenderSys
