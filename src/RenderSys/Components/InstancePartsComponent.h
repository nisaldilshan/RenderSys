#pragma once

#include <cstdint>
#include <vector>
#include <entt/entt.hpp>
#include <glm/glm.hpp>

namespace RenderSys
{

// On the root entity of each instance or copy made by Scene::AddInstanceOfSubTree or Scene::AddCopyOfSubTree.
// The instance draws its source subtree through one slot entity per mesh, flattened under its root, so the nodes of
// the subtree are not entities of the instance. This component keeps what it takes to pose them per instance all the
// same: the subtree, the slot each mesh node writes into, and the instance's own local transforms for some of the
// nodes (its posed parts). Changed through Scene::SetInstancePartTransform and Scene::ResetInstancePartTransform(s).
class InstancePartsComponent
{
public:
    struct Slot
    {
        uint32_t m_sourceNodeIndex; // the mesh node of the source subtree whose mesh the slot draws
        entt::entity m_entity;
    };

    struct PartTransform
    {
        uint32_t m_sourceNodeIndex;
        glm::mat4 m_local; // replaces the source node's local transform, for this instance only
    };

    explicit InstancePartsComponent(uint32_t sourceRootNodeIndex)
        : m_sourceRootNodeIndex(sourceRootNodeIndex)
    {}

    uint32_t GetSourceRootNodeIndex() const { return m_sourceRootNodeIndex; }
    const std::vector<Slot>& GetSlots() const { return m_slots; }
    const std::vector<PartTransform>& GetPartTransforms() const { return m_partTransforms; }

    // The source node's local transform in this instance, or null when the instance uses the source's own
    const glm::mat4* FindPartTransform(uint32_t sourceNodeIndex) const
    {
        for (const auto& part : m_partTransforms)
            if (part.m_sourceNodeIndex == sourceNodeIndex)
                return &part.m_local;
        return nullptr;
    }

private:
    friend class Scene;

    uint32_t m_sourceRootNodeIndex;
    std::vector<Slot> m_slots;                   // in the depth-first order in which a walk of the subtree meets them
    std::vector<PartTransform> m_partTransforms; // only the posed nodes, usually a few
    bool m_slotsOutdated = false;                // m_partTransforms changed since the slots were last recomputed
};

} // namespace RenderSys
