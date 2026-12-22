#include "SceneHierarchyPanel.h"
#include <RenderSys/Components/TransformComponent.h>
#include <RenderSys/Components/MeshComponent.h>
#include <RenderSys/Components/TagAndIDComponents.h>
#include <RenderSys/Components/LightComponents.h>
#include <RenderSys/Components/CameraComponents.h>
#include <RenderSys/Components/InstancePartsComponent.h>

#include <glm/gtc/type_ptr.hpp>
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/matrix_decompose.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>

/* The Microsoft C++ compiler is non-compliant with the C++ standard and needs
 * the following definition to disable a security warning on std::strncpy().
 */
#ifdef _MSVC_LANG
  #define _CRT_SECURE_NO_WARNINGS
#endif

namespace RenderSys
{
    extern const std::filesystem::path g_AssetPath;

    SceneHierarchyPanel::SceneHierarchyPanel(const std::shared_ptr<Scene> scene)
    {
        SetContext(scene);
    }

    void SceneHierarchyPanel::SetContext(const std::shared_ptr<Scene> scene)
    {
        m_Context = scene;
        ClearSelection();
    }

    void SceneHierarchyPanel::ClearSelection()
    {
        m_SelectionContext = entt::null;
        m_SelectedPart = {};
        m_PartEdit.m_valid = false;
    }

    void SceneHierarchyPanel::OnImGuiRender()
    {
        // Scene Hierarchy Panel
		ImGui::Begin("Scene Hierarchy");

		if (m_Context)
		{
            // Directly iterate through all entities in the registry
            // for (auto entity : m_Context->m_Registry.view<entt::entity>()) {
            //     DrawEntityNode(entity);
            // }
            DrawEntityNodes();

			if (ImGui::IsMouseDown(0) && ImGui::IsWindowHovered())
				ClearSelection();

			// Right click on blank space
			// if (ImGui::BeginPopupContextWindow(0, 1, false))
			// {
			// 	if (ImGui::MenuItem("Create Empty Entity"))
			// 		m_Context->CreateEntity("Empty Entity");

			// 	ImGui::EndPopup();
			// }
		}
		
        ImGui::End();

		// Properties Panel
        ImGui::Begin("Properties");

        if (m_SelectionContext != entt::null)
        {
            DrawComponents(m_SelectionContext);
        }
        else if (m_SelectedPart.m_instanceRoot != entt::null)
        {
            DrawInstancePartProperties();
        }

        ImGui::End();
    }
    
    void SceneHierarchyPanel::SetSelectedEntity(entt::entity entity)
    {
        ClearSelection();
        m_SelectionContext = entity;
    }

    void SceneHierarchyPanel::SelectInstancePart(entt::entity instanceRoot, uint32_t sourceNodeIndex)
    {
        ClearSelection();
        m_SelectedPart = {instanceRoot, sourceNodeIndex};
    }

    void SceneHierarchyPanel::DrawEntityNodes()
    {
        DrawEntityNodeRecursive(m_Context->GetSceneGraphTreeNode(m_Context->m_instancedRootNodeIndex));
    }

