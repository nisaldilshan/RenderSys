#include <array>
#include <fstream>
#include <Walnut/Application.h>
#include <RenderSys/Walnut/WalnutAdapter.h>
#include <Walnut/EntryPoint.h>
#include <Walnut/Timer.h>
#include <Walnut/RenderingBackend.h>

#include <RenderSys/Renderer3D.h>
#include <RenderSys/Camera/PerspectiveCamera.h>
#include <RenderSys/Camera/EditorCameraController.h>
#include <RenderSys/Walnut/WalnutInput.h>
#include <RenderSys/Scene/Model.h>
#include <RenderSys/Components/TransformComponent.h>
#include <RenderSys/Components/MeshComponent.h>
#include <RenderSys/Components/TagAndIDComponents.h>
#include <RenderSys/Scene/Scene.h>
#include <RenderSys/Scene/SceneHierarchyPanel.h>
#include <resources/Shaders/ShaderLighting.h>
#include <imgui.h>
#include "Common/GpuTimingPanel.h"

#include "Common/ExampleDockLayout.h"
#include "Common/SunSkyRig.h"

struct alignas(16) MyUniforms {
    glm::mat4x4 projectionMatrix;
    glm::mat4x4 viewMatrix;
	glm::vec3 cameraWorldPosition;
    float time;
};
static_assert(sizeof(MyUniforms) % 16 == 0);
static_assert(sizeof(LightingProperties) == 208, "must match the std140 layout in ShaderLighting.h");

