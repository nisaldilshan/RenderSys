#pragma once

#include <entt/entt.hpp>
#include <glm/glm.hpp>
#include <memory>
#include <unordered_map>
#include <vector>
#include <RenderSys/Scene/SceneGraph.h>
#include <RenderSys/Scene/UUID.h>

namespace vks
{
class ThreadPool;
}

namespace RenderSys 
{

class ICamera;
class InstanceBuffer;
class Resource;

class Scene
{
public:
	Scene();
	~Scene();
	Scene(Scene const& other) = delete;
	Scene& operator=(Scene const& other) = delete;
	Scene(Scene&& other) noexcept = delete;
	Scene& operator=(Scene&& other) noexcept = delete;

	entt::entity CreateEntity(const std::string& name);
	entt::entity CreateEntityWithUUID(UUID uuid, const std::string& name);
	void DestroyEntity(entt::entity entity);
	void DestroyAllEntities();
	void Update();

	SceneGraph::TreeNode& GetSceneGraphTreeNode(uint32_t nodeIndex);
	void printNodeGraph() const;
	// Both add one placed instance of the model under subTreeNodeIndex and return its root entity, a child of parent.
	// Each mesh of the model is drawn at placement * (the source transforms from subTreeNodeIndex down to its node),
	// so moving the returned entity moves the whole instance. parent must be under m_instancedRootNodeIndex.
	entt::entity AddInstanceOfSubTree(const uint32_t instanceIndex, const glm::mat4& placement, const uint32_t subTreeNodeIndex, uint32_t parent);
	entt::entity AddCopyOfSubTree(const uint32_t copyIndex, const glm::mat4& placement, const uint32_t subTreeNodeIndex, uint32_t parent);

	void AddDirectionalLight(const glm::vec3 &direction, const glm::vec3 &position, const glm::vec3 &color);
	entt::entity AddCamera(std::shared_ptr<RenderSys::ICamera> camera);

	entt::registry m_Registry;
	SceneGraph m_sceneGraph;
	uint32_t m_rootNodeIndex = 0;
	uint32_t m_instancedRootNodeIndex = 1;

private:
	using AddMeshEntityFn = void (Scene::*)(const uint32_t, entt::entity&, const glm::mat4&, const uint32_t);
	entt::entity AddSubTree(const uint32_t index, const glm::mat4& placement, const uint32_t subTreeNodeIndex, uint32_t parent, const char* nameSuffix, AddMeshEntityFn addMeshEntity);
	void AddMeshesOfSubTree(const uint32_t index, const uint32_t sourceNodeIndex, const glm::mat4& parentModelMatrix, const uint32_t instanceRootNodeIndex, AddMeshEntityFn addMeshEntity);
	entt::entity CreateInstanceSlotEntity(const std::string& name, const uint32_t parentNodeIndex, const std::shared_ptr<InstanceBuffer>& instanceBuffer, const uint32_t slot, const glm::mat4& modelMatrix);
	void AddMeshInstanceOfEntity(const uint32_t instanceIndex, entt::entity& entity, const glm::mat4& modelMatrix, const uint32_t parentNodeIndex);
	void AddCopyOfEntity(const uint32_t copyIndex, entt::entity& entity, const glm::mat4& modelMatrix, const uint32_t parentNodeIndex);
	void UpdateTransformCacheParallel(uint32_t const rootNodeIndex);
	void UpdateTransformCache(uint32_t const nodeIndex, glm::mat4 const& parentMat4, bool parentDirtyFlag);
	const glm::mat4& UpdateNodeTransform(entt::entity const gameObject, glm::mat4 const& parentMat4, bool& dirtyFlag);

	// Copies of one source entity fill shared instance buffers slot by slot, one buffer (and one resource
	// descriptor set) per MAX_INSTANCE copies, instead of one per copy.
	struct CopyInstanceBlock
	{
		std::shared_ptr<InstanceBuffer> m_instanceBuffer;
		std::shared_ptr<Resource> m_resource;
	};
	struct CopyInstanceGroup
	{
		std::vector<CopyInstanceBlock> m_blocks;
		uint32_t m_copyCount = 0;
	};
	std::unordered_map<entt::entity, CopyInstanceGroup> m_copyInstanceGroups;

	std::unique_ptr<vks::ThreadPool> m_threadPool;
};

} // namespace RenderSys