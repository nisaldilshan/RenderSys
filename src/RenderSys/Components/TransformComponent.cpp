#include "TransformComponent.h"

#include <RenderSys/InstanceBuffer.h>
#include <glm/ext/matrix_transform.hpp>
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/matrix_decompose.hpp>


namespace RenderSys
{

TransformComponent::TransformComponent()
    : m_Scale(glm::vec3(1.0)), m_Rotation(glm::vec3(0.0)), m_Translation(glm::vec3(0.0)), m_Dirty(true)
{}

void TransformComponent::SetMat4Local(const glm::mat4 &mat4)
{
    glm::vec3 translation;
    glm::quat rotation;
    glm::vec3 scale;
    glm::vec3 skew;
    glm::vec4 perspective;
    glm::decompose(mat4, scale, rotation, translation, skew, perspective);

    m_Translation = translation;
    m_Quaternion = rotation;
    m_Rotation = glm::eulerAngles(rotation);
    m_Scale = scale;
    m_Mat4Local = mat4;
    m_LocalFromMatrix = true;
    m_Dirty = true;
}

void TransformComponent::SetMat4Global(const glm::mat4 &parent)
{
    if (m_InstanceBuffer)
    {
        const auto mat4Global = parent * GetMat4Local();
        m_InstanceBuffer->SetInstanceData(m_InstanceIndex, mat4Global);
    }
    else
    {
        m_Mat4Global = parent * GetMat4Local();
    }
    m_Parent = parent;
}

void TransformComponent::UpdateMat4Global()
{
    if (m_InstanceBuffer)
    {
        auto mat4Global = GetMat4Local();
        m_InstanceBuffer->SetInstanceData(m_InstanceIndex, mat4Global);
    }
    else
    {
        m_Mat4Global = GetMat4Local();
    }
}

const glm::mat4 &TransformComponent::GetMat4Local()
{
    if (m_Dirty)
    {
        RecalculateMatrices();
    }
    return m_Mat4Local;
}

const glm::mat4 &TransformComponent::GetMat4Global() const
{
    if (m_InstanceBuffer)
    {
        return m_InstanceBuffer->GetModelMatrix(m_InstanceIndex);
    }
    else
    {
        return m_Mat4Global;
    }
}

bool TransformComponent::GetDirtyFlag() const
{
    return m_Dirty;
}

void TransformComponent::SetInstance(std::shared_ptr<RenderSys::InstanceBuffer> instanceBuffer, uint32_t instanceIndex)
{
    m_InstanceBuffer = instanceBuffer;
    m_InstanceIndex = instanceIndex;
}

glm::vec3 TransformComponent::GetForwardVector() const
{
    constexpr glm::vec3 LOCAL_FORWARD = {0.0f, 0.0f, 1.0f};
    return glm::normalize(m_Quaternion * LOCAL_FORWARD);
}

glm::vec3 TransformComponent::GetRightVector() const
{
    constexpr glm::vec3 LOCAL_RIGHT = {1.0f, 0.0f, 0.0f};
    return glm::normalize(m_Quaternion * LOCAL_RIGHT);
}

glm::vec3 TransformComponent::GetUpVector() const
{
    constexpr glm::vec3 LOCAL_UP = {0.0f, 1.0f, 0.0f};
    return glm::normalize(m_Quaternion * LOCAL_UP);
}

void TransformComponent::RecalculateMatrices()
{
    if (m_LocalFromMatrix)
    {
        m_Mat4Local[3] = glm::vec4(m_Translation, 1.0f);
    }
    else
    {
        auto scale = glm::scale(glm::mat4(1.0f), m_Scale);
        auto rotation = glm::mat4_cast(m_Quaternion);
        auto translation = glm::translate(glm::mat4(1.0f), m_Translation);
        m_Mat4Local = translation * rotation * scale;
    }

    m_Dirty = false;

    if (m_changeNotifyCallback)
    {
        m_ChangeNotifyPending = true;
    }
}

void TransformComponent::FlushChangeNotification()
{
    if (!m_ChangeNotifyPending)
    {
        return;
    }
    m_ChangeNotifyPending = false;
    std::invoke(m_changeNotifyCallback, m_Translation, m_Rotation);
}

void TransformComponent::SetScale(const glm::vec3 &scale)
{
    if (m_Scale == scale)
    {
        return; // No change, no need to recalculate
    }
    m_Scale = scale;
    m_LocalFromMatrix = false;
    m_Dirty = true;
}

void TransformComponent::SetRotation(const glm::vec3& rotation)
{
    if (m_Rotation == rotation)
    {
        return; // No change, no need to recalculate
    }
    m_Rotation = rotation;
    m_Quaternion = glm::quat(rotation);
    m_LocalFromMatrix = false;
    m_Dirty = true;
}

void TransformComponent::SetRotation(const glm::quat &quaternion)
{
    if (m_Quaternion == quaternion)
    {
        return; // No change, no need to recalculate
    }
    m_Quaternion = glm::normalize(quaternion); // as the Euler round trip did; glTF rotations need not be unit length
    m_Rotation = glm::eulerAngles(m_Quaternion);
    m_LocalFromMatrix = false;
    m_Dirty = true;
}

void TransformComponent::SetTranslation(const glm::vec3 &translation)
{
    if (m_Translation == translation)
    {
        return; // No change, no need to recalculate
    }
    m_Translation = translation;
    m_Dirty = true;
}

const glm::mat4& TransformComponent::GetParent() const { return m_Parent; }

} // namespace RenderSys