class Renderer3DLayer : public Walnut::Layer
{
public:
	virtual void OnAttach() override
	{
		m_renderer = std::make_unique<RenderSys::Renderer3D>();
		m_renderer->Init();
		m_renderer->SetClearColor(m_clearColor); // OnUIRender only applies changes, and starts equal to it

		if (!loadScene())
		{
			assert(false);
			return;
		}

		const auto shaderDir = std::filesystem::path(SHADER_DIR).string();
		assert(!shaderDir.empty());

		if (Walnut::RenderingBackend::GetBackend() == Walnut::RenderingBackend::BACKEND::Vulkan)
		{
			{
				std::ifstream file(std::string(RESOURCE_DIR) + "/Shaders/instanced-vertex.glsl", std::ios::binary);
				std::vector<char> content((std::istreambuf_iterator<char>(file)),
											std::istreambuf_iterator<char>());

				if (!file.is_open()) {
					std::cerr << "Unable to open file." << std::endl;
					assert(false);
				}
				RenderSys::Shader vertexShader("Vertex", std::string(content.data(), content.size()));
				vertexShader.type = RenderSys::ShaderType::SPIRV;
				vertexShader.stage = RenderSys::ShaderStage::Vertex;
				vertexShader.SetIncludeDirectory(std::string(RESOURCE_DIR) + "/Shaders");
				m_renderer->SetShader(vertexShader);

				// The same shader for meshes with a skin, which follow the pose of their instance
				RenderSys::Shader skinnedVertexShader("Skinned-Vertex", std::string(content.data(), content.size()));
				skinnedVertexShader.type = RenderSys::ShaderType::SPIRV;
				skinnedVertexShader.stage = RenderSys::ShaderStage::Vertex;
				skinnedVertexShader.SetIncludeDirectory(std::string(RESOURCE_DIR) + "/Shaders");
				skinnedVertexShader.AddMacroDefinition("SKINNED");
				m_renderer->SetShader(skinnedVertexShader);
			}

			{
				std::ifstream file(std::string(RESOURCE_DIR) + "/Shaders/pbr-fragment.glsl", std::ios::binary);
				std::vector<char> content((std::istreambuf_iterator<char>(file)),
											std::istreambuf_iterator<char>());

				if (!file.is_open()) {
					std::cerr << "Unable to open file." << std::endl;
					assert(false);
				}

				RenderSys::Shader fragmentShader("Fragment", std::string(content.data(), content.size()));
				fragmentShader.type = RenderSys::ShaderType::SPIRV;
				fragmentShader.stage = RenderSys::ShaderStage::Fragment;
				fragmentShader.SetIncludeDirectory(std::string(RESOURCE_DIR) + "/Shaders");
				m_renderer->SetShader(fragmentShader);
			}
		}
		else if (Walnut::RenderingBackend::GetBackend() == Walnut::RenderingBackend::BACKEND::WebGPU)
		{
			std::ifstream file(shaderDir + "/combined.wgsl", std::ios::binary);
			std::vector<char> content((std::istreambuf_iterator<char>(file)),
										std::istreambuf_iterator<char>());

			if (!file.is_open()) {
				std::cerr << "Unable to open file." << std::endl;
				assert(false);
			}
			RenderSys::Shader shader("Combined", std::string(content.data(), content.size()));
			shader.type = RenderSys::ShaderType::WGSL;
			shader.stage = RenderSys::ShaderStage::VertexAndFragment;
			m_renderer->SetShader(shader);
		}
		else
		{
			assert(false);
		}

		// glTF is right-handed: a left-handed camera shows it mirrored
		m_cameraController = std::make_unique<RenderSys::EditorCameraController>(30.0f, 0.01f, 500.0f, RenderSys::Handedness::Right);
		auto cameraEntity = m_scene->AddCamera(m_cameraController->GetCamera());
		m_cameraController->SetCameraEntity(cameraEntity, m_scene->m_Registry);
		// Down the length of the atrium, with the Woman in the middle of the view
		auto& cameraTransform = m_scene->m_Registry.get<RenderSys::TransformComponent>(cameraEntity);
		cameraTransform.SetTranslation(glm::vec3(-45.0f, 15.0f, 0.0f));
		cameraTransform.SetRotation(glm::vec3(0.0f, glm::radians(90.0f), 0.0f));

		std::vector<RenderSys::VertexAttribute> vertexAttribs(5);

		// Position attribute
		vertexAttribs[0].location = 0;
		vertexAttribs[0].format = RenderSys::VertexFormat::Float32x3;
		vertexAttribs[0].offset = 0;

		// Normal attribute
		vertexAttribs[1].location = 1;
		vertexAttribs[1].format = RenderSys::VertexFormat::Float32x3;
		vertexAttribs[1].offset = offsetof(RenderSys::Vertex, normal);

		// UV attribute
		vertexAttribs[2].location = 2;
		vertexAttribs[2].format = RenderSys::VertexFormat::Float32x2;
		vertexAttribs[2].offset = offsetof(RenderSys::Vertex, texcoord0);

		// Color attribute
		vertexAttribs[3].location = 3;
		vertexAttribs[3].format = RenderSys::VertexFormat::Float32x3;
		vertexAttribs[3].offset = offsetof(RenderSys::Vertex, color);

		// Tangent attribute
		vertexAttribs[4].location = 4;
		vertexAttribs[4].format = RenderSys::VertexFormat::Float32x4;
		vertexAttribs[4].offset = offsetof(RenderSys::Vertex, tangent);

		RenderSys::VertexBufferLayout vertexBufferLayout;
		vertexBufferLayout.attributeCount = (uint32_t)vertexAttribs.size();
		vertexBufferLayout.attributes = vertexAttribs.data();
		vertexBufferLayout.arrayStride = sizeof(RenderSys::Vertex);
		vertexBufferLayout.stepMode = RenderSys::VertexStepMode::Vertex;

		auto view = m_scene->m_Registry.view<RenderSys::MeshComponent, RenderSys::TransformComponent>();
		for (auto entity : view)
		{
			auto& meshComponent = view.get<RenderSys::MeshComponent>(entity);
			auto vertexBuffer = meshComponent.m_Mesh->m_meshData->getVertexBufferForRenderer();
			assert(vertexBuffer.size() > 0);
			const auto vertexBufID = m_renderer->SetVertexBufferData(vertexBuffer, vertexBufferLayout);
			meshComponent.m_Mesh->vertexBufferID = vertexBufID;
			assert(meshComponent.m_Mesh->m_meshData->indices.size() > 0);
			m_renderer->SetIndexBufferData(vertexBufID, meshComponent.m_Mesh->m_meshData->indices);
			const auto skinVertices = meshComponent.m_Mesh->m_meshData->getSkinVerticesForRenderer();
			if (!skinVertices.empty())
				m_renderer->SetSkinVertexData(vertexBufID, skinVertices);
		}
		
		// The root node's children are the models' top nodes in load order: Sponza and the Woman.
		const std::vector<uint32_t> modelNodes = m_scene->GetSceneGraphTreeNode(m_scene->m_rootNodeIndex).GetChildren();
		assert(modelNodes.size() == 2);
		// Sponza's own node scale is 0.008, so 6.25 keeps it at the size the camera is set up for (0.05 per model unit).
		const glm::mat4 modelScale = glm::scale(glm::mat4(1.0f), glm::vec3(6.25f));
		m_scene->AddInstanceOfSubTree(0, modelScale, modelNodes[0], m_scene->m_instancedRootNodeIndex);
		// The Woman faces +z in her file; turn her to face the camera, far enough from it to fit in the view.
		const glm::mat4 womanPlacement = glm::translate(glm::mat4(1.0f), glm::vec3(15.0f, 0.0f, 0.0f)) *
										 glm::rotate(glm::mat4(1.0f), glm::radians(-90.0f), glm::vec3(0.0f, 1.0f, 0.0f)) * modelScale;
		m_woman = m_scene->AddInstanceOfSubTree(0, womanPlacement, modelNodes[1], m_scene->m_instancedRootNodeIndex);
		m_clipNames = m_scene->GetAnimationNames(m_woman);
		playClip(0);

		std::vector<RenderSys::BindGroupLayoutEntry> bindingLayoutEntries(2);
		// The uniform buffer binding that we already had
		RenderSys::BindGroupLayoutEntry& uniformBindingLayout = bindingLayoutEntries[0];
		uniformBindingLayout.setDefault();
		uniformBindingLayout.binding = 0;
		uniformBindingLayout.visibility = RenderSys::ShaderStage::VertexAndFragment;
		uniformBindingLayout.buffer.type = RenderSys::BufferBindingType::Uniform;
		uniformBindingLayout.buffer.minBindingSize = sizeof(MyUniforms);
		uniformBindingLayout.buffer.hasDynamicOffset = false;
		// Lighting Uniforms
		RenderSys::BindGroupLayoutEntry& lightingUniformLayout = bindingLayoutEntries[1];
		lightingUniformLayout.setDefault();
		lightingUniformLayout.binding = 1;
		lightingUniformLayout.visibility = RenderSys::ShaderStage::Fragment; // only Fragment is needed
		lightingUniformLayout.buffer.type = RenderSys::BufferBindingType::Uniform;
		lightingUniformLayout.buffer.minBindingSize = sizeof(LightingProperties);

		m_renderer->CreateUniformBuffer(uniformBindingLayout.binding, sizeof(MyUniforms), 1);
		m_renderer->CreateUniformBuffer(lightingUniformLayout.binding, sizeof(LightingProperties), 1);

		m_renderer->CreateBindGroup(bindingLayoutEntries);
		m_renderer->CreatePipeline(m_cameraController->GetCamera()->GetHandedness());
	}

