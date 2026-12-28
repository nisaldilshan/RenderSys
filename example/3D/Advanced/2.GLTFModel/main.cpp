#include <algorithm>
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
#include <glm/gtc/constants.hpp>
#include <imgui.h>
#include "Common/GpuTimingPanel.h"

#include "Common/ExampleDockLayout.h"

struct alignas(16) MyUniforms {
    glm::mat4x4 projectionMatrix;
    glm::mat4x4 viewMatrix;
	glm::vec3 cameraWorldPosition;
    float time;
};
static_assert(sizeof(MyUniforms) % 16 == 0);

static_assert(sizeof(LightingProperties) == 208, "must match the std140 layout in ShaderLighting.h");

// The two opposite lights and the 0.03 ambient this example always had. The shaders now divide
// the Lambert term by pi, so the light colors carry a factor of pi to keep the same brightness.
static LightingProperties GetLighting()
{
	LightingProperties lighting{};
	lighting.m_lightDirections[0] = { 0.5f, 0.5f, 0.5f, 0.0f };
	lighting.m_lightDirections[1] = { -0.5f, -0.5f, -0.5f, 0.0f };
	lighting.m_lightColors[0] = glm::pi<float>() * glm::vec4{ 1.0f, 0.9f, 1.0f, 0.0f };
	lighting.m_lightColors[1] = glm::pi<float>() * glm::vec4{ 0.8f, 0.9f, 1.0f, 0.0f };
	lighting.m_skyColor = glm::vec4(0.03f, 0.03f, 0.03f, 0.0f);
	lighting.m_groundColor = lighting.m_skyColor;
	lighting.m_lightViewProjection = glm::mat4(1.0f);
	lighting.m_exposure = { 1.0f, 0.0f, 0.0f, 0.0f };
	lighting.m_settings = { 2, GLSL_TONEMAP_NONE, 0, 0 };
	return lighting;
}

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

		m_cameraController = std::make_unique<RenderSys::EditorCameraController>(60.0f, 0.1f, 1000.0f);
		auto cameraEntity = m_scene->AddCamera(m_cameraController->GetCamera());
		m_cameraController->SetCameraEntity(cameraEntity, m_scene->m_Registry);

		// The camera follows its entity's transform, so the starting pose is set there: above the grid's
		// near corner, looking diagonally down at its centre (frames up to a 64x64 grid).
		auto& cameraTransform = m_scene->m_Registry.get<RenderSys::TransformComponent>(cameraEntity);
		cameraTransform.SetTranslation(glm::vec3(-100.0f, 150.0f, -100.0f));
		cameraTransform.SetRotation(glm::vec3(glm::radians(23.0f), glm::radians(45.0f), 0.0f));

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

		constexpr int N = 32;
		constexpr float spacing = 12.0f; 
		// The Woman's Armature node scales by 0.01, so 5 keeps her at 0.05 per model unit, the size the grid is spaced for.
		constexpr float kModelScale = 5.0f;
		const auto gridPlacement = [&](int i) {
			const glm::vec3 position((i / N) * spacing, 0.0f, (i % N) * spacing);
			return glm::scale(glm::translate(glm::mat4(1.0f), position), glm::vec3(kModelScale));
		};

		// Two NxN grids at the same positions: one drawn through instancing (one draw per submesh), one through
		// copies (one draw per copy per submesh). The toggle in Settings picks which one is drawn.
		for (int i = 0; i < N * N; ++i)
			m_instanceRoots.push_back(m_scene->AddInstanceOfSubTree(i, gridPlacement(i), m_scene->m_rootNodeIndex, m_scene->m_instancedRootNodeIndex));
		m_instancedDraws = drawableEntities(); // the source mesh entities, one per mesh

		for (int i = 0; i < N * N; ++i)
			m_copyRoots.push_back(m_scene->AddCopyOfSubTree(i, gridPlacement(i), m_scene->m_rootNodeIndex, m_scene->m_instancedRootNodeIndex));
		for (auto entity : drawableEntities())
			if (std::find(m_instancedDraws.begin(), m_instancedDraws.end(), entity) == m_instancedDraws.end())
				m_copyDraws.push_back(entity); // one per copy per mesh
		animateDrawnGrid();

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
		m_renderer->CreatePipeline();
	}

	virtual void OnDetach() override
	{
		m_model.reset();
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
			m_animationTime += ts;
			m_scene->Update(ts);

			m_renderer->BeginFrame();
			m_renderer->BeginRenderPass();

			auto camera = m_cameraController->GetCamera();
			m_myUniformData.viewMatrix = camera->GetViewMatrix();
			m_myUniformData.projectionMatrix = camera->GetProjectionMatrix();
			m_myUniformData.cameraWorldPosition = camera->GetPosition();
			m_myUniformData.time = 0.0f;
			m_renderer->SetUniformBufferData(0, &m_myUniformData, 0);
			m_renderer->SetUniformBufferData(1, &m_lightingUniformData, 0);
			m_renderer->BindResources();

			const auto& draws = m_drawInstanced ? m_instancedDraws : m_copyDraws;
			m_drawCallCount = 0;
			for (auto entity : draws)
			{
				const auto& meshComponent = m_scene->m_Registry.get<RenderSys::MeshComponent>(entity);
				const auto& instanceTagComponent = m_scene->m_Registry.get<RenderSys::InstanceTagComponent>(entity);
				m_renderer->RenderMesh(meshComponent, instanceTagComponent.GetInstanceCount());
				m_drawCallCount += static_cast<uint32_t>(meshComponent.m_Mesh->subMeshes.size());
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
		const bool drewInstanced = m_drawInstanced;
		if (ImGui::RadioButton("Instances", m_drawInstanced))
			m_drawInstanced = true;
		ImGui::SameLine();
		if (ImGui::RadioButton("Copies", !m_drawInstanced))
			m_drawInstanced = false;
		if (m_drawInstanced != drewInstanced)
			animateDrawnGrid();
		ImGui::Text("Draw calls: %u", m_drawCallCount);
		static ImVec4 newClearColorImgui = ImVec4(0.45f, 0.55f, 0.60f, 1.00f);
		ImGui::ColorEdit3("Clear Color", (float*)&newClearColorImgui); 
		glm::vec4 newClearColor = {newClearColorImgui.x, newClearColorImgui.y, newClearColorImgui.z, newClearColorImgui.w};
		if (newClearColor != m_clearColor)
		{
			m_clearColor = newClearColor;
			m_renderer->SetClearColor(m_clearColor);
		}
		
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
	// Everyone in the drawn grid walks, each at a time of their own, and the hidden grid stands still. The time depends
	// only on the place in the grid, so both grids show the same picture.
	void animateDrawnGrid()
	{
		const auto& drawnRoots = m_drawInstanced ? m_instanceRoots : m_copyRoots;
		for (size_t i = 0; i < drawnRoots.size(); ++i)
		{
			RenderSys::AnimationPlayback playback;
			playback.m_time = m_animationTime + 0.37f * i; // PlayAnimation wraps it into the clip
			m_scene->PlayAnimation(drawnRoots[i], "Walking", playback);
		}
		for (auto root : m_drawInstanced ? m_copyRoots : m_instanceRoots)
			m_scene->SetAnimationSpeed(root, 0.0f);
	}

	// The entities the render loop draws: every mesh entity with an InstanceTagComponent
	std::vector<entt::entity> drawableEntities() const
	{
		std::vector<entt::entity> entities;
		auto view = m_scene->m_Registry.view<RenderSys::MeshComponent, 
											RenderSys::TransformComponent, 
											RenderSys::InstanceTagComponent>();
		for (auto entity : view)
			entities.push_back(entity);
		return entities;
	}

	bool loadScene()
	{
		m_scene = std::make_shared<RenderSys::Scene>();
		m_model = std::make_unique<RenderSys::Model>(*m_scene);
		if (!m_model->load(RESOURCE_DIR "/Models/Woman.gltf"))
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
	std::vector<entt::entity> m_instanceRoots;  // one per place in the grid, in order
	std::vector<entt::entity> m_copyRoots;
	float m_animationTime = 0.0f;               // seconds
	std::vector<entt::entity> m_instancedDraws; // source mesh entities, each drawing every instance of its mesh
	std::vector<entt::entity> m_copyDraws;      // copy entities, each drawing one copy
	bool m_drawInstanced = true;
	uint32_t m_drawCallCount = 0;

	MyUniforms m_myUniformData;
	LightingProperties m_lightingUniformData = GetLighting();
	std::unique_ptr<RenderSys::EditorCameraController> m_cameraController;
	std::shared_ptr<RenderSys::Scene> m_scene;
	std::unique_ptr<RenderSys::Model> m_model;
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