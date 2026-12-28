#include "Animation.h"

#include <algorithm>

namespace RenderSys
{

namespace
{

glm::quat ToQuat(const glm::vec4& xyzw)
{
    return glm::quat(xyzw.w, xyzw.x, xyzw.y, xyzw.z); // glTF stores w last, glm's constructor takes it first
}

glm::vec4 SampleValue(const AnimationClip::Sampler& sampler, const float time, const bool isRotation)
{
    const auto& times = sampler.m_times;
    const auto& values = sampler.m_values;
    const bool isCubic = sampler.m_interpolation == AnimationClip::Interpolation::CUBICSPLINE;
    const auto keyValue = [&](const size_t key) { return isCubic ? values[3 * key + 1] : values[key]; };

    // The keyframes around time: times[next - 1] <= time < times[next]
    const size_t next = std::upper_bound(times.begin(), times.end(), time) - times.begin();
    if (next == 0)
        return keyValue(0);
    const size_t previous = next - 1;
    if (next == times.size() || sampler.m_interpolation == AnimationClip::Interpolation::STEP)
        return keyValue(previous);

    const float interval = times[next] - times[previous];
    const float t = (time - times[previous]) / interval;
    if (isCubic)
    {
        // Hermite spline (glTF 2.0, appendix C). The file's tangents are per second, hence the interval.
        const float t2 = t * t;
        const float t3 = t2 * t;
        return (2.0f * t3 - 3.0f * t2 + 1.0f) * values[3 * previous + 1]
             + (t3 - 2.0f * t2 + t) * interval * values[3 * previous + 2]
             + (3.0f * t2 - 2.0f * t3) * values[3 * next + 1]
             + (t3 - t2) * interval * values[3 * next];
    }
    if (isRotation)
    {
        const glm::quat rotation = glm::slerp(ToQuat(values[previous]), ToQuat(values[next]), t); // the shorter way round
        return glm::vec4(rotation.x, rotation.y, rotation.z, rotation.w);
    }
    return glm::mix(values[previous], values[next], t);
}

} // namespace

glm::mat4 JointPose::ToMatrix() const
{
    glm::mat4 matrix = glm::mat4_cast(m_rotation);
    matrix[0] *= m_scale.x;
    matrix[1] *= m_scale.y;
    matrix[2] *= m_scale.z;
    matrix[3] = glm::vec4(m_translation, 1.0f);
    return matrix;
}

void AnimationClip::Sample(const float time, std::vector<JointPose>& pose) const
{
    for (const Channel& channel : m_channels)
    {
        const glm::vec4 value = SampleValue(m_samplers[channel.m_sampler], m_startTime + time, channel.m_path == Path::ROTATION);
        JointPose& joint = pose[channel.m_joint];
        switch (channel.m_path)
        {
        case Path::TRANSLATION:
            joint.m_translation = value;
            break;
        case Path::ROTATION:
            joint.m_rotation = glm::normalize(ToQuat(value));
            break;
        case Path::SCALE:
            joint.m_scale = value;
            break;
        }
    }
}

} // namespace RenderSys
