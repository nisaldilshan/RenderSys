#include "Skeleton.h"

#include <algorithm>
#include <cassert>

namespace RenderSys
{

const AnimationClip* Skeleton::FindClip(const std::string& name) const
{
    const auto clip = std::find_if(m_clips.begin(), m_clips.end(), [&](const AnimationClip& c) { return c.m_name == name; });
    return clip != m_clips.end() ? &*clip : nullptr;
}

void Skeleton::GetRestPose(std::vector<JointPose>& pose) const
{
    pose.resize(m_joints.size());
    for (size_t i = 0; i < m_joints.size(); i++)
        pose[i] = m_joints[i].m_restPose;
}

void Skeleton::GetModelMatrices(const std::vector<JointPose>& pose, std::vector<glm::mat4>& modelMatrices) const
{
    assert(pose.size() == m_joints.size());
    modelMatrices.resize(m_joints.size());
    for (size_t i = 0; i < m_joints.size(); i++)
    {
        const int32_t parent = m_joints[i].m_parent; // comes before i, so its matrix is final
        const glm::mat4 local = pose[i].ToMatrix();
        modelMatrices[i] = parent == NO_PARENT ? local : modelMatrices[parent] * local;
    }
}

void Skin::GetJointMatrices(const std::vector<glm::mat4>& modelMatrices, const glm::mat4& meshFromModel, glm::mat4* jointMatrices) const
{
    for (size_t i = 0; i < m_joints.size(); i++)
        jointMatrices[i] = meshFromModel * modelMatrices[m_joints[i]] * m_inverseBindMatrices[i];
}

} // namespace RenderSys
