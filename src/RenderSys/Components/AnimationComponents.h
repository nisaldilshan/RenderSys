#pragma once

#include <cstdint>
#include <memory>
#include <vector>
#include <glm/glm.hpp>
#include <RenderSys/Scene/Skeleton.h>

namespace RenderSys
{

// How an instance plays a clip
struct AnimationPlayback
{
    float m_time = 0.0f;  // seconds since the clip's first keyframe
    float m_speed = 1.0f; // 0 pauses, a negative speed plays backwards
    bool m_loop = true;   // false stops at the end of the clip and holds that pose
};

// On every mesh entity whose node in the model file has a skin
class SkinComponent
{
public:
    SkinComponent(std::shared_ptr<const Skin> skin, const glm::mat4& meshFromModel)
        : m_skin(std::move(skin))
        , m_meshFromModel(meshFromModel)
    {}

    std::shared_ptr<const Skin> m_skin;
    glm::mat4 m_meshFromModel; // the inverse of the mesh node's matrix in the model, see Skin::GetJointMatrices
};

// On the root entity of each instance or copy (Scene::AddInstanceOfSubTree, Scene::AddCopyOfSubTree) of a subtree
// with skinned meshes: the pose of this one instance. Changed through Scene::PlayAnimation and
// Scene::SetAnimationSpeed, advanced by Scene::Update.
class AnimatorComponent
{
public:
    // Joint matrices of the instance, in the scene's JointMatrixBuffer. Its meshes with the same skin and the same
    // m_meshFromModel need the same matrices, so they share a range.
    struct JointRange
    {
        std::shared_ptr<const Skin> m_skin;
        glm::mat4 m_meshFromModel;
        uint32_t m_firstMatrix;
    };

    struct AnimatedSkeleton
    {
        std::shared_ptr<const Skeleton> m_skeleton;
        const AnimationClip* m_clip = nullptr; // one of m_skeleton's, or null for its rest pose
        AnimationPlayback m_playback;
        std::vector<JointRange> m_jointRanges;
        bool m_poseOutdated = true; // the joint matrices do not show m_clip at m_playback.m_time yet
    };

    const std::vector<AnimatedSkeleton>& GetSkeletons() const { return m_skeletons; }

private:
    friend class Scene;

    std::vector<AnimatedSkeleton> m_skeletons; // one per model in the subtree that has skinned meshes, so usually one
};

} // namespace RenderSys
