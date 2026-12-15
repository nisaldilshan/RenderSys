#include "Scene.h"
#include <RenderSys/Resource.h>
#include <RenderSys/Components/TagAndIDComponents.h>
#include <RenderSys/Components/MeshComponent.h>
#include <RenderSys/Components/TransformComponent.h>
#include <RenderSys/Components/LightComponents.h>
#include <RenderSys/Components/CameraComponents.h>
#include <RenderSys/Utils/threadpool.hpp>
#include <resources/Shaders/ShaderResource.h>
#include <algorithm>
#include <iostream>

namespace RenderSys
{

namespace
{
// Enough independent subtrees per worker that uneven subtree sizes still even out across the pool.
constexpr size_t SUBTREES_PER_WORKER = 4;

constexpr const char* INSTANCE_NAME_SUFFIX = "_instance";
constexpr const char* COPY_NAME_SUFFIX = "_copy";

std::string IndexedName(const std::string& baseName, const char* suffix, const uint32_t index)
{
	return baseName + suffix + std::to_string(index + 1);
}

std::shared_ptr<Resource> CreateInstanceResource(const std::shared_ptr<InstanceBuffer>& instanceBuffer)
{
	auto resource = std::make_shared<Resource>();
	resource->SetBuffer(Resource::BufferIndices::INSTANCE_BUFFER_INDEX, instanceBuffer->GetBuffer());
	resource->Init();
	return resource;
}

void BindInstanceResource(MeshComponent& meshComponent, const std::shared_ptr<Resource>& resource)
{
	std::fill(meshComponent.m_SubMeshResources.begin(), meshComponent.m_SubMeshResources.end(), resource);
}
}

Scene::Scene() 
	: m_Registry()
	, m_sceneGraph()
	, m_rootNodeIndex(m_sceneGraph.CreateRootNode(CreateEntity("RootNode"), "RootNode"))
	, m_instancedRootNodeIndex(m_sceneGraph.CreateRootNode(CreateEntity("InstancedRootNode"), "InstancedRootNode"))
	, m_threadPool(std::make_unique<vks::ThreadPool>())
{
	m_threadPool->setThreadCount(std::max(1u, std::thread::hardware_concurrency()));
	std::cout << "Scene created with root node index: " << m_rootNodeIndex << std::endl;
	std::cout << "Instanced root node index: " << m_instancedRootNodeIndex << std::endl;
}

Scene::~Scene() 
{
	DestroyAllEntities();
}

entt::entity Scene::CreateEntity(const std::string& name)
{
	return CreateEntityWithUUID(UUID(), name);
}

entt::entity Scene::CreateEntityWithUUID(UUID uuid, const std::string& name)
{
	entt::entity entity{m_Registry.create()};
	m_Registry.emplace<IDComponent>(entity, uuid);
	m_Registry.emplace<TransformComponent>(entity);
	auto& tag = m_Registry.emplace<TagComponent>(entity);
	tag.Tag = name.empty() ? "Entity" : name;
	return entity;
}

void Scene::DestroyEntity(entt::entity entity)
{
	//std::cout << "Destroying Entity [ID: " << int(entity) << "]" << std::endl;
	m_Registry.destroy(entity);
}

void Scene::DestroyAllEntities()
{
	auto allEntities = m_Registry.view<entt::entity>(); // Create a view of all entities
	std::cout << "Destroying all entities." << std::endl;
	for (auto entity : allEntities) {
		DestroyEntity(entity);
	}
	m_copyInstanceGroups.clear();
}

void Scene::Update()
{
	// Update the transform cache for the root node
	UpdateTransformCacheParallel(m_instancedRootNodeIndex);

	// Change callbacks mutate objects outside the transform (e.g. the camera), so they run here, never on the workers.
	auto transformView = m_Registry.view<TransformComponent>();
	for (auto entity : transformView)
	{
		transformView.get<TransformComponent>(entity).FlushChangeNotification();
	}

	// Upload each instance buffer once per frame, after every transform that writes into it is final.
	// Copies share buffers, but Update() only writes while the buffer is dirty, so each one is uploaded once.
	auto instanceView = m_Registry.view<InstanceTagComponent>();
	for (auto entity : instanceView)
	{
		instanceView.get<InstanceTagComponent>(entity).GetInstanceBuffer()->Update();
	}
}

void Scene::UpdateTransformCacheParallel(uint32_t const rootNodeIndex)
{
	struct PendingSubtree
	{
		uint32_t nodeIndex;
		glm::mat4 parentMat4;
		bool parentDirtyFlag;
	};

	const size_t workerCount = m_threadPool->threads.size();
	const size_t targetSubtrees = workerCount * SUBTREES_PER_WORKER;

	// Walk breadth-first on this thread until the frontier holds enough subtrees to share out. Every frontier
	// node's parent is already final, so the subtrees are independent of each other. Small scenes finish here.
	std::vector<PendingSubtree> frontier{{rootNodeIndex, glm::mat4(1.0f), false}};
	while (!frontier.empty() && frontier.size() < targetSubtrees)
	{
		std::vector<PendingSubtree> nextLevel;
		for (const auto& pending : frontier)
		{
			const auto& node = m_sceneGraph.GetNodeUnsynchronized(pending.nodeIndex);
			bool dirtyFlag = pending.parentDirtyFlag;
			const glm::mat4& mat4Global = UpdateNodeTransform(node.GetGameObject(), pending.parentMat4, dirtyFlag);
			for (uint32_t index = 0; index < node.Children(); index++)
			{
				nextLevel.push_back({node.GetChild(index), mat4Global, dirtyFlag});
			}
		}
		frontier = std::move(nextLevel);
	}

	if (frontier.empty())
	{
		return;
	}

	// Neighbouring siblings tend to be similar in size (e.g. copies of one model), so interleave them across workers.
	for (size_t worker = 0; worker < workerCount; worker++)
	{
		m_threadPool->threads[worker]->addJob([this, &frontier, worker, workerCount]()
		{
			for (size_t index = worker; index < frontier.size(); index += workerCount)
			{
				const auto& pending = frontier[index];
				UpdateTransformCache(pending.nodeIndex, pending.parentMat4, pending.parentDirtyFlag);
			}
		});
	}
	m_threadPool->wait();
}

// Thread-safe for disjoint subtrees: the scene graph and registry are only read, and each node writes only its own
// transform (plus its own slot in a shared instance buffer). Transform change callbacks are deferred to Scene::Update.
void Scene::UpdateTransformCache(uint32_t const nodeIndex, glm::mat4 const &parentMat4, bool parentDirtyFlag)
{
	const auto& node = m_sceneGraph.GetNodeUnsynchronized(nodeIndex);
	bool dirtyFlag = parentDirtyFlag;
	const glm::mat4& mat4Global = UpdateNodeTransform(node.GetGameObject(), parentMat4, dirtyFlag);
	for (uint32_t index = 0; index < node.Children(); index++)
	{
		UpdateTransformCache(node.GetChild(index), mat4Global, dirtyFlag);
	}
}

// dirtyFlag carries the parent's state in and this node's state out, for its children to inherit.
const glm::mat4& Scene::UpdateNodeTransform(entt::entity const gameObject, glm::mat4 const &parentMat4, bool& dirtyFlag)
{
	// registry.get on an existing storage is a lookup only, so concurrent calls are safe.
	auto& transform = m_Registry.get<TransformComponent>(gameObject);
	dirtyFlag = transform.GetDirtyFlag() || dirtyFlag;

	if (dirtyFlag)
	{
		transform.SetMat4Global(parentMat4);
	}

	return transform.GetMat4Global();
}

SceneGraph::TreeNode &Scene::GetSceneGraphTreeNode(uint32_t nodeIndex)
{
    return m_sceneGraph.GetNode(nodeIndex);
}

void Scene::printNodeGraph() const
{
	std::cout << "---- Scene begin ----\n";
    m_sceneGraph.TraverseLog(m_rootNodeIndex);
	std::cout << " -- Scene end --" << std::endl;
}

entt::entity Scene::AddInstanceOfSubTree(const uint32_t instanceIndex, const glm::mat4& placement, const uint32_t subTreeNodeIndex, uint32_t parent)
{
	return AddSubTree(instanceIndex, placement, subTreeNodeIndex, parent, INSTANCE_NAME_SUFFIX, &Scene::AddMeshInstanceOfEntity);
}

entt::entity Scene::AddCopyOfSubTree(const uint32_t copyIndex, const glm::mat4& placement, const uint32_t subTreeNodeIndex, uint32_t parent)
{
	return AddSubTree(copyIndex, placement, subTreeNodeIndex, parent, COPY_NAME_SUFFIX, &Scene::AddCopyOfEntity);
}

// The instance is one root entity holding the placement, with one slot entity per mesh of the subtree directly under
// it. A slot's local transform is its mesh node's matrix relative to the subtree root, so the source hierarchy is
// flattened: an instance costs one entity plus one per mesh, however deep the model is.
entt::entity Scene::AddSubTree(const uint32_t index, const glm::mat4& placement, const uint32_t subTreeNodeIndex, uint32_t parent, const char* nameSuffix, AddMeshEntityFn addMeshEntity)
{
	const auto name = IndexedName(m_sceneGraph.GetNode(subTreeNodeIndex).GetName(), nameSuffix, index);
	auto instanceRoot = CreateEntity(name);
	const uint32_t instanceRootNodeIndex = m_sceneGraph.CreateNode(parent, instanceRoot, name);
	m_Registry.get<TransformComponent>(instanceRoot).SetMat4Local(placement);

	AddMeshesOfSubTree(index, subTreeNodeIndex, glm::mat4(1.0f), instanceRootNodeIndex, addMeshEntity);
	return instanceRoot;
}

// Walks the source subtree, accumulating each node's local transform (the subtree root's included), and hands every
// mesh node to addMeshEntity with its accumulated matrix. Children of mesh nodes are walked too.
void Scene::AddMeshesOfSubTree(const uint32_t index, const uint32_t sourceNodeIndex, const glm::mat4& parentModelMatrix, const uint32_t instanceRootNodeIndex, AddMeshEntityFn addMeshEntity)
{
	auto sourceEntity = m_sceneGraph.GetNode(sourceNodeIndex).GetGameObject();
	assert(sourceEntity != entt::null);
	const glm::mat4 modelMatrix = parentModelMatrix * m_Registry.get<TransformComponent>(sourceEntity).GetMat4Local();
	if (m_Registry.all_of<MeshComponent>(sourceEntity))
	{
		(this->*addMeshEntity)(index, sourceEntity, modelMatrix, instanceRootNodeIndex);
	}

	// Copied: adding slot nodes can reallocate the scene graph's node storage.
	const std::vector<uint32_t> children = m_sceneGraph.GetNode(sourceNodeIndex).GetChildren();
	for (auto childNodeIndex : children)
	{
		AddMeshesOfSubTree(index, childNodeIndex, modelMatrix, instanceRootNodeIndex, addMeshEntity);
	}
}

entt::entity Scene::CreateInstanceSlotEntity(const std::string& name, const uint32_t parentNodeIndex, const std::shared_ptr<InstanceBuffer>& instanceBuffer, const uint32_t slot, const glm::mat4& modelMatrix)
{
	auto entity = CreateEntity(name);
	m_sceneGraph.CreateNode(parentNodeIndex, entity, name);

	RenderSys::TransformComponent& transform{m_Registry.get<RenderSys::TransformComponent>(entity)};
	transform.SetInstance(instanceBuffer, slot);
	transform.SetMat4Local(modelMatrix);
	transform.UpdateMat4Global();
	return entity;
}

void Scene::AddMeshInstanceOfEntity(const uint32_t instanceIndex, entt::entity& entity, const glm::mat4& modelMatrix, const uint32_t parentNodeIndex)
{
	auto& meshComponent = m_Registry.get<MeshComponent>(entity);
	auto* instanceTag = m_Registry.try_get<InstanceTagComponent>(entity);
	if (!instanceTag)
	{
		instanceTag = &m_Registry.emplace<InstanceTagComponent>(entity, std::make_shared<InstanceBuffer>());
		BindInstanceResource(meshComponent, CreateInstanceResource(instanceTag->GetInstanceBuffer()));
	}

	// Make room for this instance. If the buffer grew, point the mesh's resource at the new GPU buffer.
	const auto instanceBuffer = instanceTag->GetInstanceBuffer();
	const auto bufferBefore = instanceBuffer->GetBuffer();
	if (!instanceBuffer->Reserve(instanceTag->GetInstanceCount() + 1))
		return; // over the device limit; Reserve has logged it
	if (instanceBuffer->GetBuffer() != bufferBefore && !meshComponent.m_SubMeshResources.empty())
	{
		// BindInstanceResource gave every submesh the same resource, so one update covers all of them
		auto& resource = meshComponent.m_SubMeshResources.front();
		resource->SetBuffer(Resource::INSTANCE_BUFFER_INDEX, instanceBuffer->GetBuffer()); // releases the old buffer
		resource->Init(); // updates the existing descriptor set; Reserve has waited for the GPU
	}

	// The instance entity only owns a transform slot: the source entity draws every instance. It gets no MeshComponent,
	// which would have no resources, so a render view without InstanceTagComponent cannot pick it up.
	const auto name = IndexedName(meshComponent.m_Name, INSTANCE_NAME_SUFFIX, instanceIndex);
	auto instanceEntity = CreateInstanceSlotEntity(name, parentNodeIndex, instanceTag->GetInstanceBuffer(), instanceIndex, modelMatrix);
	instanceTag->AddInstance(instanceEntity);
	instanceTag->GetInstanceBuffer()->Update();
}

void Scene::AddCopyOfEntity(const uint32_t copyIndex, entt::entity &entity, const glm::mat4& modelMatrix, const uint32_t parentNodeIndex)
{
	auto& meshComponent = m_Registry.get<MeshComponent>(entity);

	// Take the next free slot in this source's shared instance buffers, starting a new block when the last is full.
	auto& copyGroup = m_copyInstanceGroups[entity];
	const uint32_t slot = copyGroup.m_copyCount % MAX_INSTANCE;
	if (slot == 0)
	{
		auto instanceBuffer = std::make_shared<InstanceBuffer>();
		copyGroup.m_blocks.push_back({instanceBuffer, CreateInstanceResource(instanceBuffer)});
	}
	copyGroup.m_copyCount++;
	const auto& block = copyGroup.m_blocks.back();

	// The buffer is uploaded by Scene::Update once all transforms writing into it are final.
	const auto name = IndexedName(meshComponent.m_Name, COPY_NAME_SUFFIX, copyIndex);
	auto copy = CreateInstanceSlotEntity(name, parentNodeIndex, block.m_instanceBuffer, slot, modelMatrix);

	// Share the immutable mesh asset; per-entity resource bindings live on the component.
	// Each copy is still drawn on its own, reading only its slot of the shared buffer.
	auto& meshComponentCopy = m_Registry.emplace<MeshComponent>(copy, meshComponent.m_Name, meshComponent.m_Mesh);
	BindInstanceResource(meshComponentCopy, block.m_resource);
	meshComponentCopy.m_FirstInstance = slot;

	InstanceTagComponent& instanceTag{m_Registry.emplace<InstanceTagComponent>(copy, block.m_instanceBuffer)};
	instanceTag.AddInstance(copy);
}

void Scene::AddDirectionalLight(const glm::vec3 &direction, const glm::vec3 &position, const glm::vec3 &color)
{
	static uint32_t lightIndex = 0;
	const auto name = "DirectionalLight" + std::to_string(lightIndex++);
	auto lightEntity = CreateEntity(name);
	m_Registry.emplace<DirectionalLightComponent>(lightEntity);
	m_sceneGraph.CreateNode(m_instancedRootNodeIndex, lightEntity, name);

	auto& dirLightComp = m_Registry.get<DirectionalLightComponent>(lightEntity);
	dirLightComp.m_Color = color;

	auto& transformComp = m_Registry.get<TransformComponent>(lightEntity);
	transformComp.SetRotation(direction);
	transformComp.SetTranslation(position);
}

entt::entity Scene::AddCamera(std::shared_ptr<RenderSys::ICamera> camera)
{
	static uint32_t cameraIndex = 0;
	const auto name = "Camera" + std::to_string(cameraIndex++);
	auto cameraEntity = CreateEntity(name);
	m_Registry.emplace<PerspectiveCameraComponent>(cameraEntity, m_Registry.get<TransformComponent>(cameraEntity));
	m_sceneGraph.CreateNode(m_instancedRootNodeIndex, cameraEntity, name);

	auto& cameraComp = m_Registry.get<PerspectiveCameraComponent>(cameraEntity);
	auto perspect = std::dynamic_pointer_cast<PerspectiveCamera>(camera);
	if (!perspect)
	{
		std::cerr << "Error: Camera is not a PerspectiveCamera!" << std::endl;
		assert(false);
		return cameraEntity;
	}
	cameraComp.m_Camera = perspect;
	return cameraEntity;
}

} // namespace Hazel