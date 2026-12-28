#include "InstanceBuffer.h"

#include <algorithm>
#include <cassert>
#include <iostream>

namespace RenderSys
{

namespace
{
std::shared_ptr<Buffer> CreateMappedStorageBuffer(const size_t byteSize)
{
    auto buffer = std::make_shared<Buffer>(byteSize, RenderSys::BufferUsage::STORAGE_BUFFER_VISIBLE_TO_CPU);
    buffer->MapBuffer();
    return buffer;
}
} // namespace

InstanceBuffer::InstanceBuffer(uint32_t capacity, uint32_t jointsPerInstance)
    : m_Dirty(false)
    , m_jointsPerInstance(jointsPerInstance)
    , m_jointsDirty(false)
{
    assert(capacity > 0);
    Resize(capacity);
}

InstanceBuffer::~InstanceBuffer()
{
}

uint32_t InstanceBuffer::GetMaxCapacity(uint32_t jointsPerInstance)
{
    const size_t largestElement = std::max(sizeof(InstanceData), jointsPerInstance * sizeof(glm::mat4));
    const size_t maxCapacity = Buffer::GetMaxStorageBufferRange() / largestElement;
    return static_cast<uint32_t>(std::min<size_t>(maxCapacity, UINT32_MAX));
}

void InstanceBuffer::Resize(uint32_t capacity)
{
    const uint32_t oldCapacity = GetCapacity();
    m_buffer = CreateMappedStorageBuffer(sizeof(InstanceData) * capacity);
    m_DataInstances.resize(capacity);
    m_Dirty = true; // the new GPU buffer stays empty until the next Update()

    if (m_jointsPerInstance > 0)
    {
        for (uint32_t i = oldCapacity; i < capacity; i++)
            m_DataInstances[i].m_FirstJointMatrix = i * m_jointsPerInstance;
        m_jointBuffer = CreateMappedStorageBuffer(sizeof(glm::mat4) * m_jointsPerInstance * capacity);
        m_jointMatrices.resize(static_cast<size_t>(m_jointsPerInstance) * capacity, glm::mat4(1.0f));
        m_jointsDirty = true;
    }
}

bool InstanceBuffer::Reserve(uint32_t instanceCount)
{
    if (instanceCount <= GetCapacity())
        return true;

    const uint32_t maxCapacity = GetMaxCapacity(m_jointsPerInstance);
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

    Buffer::WaitForGpuIdle(); // a frame in flight may still read the old buffers
    Resize(static_cast<uint32_t>(newCapacity));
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

glm::mat4* InstanceBuffer::EditJointMatrices(uint32_t index)
{
    if (index >= GetCapacity() || m_jointsPerInstance == 0)
    {
        std::cerr << "InstanceBuffer: no joint matrices for instance " << index << std::endl;
        assert(false);
        return nullptr;
    }

    m_jointsDirty = true;
    return &m_jointMatrices[static_cast<size_t>(index) * m_jointsPerInstance];
}

void InstanceBuffer::Update()
{
    if (m_Dirty.exchange(false))
    {
        m_buffer->WriteToBuffer(m_DataInstances.data());
    }
    if (m_jointsDirty.exchange(false))
    {
        m_jointBuffer->WriteToBuffer(m_jointMatrices.data());
    }
}

const glm::mat4& InstanceBuffer::GetModelMatrix(uint32_t index) const
{
    return m_DataInstances[index].m_ModelMatrix;
}

}
