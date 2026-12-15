// Several instances of one articulated robot arm, each posed on its own. All arms share one instanced draw per mesh,
// yet Scene::SetInstancePartTransform turns the joints of each arm at its own pace. Any part of any arm can also be
// selected in the Scene Hierarchy window and moved in the Properties window.
#include <array>
#include <cmath>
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
#include <RenderSys/Components/InstancePartsComponent.h>
#include <RenderSys/Scene/Scene.h>
#include <RenderSys/Scene/SceneHierarchyPanel.h>
#include <resources/Shaders/ShaderLighting.h>
#include <glm/gtc/constants.hpp>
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

namespace
{
// How the joints of one arm move in a cycle of 1 / cyclesPerSecond seconds: the turret sweeps up to turretDegrees to
// either side, the arm reaches forward twice and closes its gripper each time, and the wrist makes wristTurns full
// turns (the other way when negative). An arm whose cyclesPerSecond is zero is never posed, so it keeps the model's
// own pose to compare with.
struct ArmMotion
{
	float cyclesPerSecond;
	float phase;      // where in its cycle the arm starts, from 0 to 1
	float turretDegrees;
	float wristTurns; // whole turns, so the wrist doesn't jump when the cycle starts over
};
constexpr std::array<ArmMotion, 5> kArmMotions = {{
	{0.0f, 0.0f, 0.0f, 0.0f},
	{0.10f, 0.0f, 30.0f, 0.0f},
	{0.15f, 0.25f, 60.0f, 1.0f},
	{0.20f, 0.5f, 90.0f, -1.0f},
	{0.25f, 0.75f, 120.0f, 2.0f},
}};
constexpr float kArmSpacing = 2.5f; // the animated arms reach about 1.4 from their base

// The parts the animation drives, by their node names in RobotArm.gltf. Each node's origin is on its joint axis.
enum ArmPart
{
	TURRET,       // turns about y
	UPPER_ARM,    // turns about x, at the shoulder
	FOREARM,      // turns about x, at the elbow
	WRIST,        // turns about y, along the forearm
	FINGER_LEFT,  // slides along x
	FINGER_RIGHT,
	ARM_PART_COUNT
};
constexpr std::array<const char*, ARM_PART_COUNT> kArmPartNames = {
	"Turret", "UpperArm", "Forearm", "Wrist", "FingerLeft", "FingerRight"};
constexpr glm::vec3 kTurretAxis = {0.0f, 1.0f, 0.0f};
constexpr glm::vec3 kPitchAxis = {1.0f, 0.0f, 0.0f}; // positive angles lean the arm forward, towards +z
constexpr float kFingerTravel = 0.025f;             // each finger, from the model's pose to fully open or closed

void SetShader(RenderSys::Renderer3D& renderer, const char* name, const char* fileName, RenderSys::ShaderStage stage)
{
	const std::string shaderDir = std::string(RESOURCE_DIR) + "/Shaders";
	std::ifstream file(shaderDir + "/" + fileName, std::ios::binary);
	if (!file.is_open())
	{
		std::cerr << "Unable to open shader " << fileName << std::endl;
		assert(false);
	}
	const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	RenderSys::Shader shader(name, content);
	shader.type = RenderSys::ShaderType::SPIRV;
	shader.stage = stage;
	shader.SetIncludeDirectory(shaderDir);
	renderer.SetShader(shader);
}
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

		assert(Walnut::RenderingBackend::GetBackend() == Walnut::RenderingBackend::BACKEND::Vulkan);
		SetShader(*m_renderer, "Vertex", "instanced-vertex.glsl", RenderSys::ShaderStage::Vertex);
		SetShader(*m_renderer, "Fragment", "pbr-fragment.glsl", RenderSys::ShaderStage::Fragment);

		// glTF is right-handed: a left-handed camera shows it mirrored
		m_cameraController = std::make_unique<RenderSys::EditorCameraController>(45.0f, 0.05f, 500.0f, RenderSys::Handedness::Right);
		auto cameraEntity = m_scene->AddCamera(m_cameraController->GetCamera());
		m_cameraController->SetCameraEntity(cameraEntity, m_scene->m_Registry);

