#include "JointMatrixBuffer.h"

#include <algorithm>
#include <cassert>
#include <iostream>

namespace RenderSys
{

namespace
{
size_t GetMaxMatrixCount()
{
    return std::min<size_t>(Buffer::GetMaxStorageBufferRange() / sizeof(glm::mat4), UINT32_MAX);
}
} // namespace

std::optional<uint32_t> JointMatrixBuffer::Allocate(uint32_t jointCount)
{
    const size_t firstMatrix = m_matrices.size();
    if (jointCount > GetMaxMatrixCount() - firstMatrix)
    {
        std::cerr << "JointMatrixBuffer: " << firstMatrix << " + " << jointCount << " joint matrices is over the device limit of "
                  << GetMaxMatrixCount() << std::endl;
        assert(false);
        return std::nullopt;
    }

    m_matrices.resize(firstMatrix + jointCount, glm::mat4(1.0f));
    m_dirty = true;
    return static_cast<uint32_t>(firstMatrix);
}

glm::mat4* JointMatrixBuffer::Edit(uint32_t firstMatrix)
{
    if (firstMatrix >= m_matrices.size())
    {
        std::cerr << "JointMatrixBuffer: there is no joint matrix " << firstMatrix << std::endl;
        assert(false);
        return nullptr;
    }

    m_dirty = true;
    return &m_matrices[firstMatrix];
}

void JointMatrixBuffer::Update()
{
    if (!m_dirty.exchange(false) || m_matrices.empty())
        return;

    if (m_matrices.size() > m_capacity)
    {
        // Exactly what the scene was set up with at first, then at least double, so adding instances one by one
        // while the scene runs doesn't replace the buffer every time
        m_capacity = std::max(m_matrices.size(), std::min(2 * m_capacity, GetMaxMatrixCount()));
        if (m_buffer)
            Buffer::WaitForGpuIdle(); // a frame in flight may still read the old buffer
        m_buffer = std::make_shared<Buffer>(sizeof(glm::mat4) * m_capacity, BufferUsage::STORAGE_BUFFER_VISIBLE_TO_CPU);
        m_buffer->MapBuffer();
    }
    m_buffer->WriteToBuffer(m_matrices.data(), sizeof(glm::mat4) * m_matrices.size());
}

} // namespace RenderSys
