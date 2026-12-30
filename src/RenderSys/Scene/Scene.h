#pragma once

#include <entt/entt.hpp>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include <RenderSys/Scene/SceneGraph.h>
#include <RenderSys/Scene/UUID.h>
#include <RenderSys/Components/AnimationComponents.h>

namespace vks
{
class ThreadPool;
}

namespace RenderSys 
{

class ICamera;
class InstanceBuffer;
class InstancePartsComponent;
class JointMatrixBuffer;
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
	// deltaTime is the time since the last Update() in seconds, which the animations advance by
	void Update(float deltaTime = 0.0f);

	SceneGraph::TreeNode& GetSceneGraphTreeNode(uint32_t nodeIndex);
	void printNodeGraph() const;
	// Both add one placed instance of the model under subTreeNodeIndex and return its root entity, a child of parent.
	// Each mesh of the model is drawn at placement * (the source transforms from subTreeNodeIndex down to its node),
	// so moving the returned entity moves the whole instance. parent must be under m_instancedRootNodeIndex.
	entt::entity AddInstanceOfSubTree(const uint32_t instanceIndex, const glm::mat4& placement, const uint32_t subTreeNodeIndex, uint32_t parent);
	entt::entity AddCopyOfSubTree(const uint32_t copyIndex, const glm::mat4& placement, const uint32_t subTreeNodeIndex, uint32_t parent);

	// Parts of an instance: the nodes of the subtree it was made from, posed per instance. instanceRoot is an entity
	// returned by AddInstanceOfSubTree or AddCopyOfSubTree, and sourceNodeIndex the scene graph index of a node of its
	// source subtree, the subtree root included. Every instance of a subtree has the same parts, so an index found
	// for one instance works for all of them.

	// The first node of the source subtree, depth first, whose name in the model file ("Lifter") or in the scene graph
	// ("Lifter_5") is name. SceneGraph::NODE_INVALID if there is none or instanceRoot is not an instance root.
	uint32_t FindInstancePart(entt::entity instanceRoot, const std::string& name);
	// Replaces the node's local transform (relative to its parent node) for this instance only. The meshes of the node
	// and of every node below it follow. The instance's other meshes, other instances and copies, and the source stay
	// put. The slots are recomputed in the next Update(), once per instance however many of its parts changed.
	// Returns false, and changes nothing, if instanceRoot is not an instance root or the node is not one of its parts.
	bool SetInstancePartTransform(entt::entity instanceRoot, uint32_t sourceNodeIndex, const glm::mat4& local);
	// Gives the node back the local transform it has in the source. Returns false like SetInstancePartTransform.
	bool ResetInstancePartTransform(entt::entity instanceRoot, uint32_t sourceNodeIndex);
	// Gives every part of the instance back the local transform it has in the source. Returns false if instanceRoot is
	// not an instance root.
	bool ResetInstancePartTransforms(entt::entity instanceRoot);
	// The node's local transform in this instance: the one SetInstancePartTransform gave it, else the source node's.
	// Empty if instanceRoot is not an instance root or the node is not one of its parts.
	std::optional<glm::mat4> GetInstancePartTransform(entt::entity instanceRoot, uint32_t sourceNodeIndex);

	// Skeletal animation. Every instance and copy of a subtree with skinned meshes has a pose of its own, which moves
	// only its skinned meshes: a mesh that hangs off a joint without a skin stays where the model file puts it, and a
	// part transform of a joint does not move the skin.

	// The clips the instance can play, by their names in the model file, in the file's order. Empty if it has none or
	// instanceRoot is not an instance root.
	std::vector<std::string> GetAnimationNames(entt::entity instanceRoot) const;
	// Plays the clip from playback.m_time on, in place of the one that was playing. Until the first call, the instance
	// has the rest pose of the model file. If the subtree holds several models with skins, each one that has a clip of
	// this name plays it. Returns false, and changes nothing, if none has or instanceRoot is not an instance root.
	bool PlayAnimation(entt::entity instanceRoot, const std::string& clipName, const AnimationPlayback& playback = {});
	// Changes the speed of the clip that is playing, 0 to pause it. Returns false if none is.
	bool SetAnimationSpeed(entt::entity instanceRoot, float speed);

	void AddDirectionalLight(const glm::vec3 &direction, const glm::vec3 &position, const glm::vec3 &color);
	entt::entity AddCamera(std::shared_ptr<RenderSys::ICamera> camera);

	entt::registry m_Registry;
	SceneGraph m_sceneGraph;
	uint32_t m_rootNodeIndex = 0;
	uint32_t m_instancedRootNodeIndex = 1;

private:
	// Each returns the slot entity it made for the mesh of entity, or entt::null if it could not make one
	using AddMeshEntityFn = entt::entity (Scene::*)(const uint32_t, entt::entity, const glm::mat4&, const uint32_t);
	entt::entity AddSubTree(const uint32_t index, const glm::mat4& placement, const uint32_t subTreeNodeIndex, uint32_t parent, const char* nameSuffix, AddMeshEntityFn addMeshEntity);
	entt::entity CreateInstanceSlotEntity(const std::string& name, const uint32_t parentNodeIndex, const std::shared_ptr<InstanceBuffer>& instanceBuffer, const uint32_t slot, const glm::mat4& modelMatrix);
	entt::entity AddMeshInstanceOfEntity(const uint32_t instanceIndex, entt::entity entity, const glm::mat4& modelMatrix, const uint32_t parentNodeIndex);
	entt::entity AddCopyOfEntity(const uint32_t copyIndex, entt::entity entity, const glm::mat4& modelMatrix, const uint32_t parentNodeIndex);
	InstancePartsComponent* GetInstanceParts(entt::entity instanceRoot);
	bool IsInstancePart(const InstancePartsComponent& parts, uint32_t sourceNodeIndex);
	void MarkInstancePartsChanged(entt::entity instanceRoot, InstancePartsComponent& parts);
	void UpdateInstanceParts();
	std::shared_ptr<Resource> CreateInstanceResource(const InstanceBuffer& instanceBuffer, entt::entity meshEntity);
	std::optional<uint32_t> AddJointRange(AnimatorComponent& animator, const SkinComponent& skin);
	void UpdateAnimators(float deltaTime);
	void UploadJointMatrices();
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

	// The joint matrices of every skinned mesh of every instance and copy, and the resources of the meshes that read them
	std::unique_ptr<JointMatrixBuffer> m_jointMatrixBuffer;
	std::vector<std::shared_ptr<Resource>> m_skinnedResources;

	// Instance roots whose part transforms changed since the last Update(), each listed once
	std::vector<entt::entity> m_instancesWithChangedParts;

	std::unique_ptr<vks::ThreadPool> m_threadPool;
};

} // namespace RenderSys