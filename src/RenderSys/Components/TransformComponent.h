#pragma once

#include <glm/ext.hpp>
#include <string>
#include <memory>
#include <functional> 

namespace RenderSys
{
    class InstanceBuffer;
    class TransformComponent
    {
    public:
        TransformComponent();
        ~TransformComponent() = default;
        TransformComponent(const TransformComponent&) = delete;
        TransformComponent &operator=(const TransformComponent&) = delete;
        TransformComponent(TransformComponent&&) = delete;
        TransformComponent &operator=(TransformComponent&&) = delete;

        void SetScale(const glm::vec3 &scale);
        void SetRotation(const glm::vec3& rotation);
        void SetRotation(const glm::quat &quaternion);
        void SetTranslation(const glm::vec3 &translation);

        const glm::vec3 &GetScale() const { return m_Scale; }
        const glm::vec3 &GetRotation() const { return m_Rotation; }
        const glm::vec3 &GetTranslation() const { return m_Translation; }

        // Keeps the matrix as given, including shear that translation, rotation and scale cannot express (a flattened
        // rotated node under a non-uniformly scaled one). The getters return its decomposition. SetTranslation keeps
        // the rest of the matrix; SetRotation and SetScale rebuild it from translation, rotation and scale.
        void SetMat4Local(const glm::mat4 &mat4);
        void SetMat4Global(const glm::mat4 &parent);
        void UpdateMat4Global();

        const glm::mat4 &GetMat4Local();
        const glm::mat4 &GetMat4Global() const;
        const glm::mat4 &GetParent() const;
        void SetDirtyFlag();
        bool GetDirtyFlag() const;
        void SetInstance(std::shared_ptr<RenderSys::InstanceBuffer> instanceBuffer, uint32_t instanceIndex);
        // The slot this transform writes its global matrix into, if SetInstance gave it one (else a null buffer)
        const std::shared_ptr<RenderSys::InstanceBuffer>& GetInstanceBuffer() const { return m_InstanceBuffer; }
        uint32_t GetInstanceIndex() const { return m_InstanceIndex; }
        void SetChangeNotifyCallback(std::function<void(const glm::vec3&, const glm::vec3&)> callback)
        {
            m_changeNotifyCallback = std::move(callback);
        }
        // Matrices can be recalculated on Scene worker threads, so the change callback is deferred until this is
        // called from the owning thread (Scene::Update does it after the parallel transform update).
        void FlushChangeNotification();

        glm::vec3 GetForwardVector() const;
        glm::vec3 GetRightVector() const;
        glm::vec3 GetUpVector() const;

    private:
        void RecalculateMatrices();

    private:
        bool m_Dirty{true};
        bool m_ChangeNotifyPending{false};

        // local
        glm::vec3 m_Scale = glm::vec3{1.0f};
        glm::vec3 m_Rotation{0.0f}; // Euler angles, for the getter and the change callback
        glm::quat m_Quaternion{1.0f, 0.0f, 0.0f, 0.0f}; // builds the matrix: no Euler round trip, no gimbal pole
        glm::vec3 m_Translation{0.0f};
        glm::mat4 m_Mat4Local = glm::mat4(1.0f);
        bool m_LocalFromMatrix{false}; // m_Mat4Local was set by SetMat4Local and is not rebuilt from the parts

        // global
        glm::mat4 m_Mat4Global = glm::mat4(1.0f);
        glm::mat4 m_Parent = glm::mat4(1.0f);

        std::shared_ptr<RenderSys::InstanceBuffer> m_InstanceBuffer;
        uint32_t m_InstanceIndex = 0;

        std::function<void(const glm::vec3&, const glm::vec3&)> m_changeNotifyCallback;
    };


   
} // namespace RenderSys
