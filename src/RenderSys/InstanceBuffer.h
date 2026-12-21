#pragma once
#include <RenderSys/Buffer.h>
#include <atomic>
#include <cstdint>
namespace RenderSys
{

struct InstanceData
{
    glm::mat4 m_ModelMatrix;
    //glm::mat4 m_NormalMatrix;
};
    
class InstanceBuffer
{
public:
    static constexpr uint32_t kDefaultCapacity = 64;

    explicit InstanceBuffer(uint32_t capacity = kDefaultCapacity);
    ~InstanceBuffer();

    InstanceBuffer(const InstanceBuffer &) = delete;
    InstanceBuffer &operator=(const InstanceBuffer &) = delete;
    InstanceBuffer(InstanceBuffer &&) = delete;
    InstanceBuffer &operator=(InstanceBuffer &&) = delete;

    void SetInstanceData(uint32_t index, glm::mat4 const& modelMatrix);
    void Update();
    const glm::mat4& GetModelMatrix(uint32_t index) const;
    std::shared_ptr<Buffer> GetBuffer() const { return m_buffer; }

    uint32_t GetCapacity() const { return static_cast<uint32_t>(m_DataInstances.size()); }
    static uint32_t GetMaxCapacity(); // Buffer::GetMaxStorageBufferRange() / sizeof(InstanceData)

    // Makes room for instanceCount instances. If the buffer is too small, doubles the capacity until it fits
    // (never past GetMaxCapacity()), waits for the GPU and replaces the GPU buffer; the caller must then point
    // its descriptor at GetBuffer(). Setup only: never call it while Scene::Update runs.
    // Returns false, after logging and asserting, if instanceCount is over GetMaxCapacity().
    bool Reserve(uint32_t instanceCount);
    
private:
    std::shared_ptr<Buffer> m_buffer;
    std::atomic<bool> m_Dirty; // set concurrently by Scene::UpdateTransformCache workers (one slot per transform)
    std::vector<InstanceData> m_DataInstances;
};

} // namespace RenderSys
