#pragma once
#include <RenderSys/Buffer.h>
#include <atomic>
#include <optional>

namespace RenderSys
{

// The joint matrices of every skinned instance in a scene, in one GPU buffer. Each pose has a range of its own, which
// the instances showing it find through InstanceData::m_FirstJointMatrix. Ranges are never given back one by one.
class JointMatrixBuffer
{
public:
    JointMatrixBuffer() = default;

    JointMatrixBuffer(const JointMatrixBuffer &) = delete;
    JointMatrixBuffer &operator=(const JointMatrixBuffer &) = delete;
    JointMatrixBuffer(JointMatrixBuffer &&) = delete;
    JointMatrixBuffer &operator=(JointMatrixBuffer &&) = delete;

    // Adds a range of jointCount identity matrices and returns the index of its first one. Setup only: it may move
    // the matrices Edit() points to, so never call it while Scene::Update runs.
    // Empty, after logging and asserting, if the device cannot bind a storage buffer that large.
    std::optional<uint32_t> Allocate(uint32_t jointCount);

    // A range's matrices, to be written before the next Update(). Several threads may call this at once, for
    // different ranges. Null, after logging and asserting, if firstMatrix is out of bounds.
    glm::mat4* Edit(uint32_t firstMatrix);

    // Uploads the allocated ranges if any of them changed. If the GPU buffer is too small for them, waits for the GPU
    // and replaces it first; descriptors must then be pointed at the new GetBuffer().
    void Update();

    std::shared_ptr<Buffer> GetBuffer() const { return m_buffer; } // null until an Update() with something allocated
    uint32_t GetMatrixCount() const { return static_cast<uint32_t>(m_matrices.size()); } // in all ranges together

private:
    std::shared_ptr<Buffer> m_buffer;
    size_t m_capacity = 0; // of m_buffer, in matrices
    std::vector<glm::mat4> m_matrices;
    std::atomic<bool> m_dirty{false}; // set concurrently by Scene::UpdateAnimators workers
};

} // namespace RenderSys
