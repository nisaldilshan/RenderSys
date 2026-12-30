#pragma once
#include <cstdint>
#include <vector>
#include <memory>
#include <glm/glm.hpp>

namespace RenderSys
{

#if (RENDERSYS_BACKEND == 1)
class OpenGLBuffer;
typedef OpenGLBuffer BufferType;
#elif (RENDERSYS_BACKEND == 2)
class VulkanBuffer;
typedef VulkanBuffer BufferType;
#elif (RENDERSYS_BACKEND == 3)
class WebGPUBuffer;
typedef WebGPUBuffer BufferType;
#else
static_assert(false);
#endif

struct alignas(16) Vertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 texcoord0;
    glm::vec3 color;
    glm::vec4 tangent; // xyz = direction, w = handedness (+1 or -1) for the bitangent
};

static_assert(sizeof(Vertex) % 16 == 0);

// What binds a vertex of a skinned mesh to its joints. Kept apart from Vertex, so only skinned meshes carry it.
struct SkinVertex
{
    glm::vec<4, uint16_t> joints; // indices into the mesh's Skin::m_joints
    glm::vec4 weights;            // sum to 1
};

struct VertexBuffer
{
    std::vector<Vertex> vertices;
    void resize(size_t size) { vertices.resize(size); }
    size_t size() const { return vertices.size(); }
    void clear() { vertices.clear(); }
    Vertex& operator[](size_t index) { return vertices[index]; }
    const Vertex& operator[](size_t index) const { return vertices[index]; }
};

namespace ComputeBuf
{

enum class BufferType
{
    Input = 0,
    Output,
    Uniform
};
    
} // namespace Compute


////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

enum class BufferUsage
{
    UNIFORM_BUFFER_VISIBLE_TO_CPU = 0,
    STORAGE_BUFFER_VISIBLE_TO_CPU,
    TRANSFER_SRC_VISIBLE_TO_GPU
};

class Buffer
{
public:
    Buffer(size_t byteSize, RenderSys::BufferUsage bufferUsage);
    ~Buffer();

    Buffer(const Buffer &) = delete;
    Buffer &operator=(const Buffer &) = delete;
    Buffer(Buffer &&) = delete;
    Buffer &operator=(Buffer &&) = delete;

    void MapBuffer();
    void WriteToBuffer(const void *data); // the whole buffer
    void WriteToBuffer(const void *data, size_t byteSize); // only the first byteSize bytes
    bool Flush();

    std::shared_ptr<BufferType> GetPlatformBuffer() const { return m_platformBuffer; }

    static size_t GetMaxStorageBufferRange(); // largest storage buffer a shader can bind, in bytes
    static void WaitForGpuIdle();             // returns once the GPU has finished all submitted work
private:
    std::shared_ptr<BufferType> m_platformBuffer;
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////





} // namespace RenderSys