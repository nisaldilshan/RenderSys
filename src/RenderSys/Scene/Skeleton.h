#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <glm/ext.hpp>
#include <RenderSys/Scene/Animation.h>

namespace RenderSys
{

// The joints of a model, shared by all its skins, and the clips that animate them. Every node above a joint in the
// model is a joint here too, even if no skin uses it: its transform moves the joints below it, and clips may animate
// it. Does not change once it is loaded. The poses are kept per instance (AnimatorComponent).
struct Skeleton
{
    static constexpr int32_t NO_PARENT = -1;

    struct Joint
    {
        std::string m_name;
        int32_t m_parent = NO_PARENT; // index into m_joints
        JointPose m_restPose;         // the node's own transform in the model file
    };

    std::vector<Joint> m_joints; // parents before their children
    std::vector<AnimationClip> m_clips;

    const AnimationClip* FindClip(const std::string& name) const; // null if there is none
    void GetRestPose(std::vector<JointPose>& pose) const;
    // The matrix from each joint's space to the model's, for a pose with one entry per joint
    void GetModelMatrices(const std::vector<JointPose>& pose, std::vector<glm::mat4>& modelMatrices) const;
};

// Which joints a skinned mesh's vertices are bound to. The mesh's vertex attributes index m_joints.
struct Skin
{
    std::shared_ptr<const Skeleton> m_skeleton;
    std::vector<uint32_t> m_joints;               // indices into m_skeleton->m_joints
    std::vector<glm::mat4> m_inverseBindMatrices; // one per entry of m_joints: from the mesh's space to the joint's, as bound

    uint32_t GetJointCount() const { return static_cast<uint32_t>(m_joints.size()); }
    // Writes GetJointCount() matrices, which move the mesh's vertices from their bind pose to the posed joints.
    // modelMatrices comes from Skeleton::GetModelMatrices. meshFromModel is the inverse of the mesh node's matrix in
    // the model: the result is relative to that node, so the node's matrix applies to skinned meshes as to any other.
    void GetJointMatrices(const std::vector<glm::mat4>& modelMatrices, const glm::mat4& meshFromModel, glm::mat4* jointMatrices) const;
};

} // namespace RenderSys
