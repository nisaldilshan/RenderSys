#pragma once

#include <string>
#include <memory>
#include <filesystem>
#include <tiny_gltf.h>

#include <RenderSys/Texture.h>
#include <RenderSys/Material.h>
#include <RenderSys/Scene/Mesh.h>
#include <entt/entt.hpp>

namespace tinygltf
{
class Model;
class Node;
class Mesh;
class Primitive;
}

namespace RenderSys
{
struct MeshData;
struct Skeleton;
struct Skin;
class Scene;
class GLTFModel
{
public:
    GLTFModel(Scene& scene);
    ~GLTFModel();
    GLTFModel(const GLTFModel&) = delete;
    GLTFModel &operator=(const GLTFModel&) = delete;
    GLTFModel(GLTFModel&&) = delete;
    GLTFModel &operator=(GLTFModel&&) = delete;
    bool load(const std::filesystem::path &filePath);
    void computeProps();
    
    void loadTextures();
    void loadMaterials();
    void loadSkins(); // before getNodeGraphs, which gives the skinned mesh nodes their skins
    void loadAnimations(); // of the joints that loadSkins found
    void getNodeGraphs();
    void printNodeGraph() const;
    const std::vector<std::shared_ptr<RenderSys::Texture>>& GetTextures() const { return m_textures; }
    const std::vector<std::shared_ptr<RenderSys::Material>>& GetMaterials() const { return m_materials; }
private:
    void loadTransform(entt::entity& nodeEntity, const tinygltf::Node &gltfNode, const uint32_t parent);
    std::vector<TextureSampler> loadTextureSamplers();
    RenderSys::SubMesh loadPrimitive(const tinygltf::Primitive &primitive, std::shared_ptr<MeshData> modelData, const uint32_t indexCount, const Skin* skin);
    void loadSkinAttributes(const tinygltf::Primitive& primitive, const Skin& skin, MeshData& meshData, size_t vertexStart) const;
    void loadMesh(const tinygltf::Mesh& gltfMesh, entt::entity& nodeEntity, const Skin* skin);
    void traverse(const uint32_t parent, uint32_t nodeIndex);
    std::shared_ptr<RenderSys::Material> createMaterial(int materialIndex);
    std::vector<float> readAccessor(int accessorIndex) const; // every component of every element, in order
    glm::mat4 getNodeMatrixInModel(int nodeIndex) const; // from the node's space to that of the model file

    Scene& m_sceneRef;
    std::unique_ptr<tinygltf::Model> m_gltfModel;
    std::filesystem::path m_modelFilePath;

    std::vector<std::shared_ptr<RenderSys::Texture>> m_textures;
    std::vector<std::shared_ptr<RenderSys::Material>> m_materials;
    std::vector<int> m_nodeParents; // by node index, -1 for a top node
    std::vector<int> m_nodeToJoint; // by node index, the joint in m_skeleton, or -1
    std::shared_ptr<Skeleton> m_skeleton; // null if the model has no skins
    std::vector<std::shared_ptr<const Skin>> m_skins; // by skin index, null for an unusable skin
};

}