    void SceneHierarchyPanel::DrawEntityNodeRecursive(SceneGraph::TreeNode& node)
    {
        entt::entity entity = node.GetGameObject();
        if (m_Context->m_Registry.all_of<InstanceTagComponent>(entity))
        {
            return;
        }

        std::string tag = "NULL";
        if (m_Context->m_Registry.all_of<TagComponent>(entity))
        {
            tag = m_Context->m_Registry.get<TagComponent>(entity).Tag;
        }

        // An instance root lists the nodes of its model, which can be posed per instance, in place of its mesh slots.
        // A slot holds a matrix that the instance recomputes from those nodes, so it is not shown for editing.
        const auto* parts = m_Context->m_Registry.try_get<InstancePartsComponent>(entity);

        ImGuiTreeNodeFlags flags = (m_SelectionContext == entity ? ImGuiTreeNodeFlags_Selected : 0) | ImGuiTreeNodeFlags_OpenOnArrow;
        flags |= ImGuiTreeNodeFlags_SpanAvailWidth;

        // Check if entity has children
        bool hasChildren = parts != nullptr;
        if (node.GetChildren().size() > 0)
        {
            hasChildren = true;
        }

        if (!hasChildren)
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;

        bool opened = ImGui::TreeNodeEx((void*)(uint64_t)(uint32_t)entity, flags, "%s", tag.c_str());

        if (ImGui::IsItemClicked())
        {
            SetSelectedEntity(entity);
        }

        bool entityDeleted = false;
        if (ImGui::BeginPopupContextItem())
        {
            if (ImGui::MenuItem("Delete Entity"))
                entityDeleted = true;

            ImGui::EndPopup();
        }

        if (opened && hasChildren)
        {
            if (parts)
            {
                // Under its own ID: part IDs are source node indices, which could equal a child entity's ID
                ImGui::PushID("Parts");
                DrawInstancePartNodeRecursive(entity, parts->GetSourceRootNodeIndex());
                ImGui::PopID();
            }

            auto& children = node.GetChildren();
            for (auto child : children)
            {
                auto& childNode = m_Context->GetSceneGraphTreeNode(child);
                const auto& slots = parts ? parts->GetSlots() : std::vector<InstancePartsComponent::Slot>{};
                const auto isSlot = [&](const InstancePartsComponent::Slot& slot) { return slot.m_entity == childNode.GetGameObject(); };
                if (parts && std::any_of(slots.begin(), slots.end(), isSlot))
                    continue;
                DrawEntityNodeRecursive(childNode);
            }
            ImGui::TreePop();
        }

        if (entityDeleted)
        {
            if (m_SelectionContext == entity || m_SelectedPart.m_instanceRoot == entity)
                ClearSelection();
            m_Context->DestroyEntity(entity);
        }
    }

    // A node of the instance's source subtree, and the nodes below it
    void SceneHierarchyPanel::DrawInstancePartNodeRecursive(entt::entity instanceRoot, uint32_t sourceNodeIndex)
    {
        auto& sourceNode = m_Context->GetSceneGraphTreeNode(sourceNodeIndex);
        const bool selected = m_SelectedPart.m_instanceRoot == instanceRoot && m_SelectedPart.m_sourceNodeIndex == sourceNodeIndex;
        const bool hasChildren = sourceNode.Children() > 0;

        ImGuiTreeNodeFlags flags = (selected ? ImGuiTreeNodeFlags_Selected : 0) | ImGuiTreeNodeFlags_OpenOnArrow;
        flags |= ImGuiTreeNodeFlags_SpanAvailWidth;
        if (!hasChildren)
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;

        // Every instance of the model shows the same source nodes: the ID is unique within the instance root's node
        const bool opened = ImGui::TreeNodeEx((void*)(uint64_t)sourceNodeIndex, flags, "%s", sourceNode.GetName().c_str());
        if (ImGui::IsItemClicked())
        {
            SelectInstancePart(instanceRoot, sourceNodeIndex);
        }

        if (opened && hasChildren)
        {
            for (auto child : sourceNode.GetChildren())
            {
                DrawInstancePartNodeRecursive(instanceRoot, child);
            }
            ImGui::TreePop();
        }
    }

    static void DrawVec3Control(const std::string& label, glm::vec3& values, float resetValue, float columnWidth)
    {
        ImGuiIO& io = ImGui::GetIO();
        auto boldFont = io.Fonts->Fonts[0];

        ImGui::PushID(label.c_str());

        ImGui::Columns(2);
        ImGui::SetColumnWidth(0, columnWidth);
        ImGui::Text("%s", label.c_str());
        ImGui::NextColumn();

        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2{ 0, 0 });

