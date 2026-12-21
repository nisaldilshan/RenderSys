// Checks that instancing and copying a glTF subtree keeps the model's node transforms. The model nests a mesh under
// a mesh and a mesh under a non-mesh node, with translations, rotations and a scale, and reuses one mesh twice.
// Every slot matrix must equal placement * (the node transforms from the model root down to the mesh node).
// Needs a Vulkan device, because instance buffers are GPU buffers. Exits with 0 on success.
// Two cases target TransformComponent's storage: a rotated mesh under a non-uniformly scaled node, whose flattened
// matrix has shear that translation, rotation and scale cannot hold, and rotations of exactly 90 deg about Y (a node
// and an instance placement), where a round trip through Euler angles loses about 0.02 deg.
// A second scene poses parts of single instances and of a copy (the nodes of the model, posed per instance): each
// part's meshes and those of the nodes below it must follow, while the instance's other meshes, other instances and
// copies stay put. A third scene adds 200 instances, more than the 64 an instance buffer starts with, so every mesh's
// buffer grows twice (64 -> 128 -> 256) and its descriptor must follow the new buffer.
#include <RenderSys/Renderer3D.h>
#include <RenderSys/Vulkan/VulkanContext.h>
#include <RenderSys/Scene/Scene.h>
#include <RenderSys/Scene/Model.h>
#include <RenderSys/Components/TransformComponent.h>
#include <RenderSys/Components/MeshComponent.h>
#include <RenderSys/Components/TagAndIDComponents.h>
#include <RenderSys/InstanceBuffer.h>
#include <RenderSys/Resource.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{

// One triangle, used by both meshes. Node tree (glTF node index in brackets):
//   Robot [0]  translation (1, 0, 0), rotation 60 deg about Y
//   ├── Body [1]  mesh 0, translation (0, 0.5, 0), scale 2
//   │   └── Arm [2]  mesh 1, translation (0, 1, 0), rotation 90 deg about Z
//   ├── Joint [3]  no mesh, translation (0, 0, 3), rotation 45 deg about X
//   │   └── Wheel [4]  mesh 0 again, translation (0.2, 0, 0), rotation 90 deg about Y
//   └── Lifter [5]  no mesh, translation (0, 0, -2), scale (1, 3, 1)
//       └── Fork [6]  mesh 1 again, translation (0.5, 0, 0), rotation 45 deg about Z
const char* kModel = R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [
    {"name": "Robot", "children": [1, 3, 5], "translation": [1, 0, 0], "rotation": [0, 0.5, 0, 0.86602540]},
    {"name": "Body", "mesh": 0, "children": [2], "translation": [0, 0.5, 0], "scale": [2, 2, 2]},
    {"name": "Arm", "mesh": 1, "translation": [0, 1, 0], "rotation": [0, 0, 0.70710678, 0.70710678]},
    {"name": "Joint", "children": [4], "translation": [0, 0, 3], "rotation": [0.38268343, 0, 0, 0.92387953]},
    {"name": "Wheel", "mesh": 0, "translation": [0.2, 0, 0], "rotation": [0, 0.70710678, 0, 0.70710678]},
    {"name": "Lifter", "children": [6], "translation": [0, 0, -2], "scale": [1, 3, 1]},
    {"name": "Fork", "mesh": 1, "translation": [0.5, 0, 0], "rotation": [0, 0, 0.38268343, 0.92387953]}
  ],
  "meshes": [
    {"name": "Block", "primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]},
    {"name": "ArmBlock", "primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}
  ],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
    {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}
  ],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 36},
    {"buffer": 0, "byteOffset": 36, "byteLength": 6}
  ],
  "buffers": [{"byteLength": 44, "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIAAAA="}]
})";

