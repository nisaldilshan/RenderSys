#pragma once

#include <RenderSys/Scene/Scene.h>
#include <glm/glm.hpp>

namespace RenderSys
{

class SceneHierarchyPanel
{
public:
    SceneHierarchyPanel() = default;
    SceneHierarchyPanel(const std::shared_ptr<Scene> scene);
    ~SceneHierarchyPanel() = default;

    void SetContext(const std::shared_ptr<Scene> scene);
    void OnImGuiRender();

    entt::entity GetSelectedEntity() const { return m_SelectionContext; }
    void SetSelectedEntity(entt::entity entity);
private:
    void DrawEntityNodes();
    void DrawEntityNodeRecursive(SceneGraph::TreeNode& node);
    void DrawInstancePartNodeRecursive(entt::entity instanceRoot, uint32_t sourceNodeIndex);
    void DrawComponents(entt::entity entity);
    void DrawInstancePartProperties();
    void SelectInstancePart(entt::entity instanceRoot, uint32_t sourceNodeIndex);
    void ClearSelection();

    std::shared_ptr<Scene> m_Context;
    entt::entity m_SelectionContext = entt::null;

    // A part of an instance (a node of the subtree it was made from, see Scene::SetInstancePartTransform). Parts are
    // not entities, so one is selected apart from m_SelectionContext, and at most one of the two is set.
    struct SelectedPart
    {
        entt::entity m_instanceRoot = entt::null;
        uint32_t m_sourceNodeIndex = SceneGraph::NODE_INVALID;
    };
    SelectedPart m_SelectedPart;

    // The selected part's transform as the Properties panel edits it. Kept between frames so that the rotation does
    // not drift through a matrix decomposition every frame, and read again when the part's transform is changed
    // elsewhere (by the application, or by a reset).
    struct PartTransformEdit
    {
        glm::mat4 m_local{1.0f}; // the transform the fields were last read from or written to
        glm::vec3 m_translation{0.0f};
        glm::vec3 m_rotationDegrees{0.0f};
        glm::vec3 m_scale{1.0f};
        bool m_valid = false;
    };
    PartTransformEdit m_PartEdit;

    friend class Scene;
};
    
} // namespace 