		// Above the arms, to the front right of the row. The camera looks along R(pitch, yaw) * +z, which is
		// (cos(pitch) sin(yaw), -sin(pitch), cos(pitch) cos(yaw)).
		const glm::vec3 cameraPosition = {2.0f, 5.0f, 16.0f};
		const glm::vec3 viewDirection = glm::normalize(glm::vec3(0.5f, 1.0f, 0.0f) - cameraPosition);
		auto& cameraTransform = m_scene->m_Registry.get<RenderSys::TransformComponent>(cameraEntity);
		cameraTransform.SetTranslation(cameraPosition);
		cameraTransform.SetRotation(glm::vec3(std::asin(-viewDirection.y), std::atan2(viewDirection.x, viewDirection.z), 0.0f));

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
		}

		addArms();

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
			if (m_animate)
			{
				m_animationTime += ts * m_animationSpeed;
				poseArms();
			}
			m_scene->Update(); // recomputes the slots of the arms whose parts moved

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

			// The source mesh entities: each primitive draws its mesh for every arm at once
			auto view = m_scene->m_Registry.view<RenderSys::MeshComponent,
												RenderSys::TransformComponent,
												RenderSys::InstanceTagComponent>();
			m_drawCallCount = 0;
			for (auto entity : view)
			{
				const auto& meshComponent = view.get<RenderSys::MeshComponent>(entity);
				const uint32_t instanceCount = view.get<RenderSys::InstanceTagComponent>(entity).GetInstanceCount();
				m_renderer->RenderMesh(meshComponent, instanceCount);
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
		ImGui::Text("Arms: %zu, instanced draw calls: %u", m_arms.size(), m_drawCallCount);
		ImGui::SetItemTooltip("Each draw call draws one mesh of the arm for every arm at once, so the count stays the "
		                      "same however many arms there are and however they are posed");

		ImGui::SeparatorText("Parts");
		ImGui::TextWrapped("Arm 1 keeps the model's pose. The others turn the turret, shoulder, elbow and wrist and "
		                   "work the gripper, each at its own pace.");
		ImGui::TextWrapped("To move a part of one arm, open the arm in Scene Hierarchy, select the part and change its "
		                   "transform in Properties. The parts after it follow. Pause to move the parts the animation "
		                   "drives.");
		ImGui::Checkbox("Animate", &m_animate);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
		ImGui::SliderFloat("Speed", &m_animationSpeed, 0.0f, 2.0f, "%.2fx");
		if (ImGui::Button("Reset all parts"))
			resetArmPoses();

		ImGui::Separator();
		static ImVec4 newClearColorImgui = ImVec4(0.45f, 0.55f, 0.60f, 1.00f);
		ImGui::ColorEdit3("Clear Color", (float*)&newClearColorImgui);
		glm::vec4 newClearColor = {newClearColorImgui.x, newClearColorImgui.y, newClearColorImgui.z, newClearColorImgui.w};
		if (newClearColor != m_clearColor)
		{
			m_clearColor = newClearColor;
			m_renderer->SetClearColor(m_clearColor);
		}
		if (ImGui::CollapsingHeader("Lighting"))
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
	// One placed arm: its instance root, the parts the animation drives, and their transforms in the model
	struct Arm
	{
		entt::entity m_root = entt::null;
		std::array<uint32_t, ARM_PART_COUNT> m_parts;
		std::array<glm::mat4, ARM_PART_COUNT> m_modelLocals;
	};

	bool loadScene()
	{
		m_scene = std::make_shared<RenderSys::Scene>();
		m_model = std::make_unique<RenderSys::Model>(*m_scene);
		if (!m_model->load(RESOURCE_DIR "/Models/RobotArm/RobotArm.gltf"))
		{
			std::cout << "Error loading GLTF model!" << std::endl;
			return false;
		}

		m_scene->printNodeGraph();
		m_sceneHierarchyPanel = std::make_unique<RenderSys::SceneHierarchyPanel>(m_scene);
		return true;
	}

	// One instance of the arm per entry of kArmMotions, side by side along x
	void addArms()
	{
		const uint32_t armNode = m_scene->GetSceneGraphTreeNode(m_scene->m_rootNodeIndex).GetChildren().at(0);
		for (uint32_t i = 0; i < kArmMotions.size(); i++)
		{
			const float x = (float(i) - 0.5f * float(kArmMotions.size() - 1)) * kArmSpacing;
			Arm arm;
			arm.m_root = m_scene->AddInstanceOfSubTree(i, glm::translate(glm::mat4(1.0f), glm::vec3(x, 0.0f, 0.0f)),
			                                           armNode, m_scene->m_instancedRootNodeIndex);
			m_scene->m_Registry.get<RenderSys::TagComponent>(arm.m_root).Tag = "Arm " + std::to_string(i + 1);

			// All arms are instances of the same model, so they have the same parts
			for (int part = 0; part < ARM_PART_COUNT; part++)
			{
				arm.m_parts[part] = m_scene->FindInstancePart(arm.m_root, kArmPartNames[part]);
				assert(arm.m_parts[part] != RenderSys::SceneGraph::NODE_INVALID);
				arm.m_modelLocals[part] = m_scene->GetInstancePartTransform(arm.m_root, arm.m_parts[part]).value();
			}
			m_arms.push_back(arm);
		}
	}

	// Poses the driven parts of every arm for m_animationTime, each arm at the pace of its kArmMotions entry
	void poseArms()
	{
		for (size_t i = 0; i < m_arms.size(); i++)
		{
			const ArmMotion& motion = kArmMotions[i];
			if (motion.cyclesPerSecond == 0.0f)
				continue;

			const Arm& arm = m_arms[i];
			const float cycle = std::fmod(motion.cyclesPerSecond * m_animationTime + motion.phase, 1.0f);
			const float angle = glm::two_pi<float>() * cycle;
			const float reach = 0.5f - 0.5f * std::cos(2.0f * angle); // 0 drawn in, 1 reaching forward
			const float turret = glm::radians(motion.turretDegrees) * std::sin(angle);
			const float shoulder = glm::radians(15.0f + 35.0f * reach);
			const float elbow = glm::radians(60.0f + 40.0f * reach);
			const float wrist = glm::two_pi<float>() * motion.wristTurns * cycle;
			const float fingerOffset = kFingerTravel * (1.0f - 2.0f * reach); // open when drawn in, closed reaching

			const auto rotated = [&](ArmPart part, float radians, const glm::vec3& axis) {
				return arm.m_modelLocals[part] * glm::rotate(glm::mat4(1.0f), radians, axis);
			};
			const auto slid = [&](ArmPart part, float distance) {
				return glm::translate(arm.m_modelLocals[part], glm::vec3(distance, 0.0f, 0.0f));
			};
			m_scene->SetInstancePartTransform(arm.m_root, arm.m_parts[TURRET], rotated(TURRET, turret, kTurretAxis));
			m_scene->SetInstancePartTransform(arm.m_root, arm.m_parts[UPPER_ARM], rotated(UPPER_ARM, shoulder, kPitchAxis));
			m_scene->SetInstancePartTransform(arm.m_root, arm.m_parts[FOREARM], rotated(FOREARM, elbow, kPitchAxis));
			m_scene->SetInstancePartTransform(arm.m_root, arm.m_parts[WRIST], rotated(WRIST, wrist, kTurretAxis));
			m_scene->SetInstancePartTransform(arm.m_root, arm.m_parts[FINGER_LEFT], slid(FINGER_LEFT, -fingerOffset));
			m_scene->SetInstancePartTransform(arm.m_root, arm.m_parts[FINGER_RIGHT], slid(FINGER_RIGHT, fingerOffset));
		}
	}

	// Every part of every arm back to the model's pose, those posed in Properties included
	void resetArmPoses()
	{
		m_animationTime = 0.0f;
		for (const Arm& arm : m_arms)
		{
			// Copied: each reset removes an entry
			const auto partTransforms = m_scene->m_Registry.get<RenderSys::InstancePartsComponent>(arm.m_root).m_partTransforms;
			for (const auto& part : partTransforms)
				m_scene->ResetInstancePartTransform(arm.m_root, part.m_sourceNodeIndex);
		}
	}

    std::unique_ptr<RenderSys::Renderer3D> m_renderer;
	GpuTimingPanel m_gpuTimingPanel;
    uint32_t m_viewportWidth = 0;
    uint32_t m_viewportHeight = 0;
    float m_lastRenderTime = 0.0f;
	glm::vec4 m_clearColor = glm::vec4(0.45f, 0.55f, 0.60f, 1.00f);
	uint32_t m_drawCallCount = 0;

	std::vector<Arm> m_arms;
	bool m_animate = true;
	float m_animationSpeed = 1.0f;
	float m_animationTime = 0.0f; // seconds of animation, scaled by m_animationSpeed

	MyUniforms m_myUniformData;
	SunSkyRig m_lightRig;
	LightingProperties m_lightingUniformData;
	std::unique_ptr<RenderSys::EditorCameraController> m_cameraController;
	std::shared_ptr<RenderSys::Scene> m_scene;
	std::unique_ptr<RenderSys::Model> m_model;
	std::unique_ptr<RenderSys::SceneHierarchyPanel> m_sceneHierarchyPanel;
};

Walnut::Application* Walnut::CreateApplication(int argc, char** argv)
{
	Walnut::ApplicationSpecification spec;
	spec.Name = "Instance Parts Example";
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