glm::mat4 Translate(float x, float y, float z) { return glm::translate(glm::mat4(1.0f), glm::vec3(x, y, z)); }
glm::mat4 Rotate(float degrees, const glm::vec3& axis) { return glm::rotate(glm::mat4(1.0f), glm::radians(degrees), axis); }
glm::mat4 Scale(float s) { return glm::scale(glm::mat4(1.0f), glm::vec3(s)); }
glm::mat4 Scale(float x, float y, float z) { return glm::scale(glm::mat4(1.0f), glm::vec3(x, y, z)); }

// The local transform of each node of the model, by glTF node index. An instance can pose some of them.
enum ModelNode { ROBOT, BODY, ARM, JOINT, WHEEL, LIFTER, FORK, NODE_COUNT };
using NodeLocals = std::array<glm::mat4, NODE_COUNT>;
NodeLocals ModelNodeLocals()
{
    NodeLocals local;
    local[ROBOT] = Translate(1, 0, 0) * Rotate(60, {0, 1, 0});
    local[BODY] = Translate(0, 0.5f, 0) * Scale(2);
    local[ARM] = Translate(0, 1, 0) * Rotate(90, {0, 0, 1});
    local[JOINT] = Translate(0, 0, 3) * Rotate(45, {1, 0, 0});
    local[WHEEL] = Translate(0.2f, 0, 0) * Rotate(90, {0, 1, 0});
    local[LIFTER] = Translate(0, 0, -2) * Scale(1, 3, 1);
    local[FORK] = Translate(0.5f, 0, 0) * Rotate(45, {0, 0, 1});
    return local;
}

// The mesh nodes' matrices relative to the placement, in the order the instance's slots are created (depth first).
std::vector<glm::mat4> MeshMatrices(const NodeLocals& local)
{
    const glm::mat4 robot = local[ROBOT];
    const glm::mat4 body = robot * local[BODY];
    const glm::mat4 arm = body * local[ARM];
    const glm::mat4 joint = robot * local[JOINT];
    const glm::mat4 wheel = joint * local[WHEEL];
    const glm::mat4 lifter = robot * local[LIFTER];
    const glm::mat4 fork = lifter * local[FORK];
    return {body, arm, wheel, fork};
}

std::vector<glm::mat4> ExpectedMeshMatrices()
{
    return MeshMatrices(ModelNodeLocals());
}

bool Near(const glm::mat4& a, const glm::mat4& b)
{
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++)
            if (std::abs(a[c][r] - b[c][r]) > 1e-4f)
                return false;
    return true;
}

// Compares the world matrix of every slot under the instance root with placement * expected, one matrix per mesh.
// With verbose false, only mismatches are printed.
bool CheckSlots(RenderSys::Scene& scene, entt::entity instanceRoot, const glm::mat4& placement,
                const std::vector<glm::mat4>& expected, const char* label, bool verbose = true)
{
    const uint32_t rootNode = scene.m_sceneGraph.GetTreeNodeIndex(instanceRoot);
    const std::vector<uint32_t> slots = scene.GetSceneGraphTreeNode(rootNode).GetChildren();
    bool ok = slots.size() == expected.size();
    if (verbose || !ok)
        printf("  %s: %zu slots, expected %zu\n", label, slots.size(), expected.size());
    for (size_t i = 0; i < std::min(slots.size(), expected.size()); i++)
    {
        const auto entity = scene.GetSceneGraphTreeNode(slots[i]).GetGameObject();
        const glm::mat4& actual = scene.m_Registry.get<RenderSys::TransformComponent>(entity).GetMat4Global();
        const glm::mat4 want = placement * expected[i];
        const bool match = Near(actual, want);
        if (verbose || !match)
            printf("    %s slot %zu translation (%.3f %.3f %.3f), expected (%.3f %.3f %.3f): %s\n", label, i,
                   actual[3][0], actual[3][1], actual[3][2], want[3][0], want[3][1], want[3][2], match ? "ok" : "MISMATCH");
        ok &= match;
        if (!match)
            for (int r = 0; r < 4; r++)
                printf("      row %d: actual % .3f % .3f % .3f % .3f | expected % .3f % .3f % .3f % .3f\n", r,
                       actual[0][r], actual[1][r], actual[2][r], actual[3][r], want[0][r], want[1][r], want[2][r], want[3][r]);
    }
    return ok;
}

