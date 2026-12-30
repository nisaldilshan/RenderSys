#pragma once
#include <RenderSys/Buffer.h>

namespace RenderSys
{

class WebGPUBuffer
{
public:
    WebGPUBuffer(size_t byteSize, RenderSys::BufferUsage bufferUsage);
    ~WebGPUBuffer();

    void MapBuffer();
    void UnmapBuffer();
    void WriteToBuffer(const void *data);
    void WriteToBuffer(const void *data, size_t byteSize);
    bool Flush();

    static size_t GetMaxStorageBufferRange();
    static void WaitForGpuIdle();

private:
    void* m_mapped = nullptr;
};

} // namespace RenderSys