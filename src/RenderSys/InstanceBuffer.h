#pragma once
#include <RenderSys/Buffer.h>
#include <atomic>
#include <cstdint>
namespace RenderSys
{

// Must match InstanceData in src/resources/Shaders/instance-transform.glsl
struct alignas(16) InstanceData
{
    glm::mat4 m_ModelMatrix;
    // Index of the instance's first matrix in the joint buffer. It is stored, not derived from the instance's index,
    // so instances can be reordered without moving their joint matrices. Only skinned meshes read it.
    uint32_t m_FirstJointMatrix = 0;
};
static_assert(sizeof(InstanceData) == 80);

// The per-instance data of a mesh. For a skinned mesh, that includes a joint matrix per joint of its skin, in a GPU
// buffer of their own.
class InstanceBuffer
{
public:
    static constexpr uint32_t kDefaultCapacity = 64;

    explicit InstanceBuffer(uint32_t capacity = kDefaultCapacity, uint32_t jointsPerInstance = 0);
    ~InstanceBuffer();

    InstanceBuffer(const InstanceBuffer &) = delete;
    InstanceBuffer &operator=(const InstanceBuffer &) = delete;
    InstanceBuffer(InstanceBuffer &&) = delete;
    InstanceBuffer &operator=(InstanceBuffer &&) = delete;

    void SetInstanceData(uint32_t index, glm::mat4 const& modelMatrix);
    void Update();
    const glm::mat4& GetModelMatrix(uint32_t index) const;
    std::shared_ptr<Buffer> GetBuffer() const { return m_buffer; }

    uint32_t GetJointsPerInstance() const { return m_jointsPerInstance; }
    // The instance's GetJointsPerInstance() joint matrices, to be written before the next Update(). Several threads
    // may call this at once, for different instances. Null, after logging and asserting, if index is out of bounds
    // or the buffer has no joints.
    glm::mat4* EditJointMatrices(uint32_t index);
    std::shared_ptr<Buffer> GetJointBuffer() const { return m_jointBuffer; } // null without joints

    uint32_t GetCapacity() const { return static_cast<uint32_t>(m_DataInstances.size()); }
    // How many instances fit in the largest storage buffer the device can bind
    static uint32_t GetMaxCapacity(uint32_t jointsPerInstance = 0);

    // Makes room for instanceCount instances. If the buffer is too small, doubles the capacity until it fits
    // (never past GetMaxCapacity()), waits for the GPU and replaces the GPU buffers; the caller must then point
    // its descriptor at GetBuffer() and GetJointBuffer(). Setup only: never call it while Scene::Update runs.
    // Returns false, after logging and asserting, if instanceCount is over GetMaxCapacity().
    bool Reserve(uint32_t instanceCount);
    
private:
    void Resize(uint32_t capacity); // replaces the GPU buffers, keeping the data of the instances

    std::shared_ptr<Buffer> m_buffer;
    std::atomic<bool> m_Dirty; // set concurrently by Scene::UpdateTransformCache workers (one slot per transform)
    std::vector<InstanceData> m_DataInstances;

    uint32_t m_jointsPerInstance;
    std::shared_ptr<Buffer> m_jointBuffer;
    std::atomic<bool> m_jointsDirty; // set concurrently by Scene::UpdateAnimators workers
    std::vector<glm::mat4> m_jointMatrices; // m_jointsPerInstance per instance
};

} // namespace RenderSys