// CheckSlots for an instance in the model's own pose
bool CheckInstance(RenderSys::Scene& scene, entt::entity instanceRoot, const glm::mat4& placement, const char* label,
                   bool verbose = true)
{
    return CheckSlots(scene, instanceRoot, placement, ExpectedMeshMatrices(), label, verbose);
}

// The mesh entities of the subtree, depth first: the same order as the slots under each instance root.
void CollectMeshEntities(RenderSys::Scene& scene, uint32_t node, std::vector<entt::entity>& meshEntities)
{
    const auto entity = scene.GetSceneGraphTreeNode(node).GetGameObject();
    if (scene.m_Registry.all_of<RenderSys::MeshComponent>(entity))
        meshEntities.push_back(entity);
    for (auto child : scene.GetSceneGraphTreeNode(node).GetChildren())
        CollectMeshEntities(scene, child, meshEntities);
}

// 200 instances of the model: more than an instance buffer's starting capacity of 64, so every mesh's buffer grows
// from 64 to 128 to 256 while the instances are added.
bool CheckManyInstances(const std::filesystem::path& modelPath)
{
    constexpr uint32_t kInstanceCount = 200;
    constexpr uint32_t kExpectedCapacity = 256;
    printf("  %u instances, device limit %u instances per buffer\n", kInstanceCount,
           RenderSys::InstanceBuffer::GetMaxCapacity());

    RenderSys::Scene scene;
    RenderSys::Model model(scene);
    if (!model.load(modelPath))
        return false;
    const uint32_t modelNode = scene.GetSceneGraphTreeNode(scene.m_rootNodeIndex).GetChildren().at(0);

    std::vector<entt::entity> roots;
    for (uint32_t i = 0; i < kInstanceCount; i++)
        roots.push_back(scene.AddInstanceOfSubTree(i, Translate(float(i), 0, 0), modelNode, scene.m_instancedRootNodeIndex));
    scene.Update();

    // 1. Every instance keeps the model's node transforms.
    bool ok = true;
    uint32_t matchingInstances = 0;
    for (uint32_t i = 0; i < kInstanceCount; i++)
    {
        const std::string label = "many instance " + std::to_string(i);
        const bool match = CheckInstance(scene, roots[i], Translate(float(i), 0, 0), label.c_str(), false);
        matchingInstances += match ? 1 : 0;
        ok &= match;
    }
    printf("  instance roots matching: %u of %u\n", matchingInstances, kInstanceCount);

    std::vector<entt::entity> meshEntities;
    CollectMeshEntities(scene, modelNode, meshEntities);
    ok &= meshEntities.size() == ExpectedMeshMatrices().size();
    for (size_t m = 0; m < meshEntities.size(); m++)
    {
        const auto& meshComponent = scene.m_Registry.get<RenderSys::MeshComponent>(meshEntities[m]);
        const auto& instanceTag = scene.m_Registry.get<RenderSys::InstanceTagComponent>(meshEntities[m]);
        const auto instanceBuffer = instanceTag.GetInstanceBuffer();

        // 2. The buffer holds every instance and grew to the next power of two.
        const bool countOk = instanceTag.GetInstanceCount() == kInstanceCount;
        const bool capacityOk = instanceBuffer->GetCapacity() == kExpectedCapacity;

        // 3. Every slot holds the world matrix of its slot entity, including the slots past 64.
        uint32_t matchingSlots = 0;
        for (uint32_t i = 0; i < kInstanceCount; i++)
        {
            const uint32_t rootNode = scene.m_sceneGraph.GetTreeNodeIndex(roots[i]);
            const auto slotEntity = scene.GetSceneGraphTreeNode(scene.GetSceneGraphTreeNode(rootNode).GetChildren().at(m)).GetGameObject();
            const glm::mat4& world = scene.m_Registry.get<RenderSys::TransformComponent>(slotEntity).GetMat4Global();
            if (Near(instanceBuffer->GetModelMatrix(i), world))
                matchingSlots++;
            else
                printf("    mesh %zu slot %u: buffer matrix differs from the slot entity's world matrix\n", m, i);
        }

        // 4. The mesh's resource (the descriptor set the draw binds) uses the current buffer, not the first one.
        bool resourceOk = !meshComponent.m_SubMeshResources.empty();
        for (const auto& resource : meshComponent.m_SubMeshResources)
            resourceOk &= resource && resource->GetBuffer(RenderSys::Resource::INSTANCE_BUFFER_INDEX) == instanceBuffer->GetBuffer();

        printf("  mesh %zu: %u instances, capacity %u (expected %u), %u of %u slots match, resource uses current buffer: %s\n",
               m, instanceTag.GetInstanceCount(), instanceBuffer->GetCapacity(), kExpectedCapacity, matchingSlots,
               kInstanceCount, resourceOk ? "yes" : "NO");
        ok &= countOk && capacityOk && matchingSlots == kInstanceCount && resourceOk;
    }

    // 5. Direct Reserve() before adding an instance still updates the mesh's resource descriptor, and a non-sequential
    //    instanceIndex label still packs into the next contiguous buffer slot (kInstanceCount).
    for (auto meshEntity : meshEntities)
        scene.m_Registry.get<RenderSys::InstanceTagComponent>(meshEntity).GetInstanceBuffer()->Reserve(512);
    const glm::mat4 extraPlacement = Translate(500.0f, 0.0f, 0.0f);
    const auto extraRoot = scene.AddInstanceOfSubTree(999, extraPlacement, modelNode, scene.m_instancedRootNodeIndex);
    scene.Update();
    ok &= CheckInstance(scene, extraRoot, extraPlacement, "pre-reserved instance with non-sequential index", false);
    for (size_t m = 0; m < meshEntities.size(); m++)
    {
        const auto& meshComponent = scene.m_Registry.get<RenderSys::MeshComponent>(meshEntities[m]);
        const auto& instanceTag = scene.m_Registry.get<RenderSys::InstanceTagComponent>(meshEntities[m]);
        const auto instanceBuffer = instanceTag.GetInstanceBuffer();
        bool resourceOk = !meshComponent.m_SubMeshResources.empty();
        for (const auto& resource : meshComponent.m_SubMeshResources)
            resourceOk &= resource && resource->GetBuffer(RenderSys::Resource::INSTANCE_BUFFER_INDEX) == instanceBuffer->GetBuffer();
        const bool slotOk = Near(instanceBuffer->GetModelMatrix(kInstanceCount), extraPlacement * ExpectedMeshMatrices()[m]);
        ok &= instanceTag.GetInstanceCount() == kInstanceCount + 1 && instanceBuffer->GetCapacity() == 512
           && resourceOk && slotOk;
    }
    return ok;
}