	virtual void OnDetach() override
	{
		m_models.clear();
		m_sceneHierarchyPanel.reset();
		m_scene.reset();

		m_renderer->Destroy();
	}

	virtual void OnUpdate(float ts) override
	{
        Walnut::Timer timer;
		if (m_viewportWidth == 0 || m_viewportHeight == 0)
			return;

        if (m_viewportWidth != m_renderer->GetWidth() ||
            m_viewportHeight != m_renderer->GetHeight())
        {
			m_renderer->OnResize(m_viewportWidth, m_viewportHeight);
			m_cameraController->GetCamera()->SetAspectRatio((float)m_viewportWidth/ (float)m_viewportHeight);
        }

		if (m_renderer)
		{
			m_cameraController->OnUpdate(RenderSys::GetCameraInputFromWalnut());
			m_scene->Update(ts); // moves the animation on

			m_renderer->BeginFrame();
			m_renderer->BeginRenderPass();

			auto camera = m_cameraController->GetCamera();
			m_myUniformData.viewMatrix = camera->GetViewMatrix();
			m_myUniformData.projectionMatrix = camera->GetProjectionMatrix();
			m_myUniformData.cameraWorldPosition = camera->GetPosition();
			m_myUniformData.time = 0.0f;
			m_renderer->SetUniformBufferData(0, &m_myUniformData, 0);
			m_lightingUniformData = m_lightRig.ToLightingProperties();
			m_renderer->SetUniformBufferData(1, &m_lightingUniformData, 0);
			m_renderer->BindResources();

			auto view = m_scene->m_Registry.view<RenderSys::MeshComponent, 
												RenderSys::TransformComponent, 
												RenderSys::InstanceTagComponent>();
			for (auto entity : view)
			{
				const auto& meshComponent = view.get<RenderSys::MeshComponent>(entity);
				// Every primitive of the mesh draws all its instances, e.g. one per placed robot
				const uint32_t instanceCount = view.get<RenderSys::InstanceTagComponent>(entity).GetInstanceCount();
				m_renderer->RenderMesh(meshComponent, instanceCount);
			}

			m_renderer->EndRenderPass();
			m_renderer->EndFrame();
		}

        m_lastRenderTime = timer.ElapsedMillis();
	}