        float lineHeight = GImGui->FontSize + GImGui->Style.FramePadding.y * 2.0f;
        ImVec2 buttonSize = { lineHeight + 3.0f, lineHeight };
        // The three buttons and three fields share what is left of the column, so they fit a narrow panel
        ImGui::PushMultiItemsWidths(3, ImGui::GetContentRegionAvail().x - 3.0f * buttonSize.x);

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{ 0.8f, 0.1f, 0.15f, 1.0f });
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{ 0.9f, 0.2f, 0.2f, 1.0f });
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{ 0.8f, 0.1f, 0.15f, 1.0f });
        ImGui::PushFont(boldFont);
        if (ImGui::Button("X", buttonSize))
            values.x = resetValue;
        ImGui::PopFont();
        ImGui::PopStyleColor(3);

        ImGui::SameLine();
        ImGui::DragFloat("##X", &values.x, 0.1f);
        ImGui::PopItemWidth();
        ImGui::SameLine();

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{ 0.2f, 0.7f, 0.3f, 1.0f });
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{ 0.3f, 0.8f, 0.3f, 1.0f });
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{ 0.2f, 0.7f, 0.3f, 1.0f });
        ImGui::PushFont(boldFont);
        if (ImGui::Button("Y", buttonSize))
            values.y = resetValue;
        ImGui::PopFont();
        ImGui::PopStyleColor(3);

        ImGui::SameLine();
        ImGui::DragFloat("##Y", &values.y, 0.1f);
        ImGui::PopItemWidth();
        ImGui::SameLine();

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{ 0.1f, 0.2f, 0.8f, 1.0f });
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{ 0.2f, 0.3f, 0.9f, 1.0f });
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{ 0.1f, 0.2f, 0.8f, 1.0f });
        ImGui::PushFont(boldFont);
        if (ImGui::Button("Z", buttonSize))
            values.z = resetValue;
        ImGui::PopFont();
        ImGui::PopStyleColor(3);

        ImGui::SameLine();
        ImGui::DragFloat("##Z", &values.z, 0.1f);
        ImGui::PopItemWidth();

        ImGui::PopStyleVar();

        ImGui::Columns(1);

        ImGui::PopID();
    }

    template <typename T, typename UIFunction>
    static void DrawComponent(entt::registry& registry, const std::string& name, entt::entity entity, UIFunction uiFunction)
    {
		constexpr ImGuiTreeNodeFlags treeNodeFlags = ImGuiTreeNodeFlags_DefaultOpen |
		                                             ImGuiTreeNodeFlags_Framed |
                                                     ImGuiTreeNodeFlags_SpanAvailWidth |
		                                             ImGuiTreeNodeFlags_AllowOverlap |
                                                     ImGuiTreeNodeFlags_FramePadding;
		if (registry.all_of<T>(entity))
		{
            auto& component = registry.get<T>(entity);
            ImVec2 contentRegionAvailable = ImGui::GetContentRegionAvail();

            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{ 4,4 });
            float lineHeight = GImGui->FontSize + GImGui->Style.FramePadding.y * 2.0f;
            ImGui::Separator();
            bool open = ImGui::TreeNodeEx((void*)typeid(T).hash_code(), treeNodeFlags, "%s", name.c_str());
            ImGui::PopStyleVar();

            ImGui::SameLine(contentRegionAvailable.x - lineHeight * 0.5f);
            if (ImGui::Button("+", ImVec2{ lineHeight, lineHeight }))
            {
                ImGui::OpenPopup("ComponentSettings");
            }

            bool removeComponent = false;
            if (ImGui::BeginPopup("ComponentSettings"))
            {
                if (ImGui::MenuItem("Remove Component"))
                    removeComponent = true;

                ImGui::EndPopup();
            }

            if (open)
            {
                uiFunction(component);
                ImGui::TreePop();
            }

            if (removeComponent)
            {
                registry.remove<T>(entity);
            }
        }
    }

    void SceneHierarchyPanel::DrawComponents(entt::entity entity)
    {
        //if (m_Context->m_Registry.all_of<TagComponent>(entity))
        {
            std::string tag = "NULL";
            if (m_Context->m_Registry.all_of<TagComponent>(entity))
            {
                tag = m_Context->m_Registry.get<TagComponent>(entity).Tag;
            }

            char buffer[256];
            memset(buffer, 0, sizeof(buffer));
            assert(tag.size() < sizeof(buffer));
            strcpy(buffer, tag.c_str());

            // Leaves room for the "Add Component" button on the same line
            const ImGuiStyle& style = ImGui::GetStyle();
            const float buttonWidth = ImGui::CalcTextSize("Add Component").x + style.FramePadding.x * 2.0f;
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - buttonWidth - style.ItemSpacing.x);
            if (ImGui::InputText("##Tag", buffer, sizeof(buffer)))
            {
                tag = std::string(buffer);
            }
        }

        ImGui::SameLine();
        ImGui::PushItemWidth(-1);

        if (ImGui::Button("Add Component"))
            ImGui::OpenPopup("AddComponent");

        if (ImGui::BeginPopup("AddComponent"))
        {
            // if (!m_SelectionContext.HasComponent<CameraComponent>())
            // {
            //     if (ImGui::MenuItem("Camera"))
            //     {
            //         m_SelectionContext.AddComponent<CameraComponent>();
            //         ImGui::CloseCurrentPopup();
            //     }
            // }
            
            // if (!m_SelectionContext.HasComponent<SpriteRendererComponent>())
            // {
            //     if (ImGui::MenuItem("Sprite Renderer"))
            //     {
            //         m_SelectionContext.AddComponent<SpriteRendererComponent>();
            //         ImGui::CloseCurrentPopup();
            //     }
            // }

            // if (!m_SelectionContext.HasComponent<Rigidbody2DComponent>())
            // {
            //     if (ImGui::MenuItem("Rigidbody 2D"))
            //     {
            //         m_SelectionContext.AddComponent<Rigidbody2DComponent>();
            //         ImGui::CloseCurrentPopup();
            //     }
            // }

            // if (!m_SelectionContext.HasComponent<BoxCollider2DComponent>())
            // {
            //     if (ImGui::MenuItem("Box Collider 2D"))
            //     {
            //         m_SelectionContext.AddComponent<BoxCollider2DComponent>();
            //         ImGui::CloseCurrentPopup();
            //     }
            // }
            

            ImGui::EndPopup();
        }

        ImGui::PopItemWidth();

		DrawComponent<TransformComponent>(m_Context->m_Registry, "Transform", entity,
		    [](auto& component)
		    {
                auto position = component.GetTranslation();
			    DrawVec3Control("Position", position, 0.0f, 80.0f);
                component.SetTranslation(position);

			    glm::vec3 rotation = glm::degrees(component.GetRotation());
			    DrawVec3Control("Rotation", rotation, 0.0f, 80.0f);
                component.SetRotation(glm::radians(rotation));

                auto scale = component.GetScale();
			    DrawVec3Control("Scale", scale, 1.0f, 80.0f);
                component.SetScale(scale);
		    });

        DrawComponent<DirectionalLightComponent>(m_Context->m_Registry, "Directional Light", entity,
		    [](auto& component)
		    {
		        ImGui::ColorEdit3("Color", (float*)&component.m_Color);
		    	//DrawVec3Control("Direction", component.m_Direction, 1.0f, 100.0f);
		    });

		DrawComponent<PerspectiveCameraComponent>(m_Context->m_Registry, "Perspective Camera", entity,
		    [](auto& component)
		    {
			    std::shared_ptr<RenderSys::PerspectiveCamera> camera = component.m_Camera;
			    ImGui::Checkbox("Primary", &component.IsPrimary);

                float perspectiveFov = camera->GetFOV();
                if (ImGui::DragFloat("Vertical FOV", &perspectiveFov))
                    camera->SetFOV(perspectiveFov);

                float perspectiveNear = camera->GetNearClip();
                if (ImGui::DragFloat("Near", &perspectiveNear))
                    camera->SetNearClip(perspectiveNear);

                float perspectiveFar = camera->GetFarClip();
                if (ImGui::DragFloat("Far", &perspectiveFar))
                    camera->SetFarClip(perspectiveFar);

			    // if (camera.GetProjectionType() == SceneCamera::ProjectionType::Orthographic)
			    // {
				//     float orthoSize = camera.GetOrthographicSize();
				//     if (ImGui::DragFloat("Size", &orthoSize))
				// 	    camera.SetOrthographicSize(orthoSize);

				//     float orthoNear = camera.GetOrthographicNearClip();
				//     if (ImGui::DragFloat("Near", &orthoNear))
				// 	    camera.SetOrthographicNearClip(orthoNear);

				//     float orthoFar = camera.GetOrthographicFarClip();
				//     if (ImGui::DragFloat("Far", &orthoFar))
				// 	    camera.SetOrthographicFarClip(orthoFar);

				//     ImGui::Checkbox("Fixed Aspect Ratio", &component.FixedAspectRatio);
			    // }
		    });

		// DrawComponent<SpriteRendererComponent>(
		//     "Sprite Renderer", entity,
		//     [](auto& component)
		//     {
        //         ImGui::ColorEdit4("Color", glm::value_ptr(component.Color));
                
		// 	    ImGui::Button("Texture", ImVec2(100.0f, 0.0f));
		// 	    if (ImGui::BeginDragDropTarget())
		// 	    {
		// 		    if (const ImGuiPayload* payload =
		// 		            ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
		// 		    {
		// 			    const wchar_t* path = (const wchar_t*)payload->Data;
		// 			    std::filesystem::path texturePath = std::filesystem::path(g_AssetPath) / path;
		// 			    component.Texture = Texture2D::Create(texturePath.string());
		// 		    }
		// 		    ImGui::EndDragDropTarget();
		// 	    }

		// 	    ImGui::DragFloat("Tiling Factor", &component.TilingFactor, 0.1f, 0.0f, 100.0f);
		//     });

        // DrawComponent<Rigidbody2DComponent>(
        //     "Rigidbody 2D", entity,
        //     [](auto& component)
        //     {
        //         const char* bodyTypeStrings[] = { "Static", "Dynamic", "Kinematic" };
        //         const char* currentBodyTypeString = bodyTypeStrings[(int)component.Type];

        //         if (ImGui::BeginCombo("Body Type", currentBodyTypeString))
        //         {
        //             for (int i = 0; i < 3; i++)
        //             {
        //                 bool isSelected = currentBodyTypeString == bodyTypeStrings[i];
        //                 if (ImGui::Selectable(bodyTypeStrings[i], isSelected))
        //                 {
        //                     currentBodyTypeString = bodyTypeStrings[i];
        //                     component.Type = (Rigidbody2DComponent::BodyType)i;
        //                 }

        //                 if (isSelected)
        //                     ImGui::SetItemDefaultFocus();
        //             }

        //             ImGui::EndCombo();
        //         }

        //         ImGui::Checkbox("Fixed Rotation", &component.FixedRotation);
        //     });

        // DrawComponent<BoxCollider2DComponent>(
        //     "Box Collider 2D", entity,
        //     [](auto& component)
		// {
		// 	ImGui::DragFloat2("Offset", glm::value_ptr(component.Offset));
		// 	ImGui::DragFloat2("Size", glm::value_ptr(component.Size));
		// 	ImGui::DragFloat("Density", &component.Density, 0.01f, 0.0f, 1.0f);
		// 	ImGui::DragFloat("Friction", &component.Friction, 0.01f, 0.0f, 1.0f);
		// 	ImGui::DragFloat("Restitution", &component.Restitution, 0.01f, 0.0f, 1.0f);
		// 	ImGui::DragFloat("Restitution Threshold", &component.RestitutionThreshold, 0.01f, 0.0f);
		// });
	}

    static void DecomposePartMatrix(const glm::mat4& matrix, glm::vec3& translation, glm::vec3& rotationDegrees, glm::vec3& scale)
    {
        const auto sanitizeVec3 = [](const glm::vec3& v, float fallback) {
            return glm::vec3(
                std::isfinite(v.x) ? v.x : fallback,
                std::isfinite(v.y) ? v.y : fallback,
                std::isfinite(v.z) ? v.z : fallback);
        };

        const glm::vec3 col0(matrix[0]);
        const glm::vec3 col1(matrix[1]);
        const glm::vec3 col2(matrix[2]);
        const glm::vec3 colLengths(glm::length(col0), glm::length(col1), glm::length(col2));
        constexpr float kMinAxisLength = 1e-6f;

        if (std::abs(matrix[3][3]) > kMinAxisLength &&
            colLengths.x > kMinAxisLength && colLengths.y > kMinAxisLength && colLengths.z > kMinAxisLength)
        {
            glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
            glm::vec3 skew{0.0f};
            glm::vec4 perspective{0.0f};
            if (glm::decompose(matrix, scale, rotation, translation, skew, perspective))
            {
                const glm::vec3 euler = glm::degrees(glm::eulerAngles(rotation));
                if (std::isfinite(euler.x) && std::isfinite(euler.y) && std::isfinite(euler.z) &&
                    std::isfinite(scale.x) && std::isfinite(scale.y) && std::isfinite(scale.z) &&
                    std::isfinite(translation.x) && std::isfinite(translation.y) && std::isfinite(translation.z))
                {
                    rotationDegrees = euler;
                    return;
                }
            }
        }

        // Singular or zero-scaled axis: glm::decompose would divide by zero and yield NaNs.
        translation = sanitizeVec3(glm::vec3(matrix[3]), 0.0f);
        scale = sanitizeVec3(colLengths, 0.0f);
        rotationDegrees = glm::vec3(0.0f);

        // If only one scale axis collapsed to zero, reconstruct the orthonormal basis from the other two.
        glm::mat3 basis(1.0f);
        if (scale.x <= kMinAxisLength && scale.y > kMinAxisLength && scale.z > kMinAxisLength)
        {
            const glm::vec3 u1 = col1 / scale.y;
            const glm::vec3 u0 = glm::cross(u1, col2 / scale.z);
            if (glm::length(u0) > 1e-4f)
            {
                basis[0] = glm::normalize(u0);
                basis[1] = u1;
                basis[2] = glm::normalize(glm::cross(basis[0], basis[1]));
                rotationDegrees = sanitizeVec3(glm::degrees(glm::eulerAngles(glm::quat_cast(basis))), 0.0f);
            }
        }
        else if (scale.y <= kMinAxisLength && scale.x > kMinAxisLength && scale.z > kMinAxisLength)
        {
            const glm::vec3 u0 = col0 / scale.x;
            const glm::vec3 u1 = glm::cross(col2 / scale.z, u0);
            if (glm::length(u1) > 1e-4f)
            {
                basis[0] = u0;
                basis[1] = glm::normalize(u1);
                basis[2] = glm::normalize(glm::cross(basis[0], basis[1]));
                rotationDegrees = sanitizeVec3(glm::degrees(glm::eulerAngles(glm::quat_cast(basis))), 0.0f);
            }
        }
        else if (scale.z <= kMinAxisLength && scale.x > kMinAxisLength && scale.y > kMinAxisLength)
        {
            const glm::vec3 u0 = col0 / scale.x;
            const glm::vec3 u2 = glm::cross(u0, col1 / scale.y);
            if (glm::length(u2) > 1e-4f)
            {
                basis[0] = u0;
                basis[2] = glm::normalize(u2);
                basis[1] = glm::normalize(glm::cross(basis[2], basis[0]));
                rotationDegrees = sanitizeVec3(glm::degrees(glm::eulerAngles(glm::quat_cast(basis))), 0.0f);
            }
        }
    }

    // Edits the selected part's local transform for its instance only, with the same controls as a Transform component
    void SceneHierarchyPanel::DrawInstancePartProperties()
    {
        const auto [instanceRoot, sourceNodeIndex] = m_SelectedPart;
        const auto local = m_Context->GetInstancePartTransform(instanceRoot, sourceNodeIndex);
        if (!local)
        {
            ClearSelection(); // the instance is gone
            return;
        }

        auto& registry = m_Context->m_Registry;
        const auto& sourceNode = m_Context->GetSceneGraphTreeNode(sourceNodeIndex);
        ImGui::TextUnformatted(sourceNode.GetName().c_str());
        if (const auto* tag = registry.try_get<TagComponent>(instanceRoot))
        {
            ImGui::TextDisabled("Part of %s", tag->Tag.c_str());
        }
        if (const auto* mesh = registry.try_get<MeshComponent>(sourceNode.GetGameObject()))
        {
            ImGui::TextDisabled("Mesh: %s", mesh->m_Name.c_str());
        }

        if (!m_PartEdit.m_valid || m_PartEdit.m_local != *local)
        {
            DecomposePartMatrix(*local, m_PartEdit.m_translation, m_PartEdit.m_rotationDegrees, m_PartEdit.m_scale);
            m_PartEdit.m_local = *local;
            m_PartEdit.m_valid = true;
        }

        constexpr ImGuiTreeNodeFlags treeNodeFlags = ImGuiTreeNodeFlags_DefaultOpen |
                                                     ImGuiTreeNodeFlags_Framed |
                                                     ImGuiTreeNodeFlags_SpanAvailWidth |
                                                     ImGuiTreeNodeFlags_FramePadding;
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{ 4,4 });
        ImGui::Separator();
        const bool open = ImGui::TreeNodeEx("PartTransform", treeNodeFlags, "Transform");
        ImGui::PopStyleVar();
        ImGui::SetItemTooltip("Relative to the parent node, for this instance only");
        if (!open)
        {
            return;
        }

        auto translation = m_PartEdit.m_translation;
        auto rotationDegrees = m_PartEdit.m_rotationDegrees;
        auto scale = m_PartEdit.m_scale;
        DrawVec3Control("Position", translation, 0.0f, 80.0f);
        DrawVec3Control("Rotation", rotationDegrees, 0.0f, 80.0f);
        DrawVec3Control("Scale", scale, 1.0f, 80.0f);
        const bool translationChanged = translation != m_PartEdit.m_translation;
        const bool rotationChanged = rotationDegrees != m_PartEdit.m_rotationDegrees;
        const bool scaleChanged = scale != m_PartEdit.m_scale;
        if (translationChanged || rotationChanged || scaleChanged)
        {
            glm::mat4 edited;
            const bool isAffine = m_PartEdit.m_local[0][3] == 0.0f && m_PartEdit.m_local[1][3] == 0.0f &&
                                  m_PartEdit.m_local[2][3] == 0.0f && m_PartEdit.m_local[3][3] == 1.0f;
            if (!rotationChanged && !scaleChanged && isAffine)
            {
                // Like TransformComponent::SetTranslation: keep the upper 3x3 (shear and exact 90-deg rotations) intact
                edited = m_PartEdit.m_local;
                edited[3] = glm::vec4(translation, 1.0f);
            }
            else
            {
                // Built like TransformComponent builds its matrix, from a quaternion of the Euler angles
                edited = glm::translate(glm::mat4(1.0f), translation) *
                         glm::mat4_cast(glm::quat(glm::radians(rotationDegrees))) *
                         glm::scale(glm::mat4(1.0f), scale);
            }
            m_Context->SetInstancePartTransform(instanceRoot, sourceNodeIndex, edited);
            m_PartEdit = {edited, translation, rotationDegrees, scale, true};
        }

        const bool posed = registry.get<InstancePartsComponent>(instanceRoot).FindPartTransform(sourceNodeIndex) != nullptr;
        ImGui::BeginDisabled(!posed);
        if (ImGui::Button("Reset to model pose"))
        {
            // Force a fresh read next frame even when the posed matrix numerically equals the model's matrix
            m_Context->ResetInstancePartTransform(instanceRoot, sourceNodeIndex);
            m_PartEdit.m_valid = false;
        }
        ImGui::EndDisabled();
        ImGui::TreePop();
    }
}