bool Check(bool condition, const char* what)
{
    printf("  %s: %s\n", what, condition ? "ok" : "FAILED");
    return condition;
}

// Poses parts of single instances and of a copy (Scene::SetInstancePartTransform). The meshes of a posed node and of
// the nodes below it must follow, the instance's other meshes must stay put, and other instances, copies and the
// source must not change, also after moving the instance root or resetting the part.
bool CheckPartTransforms(const std::filesystem::path& modelPath)
{
    RenderSys::Scene scene;
    RenderSys::Model model(scene);
    if (!model.load(modelPath))
        return false;
    const uint32_t modelNode = scene.GetSceneGraphTreeNode(scene.m_rootNodeIndex).GetChildren().at(0);
    constexpr uint32_t kInvalid = RenderSys::SceneGraph::NODE_INVALID;

    const glm::mat4 placementA = Translate(10, 0, 0) * Rotate(90, {0, 1, 0});
    const glm::mat4 placementB = Translate(0, 0, -5) * Rotate(30, {0, 1, 0}) * Scale(0.5f);
    const glm::mat4 placementC = Translate(-4, 1, 2);
    const auto instanceA = scene.AddInstanceOfSubTree(0, placementA, modelNode, scene.m_instancedRootNodeIndex);
    const auto instanceB = scene.AddInstanceOfSubTree(1, placementB, modelNode, scene.m_instancedRootNodeIndex);
    const auto copyC = scene.AddCopyOfSubTree(0, placementC, modelNode, scene.m_instancedRootNodeIndex);
    scene.Update();

    // 1. Parts are found by their name in the glTF file or in the scene graph, and every instance has the same ones.
    const uint32_t robot = scene.FindInstancePart(instanceA, "Robot");
    const uint32_t body = scene.FindInstancePart(instanceA, "Body");
    const uint32_t joint = scene.FindInstancePart(instanceA, "Joint");
    const uint32_t lifter = scene.FindInstancePart(instanceA, "Lifter");
    const auto bodyEntity = body == kInvalid ? entt::null : scene.GetSceneGraphTreeNode(body).GetGameObject();
    bool ok = Check(robot == modelNode && body != kInvalid && joint != kInvalid && lifter != kInvalid, "parts found by glTF name");
    ok &= Check(lifter != kInvalid && scene.FindInstancePart(instanceA, scene.GetSceneGraphTreeNode(lifter).GetName()) == lifter,
                "part found by scene graph name");
    ok &= Check(scene.FindInstancePart(instanceB, "Lifter") == lifter && scene.FindInstancePart(copyC, "Lifter") == lifter,
                "other instance and copy find the same part");
    ok &= Check(scene.FindInstancePart(instanceA, "Missing") == kInvalid && scene.FindInstancePart(bodyEntity, "Body") == kInvalid,
                "unknown name or entity that is not an instance root finds nothing");
    if (!ok)
        return false;

    // 2. Calls on something that is not an instance root, or on a node that is not a part of it, change nothing.
    const NodeLocals model0 = ModelNodeLocals();
    ok &= Check(!scene.SetInstancePartTransform(bodyEntity, body, Translate(0, 9, 0)) &&
                !scene.SetInstancePartTransform(instanceA, scene.m_instancedRootNodeIndex, Translate(0, 9, 0)) &&
                !scene.ResetInstancePartTransform(instanceA, scene.m_instancedRootNodeIndex) &&
                !scene.GetInstancePartTransform(instanceA, scene.m_instancedRootNodeIndex).has_value(),
                "calls with an invalid instance root or part are refused");
    const auto bodyBefore = scene.GetInstancePartTransform(instanceA, body);
    ok &= Check(bodyBefore && Near(*bodyBefore, model0[BODY]), "an unposed part reports the source node's transform");

    // 3. Body of instance A is a mesh node with a mesh below it (Arm), Lifter of copy C a node without a mesh with a
    //    mesh below it (Fork). Both move with their part; Wheel and Fork of A, Body, Arm and Wheel of C stay put.
    NodeLocals localsA = model0;
    localsA[BODY] = Translate(0, 1.5f, 0.5f) * Rotate(30, {1, 0, 0}) * Scale(2);
    NodeLocals localsC = model0;
    localsC[LIFTER] = Translate(0, 0.7f, -2) * Rotate(20, {0, 1, 0}) * Scale(1, 3, 1);
    ok &= Check(scene.SetInstancePartTransform(instanceA, body, localsA[BODY]) &&
                scene.SetInstancePartTransform(copyC, lifter, localsC[LIFTER]), "parts posed");
    scene.Update();
    ok &= CheckSlots(scene, instanceA, placementA, MeshMatrices(localsA), "instance 1, Body posed");
    ok &= CheckInstance(scene, instanceB, placementB, "instance 2 unchanged");
    ok &= CheckSlots(scene, copyC, placementC, MeshMatrices(localsC), "copy 1, Lifter posed");
    const auto bodyAfter = scene.GetInstancePartTransform(instanceA, body);
    ok &= Check(bodyAfter && Near(*bodyAfter, localsA[BODY]), "a posed part reports its own transform");
    ok &= Check(Near(scene.m_Registry.get<RenderSys::TransformComponent>(bodyEntity).GetMat4Local(), model0[BODY]),
                "source node unchanged");

    // 4. Moving the instance root afterwards keeps the part's pose.
    const glm::mat4 movedA = Translate(0, 2, 0) * Rotate(90, {0, 1, 0});
    scene.m_Registry.get<RenderSys::TransformComponent>(instanceA).SetTranslation({0, 2, 0});
    scene.Update();
    ok &= CheckSlots(scene, instanceA, movedA, MeshMatrices(localsA), "instance 1 moved, Body still posed");

    // 5. Several parts of one instance in one update, the subtree root among them.
    NodeLocals localsB = model0;
    localsB[ROBOT] = Translate(1, 0.25f, 0) * Rotate(-45, {0, 1, 0});
    localsB[JOINT] = Translate(0, 0.5f, 3) * Rotate(-30, {1, 0, 0});
    ok &= Check(scene.SetInstancePartTransform(instanceB, robot, localsB[ROBOT]) &&
                scene.SetInstancePartTransform(instanceB, joint, localsB[JOINT]), "root and Joint of instance 2 posed");
    scene.Update();
    ok &= CheckSlots(scene, instanceB, placementB, MeshMatrices(localsB), "instance 2, Robot and Joint posed");
    ok &= CheckSlots(scene, instanceA, movedA, MeshMatrices(localsA), "instance 1 unchanged");
    ok &= CheckSlots(scene, copyC, placementC, MeshMatrices(localsC), "copy 1 unchanged");

    // 6. Posing a part again replaces its transform, resetting one part or all parts gives back the source's.
    localsA[BODY] = Translate(0, -1, 0) * Scale(1.5f);
    ok &= Check(scene.SetInstancePartTransform(instanceA, body, localsA[BODY]), "Body of instance 1 posed again");
    scene.Update();
    ok &= CheckSlots(scene, instanceA, movedA, MeshMatrices(localsA), "instance 1, Body posed again");
    ok &= Check(scene.ResetInstancePartTransform(instanceA, body) && scene.ResetInstancePartTransform(instanceA, body),
                "Body of instance 1 reset, twice");
    scene.Update();
    ok &= CheckInstance(scene, instanceA, movedA, "instance 1 back in the model's pose");
    ok &= CheckSlots(scene, instanceB, placementB, MeshMatrices(localsB), "instance 2 still posed");
    ok &= Check(!scene.ResetInstancePartTransforms(bodyEntity) &&
                scene.ResetInstancePartTransforms(instanceB) && scene.ResetInstancePartTransforms(instanceB),
                "all parts of instance 2 reset at once, twice, and non-root refused");
    scene.Update();
    ok &= CheckInstance(scene, instanceB, placementB, "instance 2 back in the model's pose");

    // 7. An instance of a partial subtree (Body -> Arm) only accepts nodes inside that subtree, refusing ancestor
    //    (Robot) and sibling (Lifter) nodes from the same model.
    const glm::mat4 placementD = Translate(3, -1, 4);
    const auto partialBody = scene.AddInstanceOfSubTree(2, placementD, body, scene.m_instancedRootNodeIndex);
    const uint32_t arm = scene.FindInstancePart(partialBody, "Arm");
    ok &= Check(arm != kInvalid &&
                scene.FindInstancePart(partialBody, "Body") == body &&
                scene.FindInstancePart(partialBody, "Robot") == kInvalid &&
                scene.FindInstancePart(partialBody, "Lifter") == kInvalid,
                "partial subtree finds only its own nodes");
    ok &= Check(!scene.SetInstancePartTransform(partialBody, robot, Translate(1, 0, 0)) &&
                !scene.SetInstancePartTransform(partialBody, lifter, Translate(1, 0, 0)) &&
                !scene.ResetInstancePartTransform(partialBody, robot) &&
                !scene.GetInstancePartTransform(partialBody, lifter).has_value(),
                "partial subtree refuses ancestor and sibling nodes of the model");
    const glm::mat4 posedArm = Translate(0, 2, 0) * Rotate(-45, {0, 0, 1});
    ok &= Check(arm != kInvalid && scene.SetInstancePartTransform(partialBody, arm, posedArm),
                "child part of partial subtree posed");
    scene.Update();
    ok &= CheckSlots(scene, partialBody, placementD, {model0[BODY], model0[BODY] * posedArm},
                     "partial subtree slots after posing Arm");
    ok &= CheckInstance(scene, instanceA, movedA, "instance 1 still in model pose");
    return ok;
}