	virtual void OnUIRender() override
	{
		ImGui::Begin("Settings");
        ImGui::Text("Last render: %.3fms", m_lastRenderTime);
		m_gpuTimingPanel.OnImGuiRender(*m_renderer);
		static ImVec4 newClearColorImgui = ImVec4(0.45f, 0.55f, 0.60f, 1.00f);
		ImGui::ColorEdit3("Clear Color", (float*)&newClearColorImgui); 
		glm::vec4 newClearColor = {newClearColorImgui.x, newClearColorImgui.y, newClearColorImgui.z, newClearColorImgui.w};
		if (newClearColor != m_clearColor)
		{
			m_clearColor = newClearColor;
			m_renderer->SetClearColor(m_clearColor);
		}
		if (ImGui::CollapsingHeader("Animation", ImGuiTreeNodeFlags_DefaultOpen))
			animationSettingsUI();
		if (ImGui::CollapsingHeader("Lighting", ImGuiTreeNodeFlags_DefaultOpen))
			m_lightRig.OnImGuiRender();
		ImGui::End();

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("Viewport");
		m_viewportWidth = ImGui::GetContentRegionAvail().x;
        m_viewportHeight = ImGui::GetContentRegionAvail().y;
		const float imageWidth = m_renderer->GetWidth();
		const float imageHeight = m_renderer->GetHeight();
        ImGui::Image(m_renderer->GetDescriptorSet(), {imageWidth, imageHeight});
		ImGui::End();
        ImGui::PopStyleVar();

		m_sceneHierarchyPanel->OnImGuiRender();
	}

private:
	void playClip(size_t clipIndex)
	{
		m_clipIndex = clipIndex;
		RenderSys::AnimationPlayback playback;
		playback.m_speed = m_paused ? 0.0f : m_animationSpeed;
		m_scene->PlayAnimation(m_woman, m_clipNames.at(clipIndex), playback);
	}

	void animationSettingsUI()
	{
		if (ImGui::BeginCombo("Clip", m_clipNames[m_clipIndex].c_str()))
		{
			for (size_t i = 0; i < m_clipNames.size(); ++i)
			{
				if (ImGui::Selectable(m_clipNames[i].c_str(), i == m_clipIndex))
					playClip(i);
			}
			ImGui::EndCombo();
		}
		bool speedChanged = ImGui::Checkbox("Pause", &m_paused);
		ImGui::SameLine();
		speedChanged |= ImGui::SliderFloat("Speed", &m_animationSpeed, -2.0f, 2.0f, "%.2fx");
		if (speedChanged)
			m_scene->SetAnimationSpeed(m_woman, m_paused ? 0.0f : m_animationSpeed);
	}

	bool loadScene()
	{
		m_scene = std::make_shared<RenderSys::Scene>();
		m_models.reserve(2);
		auto& model1 = m_models.emplace_back(*m_scene);
		if (!model1.load(RESOURCE_DIR "/Models/Sponza/glTF/Sponza.gltf"))
		{
			std::cout << "Error loading GLTF model!" << std::endl;
			return false;
		}

		auto& model2 = m_models.emplace_back(*m_scene);
		if (!model2.load(RESOURCE_DIR "/Models/Woman.gltf"))
		{
			std::cout << "Error loading GLTF model!" << std::endl;
			return false;
		}

		m_scene->printNodeGraph();
		m_sceneHierarchyPanel = std::make_unique<RenderSys::SceneHierarchyPanel>(m_scene);

		return true;
	}

    std::unique_ptr<RenderSys::Renderer3D> m_renderer;
	GpuTimingPanel m_gpuTimingPanel;
    uint32_t m_viewportWidth = 0;
    uint32_t m_viewportHeight = 0;
    float m_lastRenderTime = 0.0f;
	glm::vec4 m_clearColor = glm::vec4(0.45f, 0.55f, 0.60f, 1.00f);

	MyUniforms m_myUniformData;
	SunSkyRig m_lightRig;
	LightingProperties m_lightingUniformData;
	std::unique_ptr<RenderSys::EditorCameraController> m_cameraController;
	std::shared_ptr<RenderSys::Scene> m_scene;
	std::vector<RenderSys::Model> m_models;
	entt::entity m_woman = entt::null; // her instance root
	std::vector<std::string> m_clipNames;
	size_t m_clipIndex = 0;
	float m_animationSpeed = 1.0f;
	bool m_paused = false;
	std::unique_ptr<RenderSys::SceneHierarchyPanel> m_sceneHierarchyPanel;
};

Walnut::Application* Walnut::CreateApplication(int argc, char** argv)
{
	Walnut::ApplicationSpecification spec;
	spec.Name = "Renderer3D Example";
#ifndef NDEBUG
	spec.EnableGraphicsValidation = true; // used only when the loader finds the layer, see VK_LAYER_PATH in launch.json
#endif

	Walnut::Application* app = new Walnut::Application(spec);
	RenderSys::AttachToWalnut();
	ExampleDockLayout layout;
	layout.Left = { "Scene Hierarchy", "Properties" };
	layout.SetAsDefault(*app);
	app->PushLayer<Renderer3DLayer>();
	return app;
}