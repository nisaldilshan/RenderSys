#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <glm/ext.hpp>

namespace RenderSys
{

// A joint's transform relative to its parent
struct JointPose
{
    glm::vec3 m_translation{0.0f};
    glm::quat m_rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 m_scale{1.0f};

    glm::mat4 ToMatrix() const; // translation * rotation * scale
};

// Keyframes that move the joints of one Skeleton. A clip does not change once it is loaded: which clip an instance
// plays, and at what time, is kept per instance (AnimatorComponent), so any number of instances can share a clip.
struct AnimationClip
{
    enum class Path
    {
        TRANSLATION,
        ROTATION,
        SCALE
    };

    enum class Interpolation
    {
        LINEAR, // spherical for rotations
        STEP,
        CUBICSPLINE
    };

    struct Sampler
    {
        std::vector<float> m_times;
        std::vector<glm::vec4> m_values; // one per time; for CUBICSPLINE three: in-tangent, value, out-tangent
        Interpolation m_interpolation = Interpolation::LINEAR;
    };

    struct Channel
    {
        uint32_t m_joint = 0;   // index into Skeleton::m_joints
        uint32_t m_sampler = 0; // index into m_samplers
        Path m_path = Path::TRANSLATION;
    };

    std::string m_name;
    float m_startTime = 0.0f; // of the first keyframe, in the file's time
    float m_duration = 0.0f;  // from the first keyframe to the last
    std::vector<Sampler> m_samplers;
    std::vector<Channel> m_channels;

    // Writes the parts of pose this clip animates, as they are `time` seconds after its first keyframe. The rest of
    // pose is left as it is. A time outside a sampler's keyframes gives its first or last one.
    void Sample(float time, std::vector<JointPose>& pose) const;
};

} // namespace RenderSys