bool RunChecks(const std::filesystem::path& modelPath)
{
    auto renderer = std::make_unique<RenderSys::Renderer3D>();
    renderer->Init();
    bool ok = true;
    {
        RenderSys::Scene scene;
        RenderSys::Model model(scene);
        if (!model.load(modelPath))
            return false;
        const uint32_t modelNode = scene.GetSceneGraphTreeNode(scene.m_rootNodeIndex).GetChildren().at(0);

        const glm::mat4 placementA = Translate(10, 0, 0) * Rotate(90, {0, 1, 0});
        const glm::mat4 placementB = Translate(0, 0, -5) * Rotate(30, {0, 1, 0}) * Scale(0.5f);
        const auto instanceA = scene.AddInstanceOfSubTree(0, placementA, modelNode, scene.m_instancedRootNodeIndex);
        const auto instanceB = scene.AddInstanceOfSubTree(1, placementB, modelNode, scene.m_instancedRootNodeIndex);
        const auto copy = scene.AddCopyOfSubTree(0, placementB, modelNode, scene.m_instancedRootNodeIndex);
        scene.Update();
        ok &= CheckInstance(scene, instanceA, placementA, "instance 1");
        ok &= CheckInstance(scene, instanceB, placementB, "instance 2");
        ok &= CheckInstance(scene, copy, placementB, "copy 1");

        // Moving an instance's root moves all of its meshes, keeps the root's rotation and leaves the other instance
        // alone.
        scene.m_Registry.get<RenderSys::TransformComponent>(instanceA).SetTranslation({0, 2, 0});
        scene.Update();
        ok &= CheckInstance(scene, instanceA, Translate(0, 2, 0) * Rotate(90, {0, 1, 0}), "instance 1 moved");
        ok &= CheckInstance(scene, instanceB, placementB, "instance 2 unchanged");
    }
    printf("part transforms\n");
    ok &= CheckPartTransforms(modelPath);
    printf("many instances\n");
    ok &= CheckManyInstances(modelPath);
    renderer->Destroy();
    return ok;
}

} // namespace

int main()
{
    const auto modelPath = std::filesystem::temp_directory_path() / "rendersys_instance_transforms.gltf";
    std::ofstream(modelPath) << kModel;

    RenderSys::Vulkan::ContextCreateInfo createInfo;
    createInfo.applicationName = "InstanceTransforms";
    createInfo.validation = true;
    if (!RenderSys::Vulkan::CreateContext(createInfo))
        return EXIT_FAILURE;

    const bool ok = RunChecks(modelPath);
    const uint32_t validationErrors = RenderSys::Vulkan::GetValidationErrorCount();
    RenderSys::Vulkan::DestroyContext();
    std::filesystem::remove(modelPath);

    printf("instance transforms %s, validation errors: %u\n", ok ? "match" : "DIFFER", validationErrors);
    return ok && validationErrors == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
