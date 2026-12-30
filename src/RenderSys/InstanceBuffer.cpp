#include "InstanceBuffer.h"

#include <algorithm>
#include <cassert>
#include <iostream>

namespace RenderSys
{

InstanceBuffer::InstanceBuffer(uint32_t capacity)
    : m_buffer(std::make_shared<Buffer>(sizeof(InstanceData) * capacity, RenderSys::BufferUsage::STORAGE_BUFFER_VISIBLE_TO_CPU))
    , m_Dirty(false)
    , m_DataInstances(capacity)
{
    assert(capacity > 0);
    m_buffer->MapBuffer();
}

InstanceBuffer::~InstanceBuffer()
{
}

uint32_t InstanceBuffer::GetMaxCapacity()
{
    const size_t maxCapacity = Buffer::GetMaxStorageBufferRange() / sizeof(InstanceData);
    return static_cast<uint32_t>(std::min<size_t>(maxCapacity, UINT32_MAX));
}

bool InstanceBuffer::Reserve(uint32_t instanceCount)
{
    if (instanceCount <= GetCapacity())
        return true;

    const uint32_t maxCapacity = GetMaxCapacity();
    if (instanceCount > maxCapacity)
    {
        std::cerr << "InstanceBuffer: " << instanceCount << " instances is over the device limit of "
                  << maxCapacity << std::endl;
        assert(false);
        return false;
    }

    uint64_t newCapacity = GetCapacity(); // 64-bit, so doubling near the limit can't overflow
    while (newCapacity < instanceCount)
        newCapacity *= 2;
    newCapacity = std::min<uint64_t>(newCapacity, maxCapacity);

    Buffer::WaitForGpuIdle(); // a frame in flight may still read the old buffer
    m_buffer = std::make_shared<Buffer>(sizeof(InstanceData) * newCapacity, RenderSys::BufferUsage::STORAGE_BUFFER_VISIBLE_TO_CPU);
    m_buffer->MapBuffer();
    m_DataInstances.resize(newCapacity);
    m_Dirty = true; // the new GPU buffer stays empty until the next Update()
    return true;
}

void InstanceBuffer::SetInstanceData(uint32_t index, glm::mat4 const &modelMatrix)
{
    // Never grow here: Scene::UpdateTransformCache workers call this in parallel, one slot each.
    if (index >= GetCapacity())
    {
        std::cerr << "Instance index out of bounds!" << std::endl;
        assert(false);
        return;
    }

    m_DataInstances[index].m_ModelMatrix = modelMatrix;
    m_Dirty = true;
}

void InstanceBuffer::SetFirstJointMatrix(uint32_t index, uint32_t firstJointMatrix)
{
    if (index >= GetCapacity())
    {
        std::cerr << "Instance index out of bounds!" << std::endl;
        assert(false);
        return;
    }

    m_DataInstances[index].m_FirstJointMatrix = firstJointMatrix;
    m_Dirty = true;
}

void InstanceBuffer::Update()
{
    if (m_Dirty.exchange(false))
    {
        m_buffer->WriteToBuffer(m_DataInstances.data());
    }
}

const glm::mat4& InstanceBuffer::GetModelMatrix(uint32_t index) const
{
    return m_DataInstances[index].m_ModelMatrix;
}

}
