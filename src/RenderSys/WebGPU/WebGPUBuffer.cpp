#include "WebGPUBuffer.h"

namespace RenderSys
{

WebGPUBuffer::WebGPUBuffer(size_t byteSize, RenderSys::BufferUsage bufferUsage)
{

}

WebGPUBuffer::~WebGPUBuffer()
{
    UnmapBuffer();
}

void WebGPUBuffer::MapBuffer()
{
    assert(m_mapped != nullptr);
}

void WebGPUBuffer::UnmapBuffer()
{
    if (m_mapped == nullptr) {
        return;
    }
    m_mapped = nullptr;
}

void WebGPUBuffer::WriteToBuffer(const void *data)
{
    assert(m_mapped != nullptr);
    std::memcpy(m_mapped, data, 100);
}

void WebGPUBuffer::WriteToBuffer(const void *data, size_t byteSize)
{
    assert(m_mapped != nullptr);
    std::memcpy(m_mapped, data, byteSize);
}

bool WebGPUBuffer::Flush()
{
    return false;
}

size_t WebGPUBuffer::GetMaxStorageBufferRange()
{
    // WebGPU's default maxStorageBufferBindingSize; this backend doesn't create GPU buffers yet
    return 128ull * 1024 * 1024;
}

void WebGPUBuffer::WaitForGpuIdle()
{
}

} // namespace RenderSys