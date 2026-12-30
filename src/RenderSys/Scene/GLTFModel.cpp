#include "GLTFModel.h"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <limits>

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/matrix_decompose.hpp>

// tinygltf decodes images with a private copy of stb_image, as Texture.cpp does
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define TINYGLTF_IMPLEMENTATION
#include <tiny_gltf.h>

#include <RenderSys/Components/TransformComponent.h>
#include <RenderSys/Components/MeshComponent.h>
#include <RenderSys/Components/TagAndIDComponents.h>
#include <RenderSys/Components/AnimationComponents.h>
#include <RenderSys/Scene/Scene.h>
#include <RenderSys/MaterialFeatures.h>

namespace RenderSys
{

GLTFModel::GLTFModel(Scene& scene)
    : m_sceneRef(scene)
    , m_gltfModel(std::make_unique<tinygltf::Model>())
{
}

GLTFModel::~GLTFModel()
{
}

bool GLTFModel::load(const std::filesystem::path &filePath)
{
    m_modelFilePath = filePath;

    tinygltf::TinyGLTF gltfLoader;
    std::string loaderErrors;
    std::string loaderWarnings;

    bool result = false;
    if (m_modelFilePath.extension() == ".glb") 
    {
        result = gltfLoader.LoadBinaryFromFile(m_gltfModel.get(), &loaderErrors, &loaderWarnings, m_modelFilePath.string());
    }
    else 
    {
        result = gltfLoader.LoadASCIIFromFile(m_gltfModel.get(), &loaderErrors, &loaderWarnings, m_modelFilePath.string());
    }

    if (!loaderWarnings.empty()) {
        std::cout << "GLTFModel: warnings while loading glTF model:\n" << loaderWarnings << std::endl;
    }

    if (!loaderErrors.empty()) {
        std::cout << "GLTFModel: errors while loading glTF model:\n" << loaderErrors << std::endl;
    }

    if (!result) {
        std::cout << "GLTFModel: failed to load glTF model from file: " << m_modelFilePath.string() << std::endl;
    }

    return result;
}

void getNodeProps(const tinygltf::Node& node, const tinygltf::Model& model, size_t& vertexCount, size_t& indexCount)
{
    if (node.children.size() > 0) {
        for (size_t i = 0; i < node.children.size(); i++) {
            getNodeProps(model.nodes[node.children[i]], model, vertexCount, indexCount);
        }
    }
    if (node.mesh > -1) {
        const tinygltf::Mesh mesh = model.meshes[node.mesh];
        for (size_t i = 0; i < mesh.primitives.size(); i++) {
            auto primitive = mesh.primitives[i];
            vertexCount += model.accessors[primitive.attributes.find("POSITION")->second].count;
            if (primitive.indices > -1) {
                indexCount += model.accessors[primitive.indices].count;
            }
        }
    }
}

void GLTFModel::computeProps()
{
    static size_t s_vertexCount = 0;
    static size_t s_indexCount = 0;
    const tinygltf::Scene& scene = m_gltfModel->scenes[m_gltfModel->defaultScene > -1 ? m_gltfModel->defaultScene : 0];
    for (size_t i = 0; i < scene.nodes.size(); i++) {
        getNodeProps(m_gltfModel->nodes[scene.nodes[i]], *m_gltfModel, s_vertexCount, s_indexCount);
    }
    std::cout << "GLTFModel: [VertexCount=" << s_vertexCount << "], [IndexCount=" << s_indexCount << "]" << std::endl;
    s_vertexCount = 0;
    s_indexCount = 0;
}

// glTF stores TEXCOORD_n as float, or as normalized unsigned byte or unsigned short (glTF 2.0, meshes)
static glm::vec2 readTexCoord(const unsigned char* element, int componentType)
{
    switch (componentType) {
    case TINYGLTF_COMPONENT_TYPE_FLOAT:
    {
        glm::vec2 texCoord;
        std::memcpy(&texCoord, element, sizeof(texCoord)); // a byte stride need not keep floats aligned
        return texCoord;
    }
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
        return glm::vec2(element[0], element[1]) / 255.0f;
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
    {
        uint16_t components[2];
        std::memcpy(components, element, sizeof(components));
        return glm::vec2(components[0], components[1]) / 65535.0f;
    }
    }

    std::cerr << "Unknown component type for readTexCoord: " << componentType << std::endl;
    return glm::vec2(0.0f);
}

RenderSys::SubMesh GLTFModel::loadPrimitive(const tinygltf::Primitive &primitive, std::shared_ptr<MeshData> modelData, const uint32_t indexCount, const Skin* skin)
{
    assert(primitive.attributes.find("POSITION") != primitive.attributes.end()); // position is mandatory
    const tinygltf::Accessor &posAccessor = m_gltfModel->accessors[primitive.attributes.find("POSITION")->second];
    const auto vertexCount = static_cast<uint32_t>(posAccessor.count);
    assert(vertexCount > 0);
    const uint32_t vertexStart = modelData->vertices.size();
    modelData->vertices.resize(vertexStart + vertexCount);

    const tinygltf::BufferView &positionBufferView = m_gltfModel->bufferViews[posAccessor.bufferView];
    const auto* positionBuffer = reinterpret_cast<const float *>(&(m_gltfModel->buffers[positionBufferView.buffer].data[posAccessor.byteOffset + positionBufferView.byteOffset]));
    const auto posByteStride = posAccessor.ByteStride(positionBufferView) ? 
                                (posAccessor.ByteStride(positionBufferView) / sizeof(float)) : tinygltf::GetNumComponentsInType(TINYGLTF_TYPE_VEC3);

    for (size_t v = 0; v < vertexCount; v++) 
    {
        ModelVertex& vert = modelData->vertices[v + vertexStart];
        vert.pos = glm::vec4(glm::make_vec3(&positionBuffer[v * posByteStride]), 1.0f);
    }

    if (primitive.attributes.find("TEXCOORD_0") != primitive.attributes.end())
    {
        const tinygltf::Accessor &accessor = m_gltfModel->accessors[primitive.attributes.find("TEXCOORD_0")->second];
        const tinygltf::BufferView &bufferView = m_gltfModel->bufferViews[accessor.bufferView];
        const auto* bufferPos = &(m_gltfModel->buffers[bufferView.buffer].data[accessor.byteOffset + bufferView.byteOffset]);
        // In bytes, since texcoords need not be float; the packed element size when the view sets no stride
        const int byteStride = accessor.ByteStride(bufferView);
        assert(byteStride > 0);

        for (size_t v = 0; v < vertexCount; v++)
        {
            ModelVertex& vert = modelData->vertices[v + vertexStart];
            vert.uv0 = readTexCoord(&bufferPos[v * byteStride], accessor.componentType);
        }
    }

    if (primitive.attributes.find("NORMAL") != primitive.attributes.end())
    {
        const tinygltf::Accessor &accessor = m_gltfModel->accessors[primitive.attributes.find("NORMAL")->second];
        const tinygltf::BufferView &bufferView = m_gltfModel->bufferViews[accessor.bufferView];
        const auto* bufferPos = reinterpret_cast<const float *>(&(m_gltfModel->buffers[bufferView.buffer].data[accessor.byteOffset + bufferView.byteOffset]));
        const auto byteStride = accessor.ByteStride(bufferView) ? (accessor.ByteStride(bufferView) / sizeof(float)) : tinygltf::GetNumComponentsInType(TINYGLTF_TYPE_VEC3);

        for (size_t v = 0; v < vertexCount; v++) 
        {
            ModelVertex& vert = modelData->vertices[v + vertexStart];
            vert.normal = glm::vec4(glm::make_vec3(&bufferPos[v * byteStride]), 1.0f);
        }
    }

    if (primitive.attributes.find("TANGENT") != primitive.attributes.end())
    {
        const tinygltf::Accessor &accessor = m_gltfModel->accessors[primitive.attributes.find("TANGENT")->second];
        const tinygltf::BufferView &bufferView = m_gltfModel->bufferViews[accessor.bufferView];
        const auto* bufferPos = reinterpret_cast<const float *>(&(m_gltfModel->buffers[bufferView.buffer].data[accessor.byteOffset + bufferView.byteOffset]));
        // glTF tangents are VEC4: w is the handedness that the shader needs to build the bitangent
        const auto byteStride = accessor.ByteStride(bufferView) ? (accessor.ByteStride(bufferView) / sizeof(float)) : tinygltf::GetNumComponentsInType(TINYGLTF_TYPE_VEC4);

        for (size_t v = 0; v < vertexCount; v++) 
        {
            ModelVertex& vert = modelData->vertices[v + vertexStart];
            vert.tangent = glm::make_vec4(&bufferPos[v * byteStride]);
        }
    }

    if (skin)
    {
        loadSkinAttributes(primitive, *skin, *modelData, vertexStart);
    }

    RenderSys::SubMesh prim;
    prim.m_VertexCount = vertexCount;
    if (primitive.indices > -1)
    {
        const uint32_t indexStart = modelData->indices.size();
        prim.m_FirstIndex = indexCount + indexStart;
        
        const tinygltf::Accessor &accessor = m_gltfModel->accessors[primitive.indices];
        const tinygltf::BufferView &bufferView = m_gltfModel->bufferViews[accessor.bufferView];
        const tinygltf::Buffer &buffer = m_gltfModel->buffers[bufferView.buffer];

        const auto currentIndexCount = static_cast<uint32_t>(accessor.count);
        assert(currentIndexCount > 0);
        prim.m_IndexCount = currentIndexCount;
        modelData->indices.resize(indexStart + currentIndexCount);

        const void *dataPtr = &(buffer.data[accessor.byteOffset + bufferView.byteOffset]);

        switch (accessor.componentType) {
        case TINYGLTF_PARAMETER_TYPE_UNSIGNED_INT: {
            const uint32_t *buf = static_cast<const uint32_t*>(dataPtr);
            for (size_t index = 0; index < accessor.count; index++) {
                modelData->indices[index + indexStart] = buf[index] + vertexStart;
            }
            break;
        }
        case TINYGLTF_PARAMETER_TYPE_UNSIGNED_SHORT: {
            const uint16_t *buf = static_cast<const uint16_t*>(dataPtr);
            for (size_t index = 0; index < accessor.count; index++) {
                modelData->indices[index + indexStart] = buf[index] + vertexStart;
            }
            break;
        }
        case TINYGLTF_PARAMETER_TYPE_UNSIGNED_BYTE: {
            const uint8_t *buf = static_cast<const uint8_t*>(dataPtr);
            for (size_t index = 0; index < accessor.count; index++) {
                modelData->indices[index + indexStart] = buf[index] + vertexStart;
            }
            break;
        }
        default:
            std::cerr << "Index component type " << accessor.componentType << " not supported!" << std::endl;
            assert(false);
        }
    }

    prim.m_Material = createMaterial(primitive.material);
    return prim;
}

void GLTFModel::loadMesh(const tinygltf::Mesh& gltfMesh, entt::entity& nodeEntity, const Skin* skin)
{
    const std::string meshName = gltfMesh.name.empty() ? "Mesh" : gltfMesh.name;
    auto mesh = std::make_shared<Mesh>(std::make_shared<MeshData>());
    mesh->m_meshData->m_isSkinned = skin != nullptr;
    uint32_t localIndexCount = 0;
    for (const auto &gltfPrimitive : gltfMesh.primitives)
    {
        mesh->subMeshes.push_back(loadPrimitive(gltfPrimitive, mesh->m_meshData, localIndexCount, skin));
    }
    m_sceneRef.m_Registry.emplace<MeshComponent>(nodeEntity, meshName, mesh);
}

// The transform of the node relative to its parent
static JointPose readNodePose(const tinygltf::Node& node)
{
    JointPose pose;
    if (node.matrix.size() == 16)
    {
        // glTF requires that a node's matrix can be decomposed, so there is no skew or perspective to lose
        const glm::mat4 matrix = glm::make_mat4x4(node.matrix.data());
        glm::vec3 skew;
        glm::vec4 perspective;
        glm::decompose(matrix, pose.m_scale, pose.m_rotation, pose.m_translation, skew, perspective);
        return pose;
    }
    if (node.translation.size() == 3)
        pose.m_translation = glm::make_vec3(node.translation.data());
    if (node.rotation.size() == 4)
        pose.m_rotation = glm::normalize(glm::quat(node.rotation[3], node.rotation[0], node.rotation[1], node.rotation[2]));
    if (node.scale.size() == 3)
        pose.m_scale = glm::make_vec3(node.scale.data());
    return pose;
}

// One component of an accessor as a float. Normalized integers become the fraction they stand for (glTF 2.0, animations).
static float readComponent(const unsigned char* component, int componentType, bool normalized)
{
    const auto read = [component](auto value) // memcpy, since a byte stride need not keep components aligned
    {
        std::memcpy(&value, component, sizeof(value));
        return value;
    };
    switch (componentType) {
    case TINYGLTF_COMPONENT_TYPE_FLOAT:
        return read(float{});
    case TINYGLTF_COMPONENT_TYPE_BYTE:
        return normalized ? std::max(read(int8_t{}) / 127.0f, -1.0f) : read(int8_t{});
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
        return normalized ? read(uint8_t{}) / 255.0f : read(uint8_t{});
    case TINYGLTF_COMPONENT_TYPE_SHORT:
        return normalized ? std::max(read(int16_t{}) / 32767.0f, -1.0f) : read(int16_t{});
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
        return normalized ? read(uint16_t{}) / 65535.0f : read(uint16_t{});
    }

    std::cerr << "Unknown component type for readComponent: " << componentType << std::endl;
    return 0.0f;
}

std::vector<float> GLTFModel::readAccessor(int accessorIndex) const
{
    const tinygltf::Accessor& accessor = m_gltfModel->accessors.at(accessorIndex);
    const size_t componentCount = tinygltf::GetNumComponentsInType(accessor.type);
    std::vector<float> values(accessor.count * componentCount, 0.0f);
    if (accessor.sparse.isSparse)
        std::cerr << "GLTFModel: accessor " << accessorIndex << " is sparse; its sparse values are ignored" << std::endl;
    if (accessor.bufferView < 0)
        return values; // all zeros (glTF 2.0, accessors)

    const tinygltf::BufferView& bufferView = m_gltfModel->bufferViews.at(accessor.bufferView);
    const unsigned char* data = m_gltfModel->buffers.at(bufferView.buffer).data.data() + bufferView.byteOffset + accessor.byteOffset;
    const size_t byteStride = accessor.ByteStride(bufferView);
    const size_t componentSize = tinygltf::GetComponentSizeInBytes(accessor.componentType);
    for (size_t element = 0; element < accessor.count; element++)
        for (size_t c = 0; c < componentCount; c++)
            values[element * componentCount + c] =
                readComponent(data + element * byteStride + c * componentSize, accessor.componentType, accessor.normalized);
    return values;
}

glm::mat4 GLTFModel::getNodeMatrixInModel(int nodeIndex) const
{
    glm::mat4 matrix(1.0f);
    for (int node = nodeIndex; node != -1; node = m_nodeParents[node])
        matrix = readNodePose(m_gltfModel->nodes[node]).ToMatrix() * matrix;
    return matrix;
}

void GLTFModel::loadSkins()
{
    const auto& nodes = m_gltfModel->nodes;
    m_nodeParents.assign(nodes.size(), -1);
    m_nodeToJoint.assign(nodes.size(), -1);
    for (size_t node = 0; node < nodes.size(); node++)
        for (const int child : nodes[node].children)
            m_nodeParents[child] = static_cast<int>(node);

    if (m_gltfModel->skins.empty())
        return;

    // glTF does not allow a skin without joints, or joints that are not nodes, but tinygltf does not check that
    const auto isUsable = [&nodes](const tinygltf::Skin& gltfSkin)
    {
        return !gltfSkin.joints.empty() && std::all_of(gltfSkin.joints.begin(), gltfSkin.joints.end(),
            [&nodes](const int joint) { return joint >= 0 && static_cast<size_t>(joint) < nodes.size(); });
    };

    // The skeleton's joints: the joints of every skin, and every node above them, since those move the joints too
    std::vector<bool> isJoint(nodes.size(), false);
    for (const auto& gltfSkin : m_gltfModel->skins)
    {
        if (!isUsable(gltfSkin))
            continue;
        for (const int joint : gltfSkin.joints)
            for (int node = joint; node != -1 && !isJoint[node]; node = m_nodeParents[node])
                isJoint[node] = true;
    }

    // Depth first from the top nodes, so a joint's parent comes before it
    m_skeleton = std::make_shared<Skeleton>();
    std::vector<int> pending;
    for (size_t node = 0; node < nodes.size(); node++)
        if (isJoint[node] && m_nodeParents[node] == -1)
            pending.push_back(static_cast<int>(node));
    while (!pending.empty())
    {
        const int node = pending.back();
        pending.pop_back();
        const int parent = m_nodeParents[node];
        m_nodeToJoint[node] = static_cast<int>(m_skeleton->m_joints.size());
        m_skeleton->m_joints.push_back({nodes[node].name, parent == -1 ? Skeleton::NO_PARENT : m_nodeToJoint[parent], readNodePose(nodes[node])});
        for (const int child : nodes[node].children)
            if (isJoint[child])
                pending.push_back(child);
    }

    for (const auto& gltfSkin : m_gltfModel->skins)
    {
        if (!isUsable(gltfSkin))
        {
            std::cerr << "GLTFModel: skin " << m_skins.size() << " has no joints, or invalid ones, so its meshes are loaded without a skin" << std::endl;
            m_skins.push_back(nullptr); // keeps the index of the skins after it
            continue;
        }
        auto skin = std::make_shared<Skin>();
        skin->m_skeleton = m_skeleton;
        for (const int joint : gltfSkin.joints)
            skin->m_joints.push_back(static_cast<uint32_t>(m_nodeToJoint[joint]));
        // Without inverse bind matrices the mesh was bound with every joint at the origin (glTF 2.0, skins)
        skin->m_inverseBindMatrices.assign(gltfSkin.joints.size(), glm::mat4(1.0f));
        if (gltfSkin.inverseBindMatrices > -1)
        {
            const std::vector<float> matrices = readAccessor(gltfSkin.inverseBindMatrices);
            const size_t matrixCount = std::min(matrices.size() / 16, gltfSkin.joints.size());
            for (size_t i = 0; i < matrixCount; i++)
                skin->m_inverseBindMatrices[i] = glm::make_mat4(&matrices[16 * i]);
        }
        m_skins.push_back(skin);
    }
}

// Reads the joints and weights that bind the primitive's vertices to the skin, into the vertices from vertexStart on
void GLTFModel::loadSkinAttributes(const tinygltf::Primitive& primitive, const Skin& skin, MeshData& meshData, size_t vertexStart) const
{
    const size_t vertexCount = meshData.vertices.size() - vertexStart;
    const auto jointsAttribute = primitive.attributes.find("JOINTS_0");
    const auto weightsAttribute = primitive.attributes.find("WEIGHTS_0");
    std::vector<float> joints, weights;
    if (jointsAttribute != primitive.attributes.end() && weightsAttribute != primitive.attributes.end())
    {
        joints = readAccessor(jointsAttribute->second);
        weights = readAccessor(weightsAttribute->second);
    }
    if (joints.size() != 4 * vertexCount || weights.size() != 4 * vertexCount)
    {
        std::cerr << "GLTFModel: a skinned primitive has no usable JOINTS_0 and WEIGHTS_0, so it follows the skin's first joint" << std::endl;
        joints.assign(4 * vertexCount, 0.0f);
        weights.assign(4 * vertexCount, 0.0f);
    }
    if (primitive.attributes.find("JOINTS_1") != primitive.attributes.end())
        std::cout << "GLTFModel: only the first four joints of each vertex are used" << std::endl;

    size_t invalidJoints = 0;
    for (size_t v = 0; v < vertexCount; v++)
    {
        ModelVertex& vert = meshData.vertices[vertexStart + v];
        vert.weight0 = glm::make_vec4(&weights[4 * v]);
        for (int i = 0; i < 4; i++)
        {
            // Checked as a float: converting a negative, NaN or too large one to an integer is undefined
            const float joint = joints[4 * v + i];
            if (joint >= 0.0f && joint < static_cast<float>(skin.GetJointCount()))
            {
                vert.joint0[i] = static_cast<uint32_t>(joint);
            }
            else
            {
                // The shader would read outside this instance's joint matrices
                invalidJoints += vert.weight0[i] != 0.0f;
                vert.joint0[i] = 0;
                vert.weight0[i] = 0.0f;
            }
        }
        // Rounded weights, or ones that JOINTS_1 shares, do not add up to 1, which would scale the vertex
        const float weightSum = vert.weight0.x + vert.weight0.y + vert.weight0.z + vert.weight0.w;
        vert.weight0 = weightSum > 0.0f ? vert.weight0 / weightSum : glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
    }
    if (invalidJoints > 0)
        std::cerr << "GLTFModel: ignored " << invalidJoints << " vertex weights for joints the skin does not have" << std::endl;
}

void GLTFModel::loadAnimations()
{
    // Clips only drive the joints of a skeleton. Without a skin, an animation of plain nodes (such as wheels that turn)
    // is skipped.
    if (!m_skeleton)
    {
        if (!m_gltfModel->animations.empty())
        {
            std::cout << "GLTFModel: skipping " << m_gltfModel->animations.size()
                      << " animation(s): only animations of a skin are supported" << std::endl;
        }
        return;
    }

    for (size_t animationIndex = 0; animationIndex < m_gltfModel->animations.size(); ++animationIndex)
    {
        const tinygltf::Animation& gltfAnimation = m_gltfModel->animations[animationIndex];
        AnimationClip clip;
        clip.m_name = gltfAnimation.name.empty() ? "Animation_" + std::to_string(animationIndex) : gltfAnimation.name;

        float startTime = std::numeric_limits<float>::max();
        float endTime = std::numeric_limits<float>::lowest();
        for (const tinygltf::AnimationChannel& gltfChannel : gltfAnimation.channels)
        {
            // Channels that target other nodes (e.g. a prop or a camera) or morph weights are skipped
            if (gltfChannel.target_node < 0 || static_cast<size_t>(gltfChannel.target_node) >= m_nodeToJoint.size() ||
                m_nodeToJoint[gltfChannel.target_node] == -1)
                continue;
            AnimationClip::Channel channel;
            channel.m_joint = static_cast<uint32_t>(m_nodeToJoint[gltfChannel.target_node]);
            channel.m_sampler = static_cast<uint32_t>(clip.m_samplers.size()); // one sampler per channel
            size_t valueComponents = 3;
            if (gltfChannel.target_path == "translation")
            {
                channel.m_path = AnimationClip::Path::TRANSLATION;
            }
            else if (gltfChannel.target_path == "rotation")
            {
                channel.m_path = AnimationClip::Path::ROTATION;
                valueComponents = 4;
            }
            else if (gltfChannel.target_path == "scale")
            {
                channel.m_path = AnimationClip::Path::SCALE;
            }
            else
            {
                continue;
            }

            const tinygltf::AnimationSampler& gltfSampler = gltfAnimation.samplers.at(gltfChannel.sampler);
            AnimationClip::Sampler sampler;
            if (gltfSampler.interpolation == "STEP")
                sampler.m_interpolation = AnimationClip::Interpolation::STEP;
            else if (gltfSampler.interpolation == "CUBICSPLINE")
                sampler.m_interpolation = AnimationClip::Interpolation::CUBICSPLINE;
            sampler.m_times = readAccessor(gltfSampler.input);
            const std::vector<float> values = readAccessor(gltfSampler.output);
            const size_t valuesPerTime = sampler.m_interpolation == AnimationClip::Interpolation::CUBICSPLINE ? 3 : 1;
            if (sampler.m_times.empty() || values.size() != sampler.m_times.size() * valuesPerTime * valueComponents)
            {
                std::cerr << "GLTFModel: skipping a channel of animation '" << clip.m_name << "': it does not have one value per keyframe" << std::endl;
                continue;
            }
            sampler.m_values.resize(sampler.m_times.size() * valuesPerTime, glm::vec4(0.0f));
            for (size_t i = 0; i < values.size(); i++)
                sampler.m_values[i / valueComponents][static_cast<int>(i % valueComponents)] = values[i];

            startTime = std::min(startTime, sampler.m_times.front());
            endTime = std::max(endTime, sampler.m_times.back());
            clip.m_samplers.push_back(std::move(sampler));
            clip.m_channels.push_back(channel);
        }

        if (clip.m_channels.empty())
            continue;
        clip.m_startTime = startTime;
        clip.m_duration = endTime - startTime;
        std::cout << "GLTFModel: animation '" << clip.m_name << "', " << clip.m_duration << " s" << std::endl;
        m_skeleton->m_clips.push_back(std::move(clip));
    }
}

static RenderSys::TextureSampler getDefaultSampler();

void GLTFModel::loadTextures()
{
    auto samplers = loadTextureSamplers();

    auto& gltfTextures = m_gltfModel->textures;
    if (gltfTextures.size() == 0)
        return;

    std::cout << "Loading Textures - " << gltfTextures.size() << std::endl;
    m_textures.reserve(gltfTextures.size());

    // glTF stores only base color and emissive textures as sRGB. Normal, metallic-roughness and
    // occlusion textures hold linear data, so sampling them as sRGB would bend their values.
    std::vector<bool> isColorTexture(gltfTextures.size(), false);
    for (const auto& mat : m_gltfModel->materials)
    {
        if (mat.pbrMetallicRoughness.baseColorTexture.index != -1)
            isColorTexture[mat.pbrMetallicRoughness.baseColorTexture.index] = true;
        if (mat.emissiveTexture.index != -1)
            isColorTexture[mat.emissiveTexture.index] = true;
    }

    for (size_t textureIndex = 0; textureIndex < gltfTextures.size(); textureIndex++)
    {
        const tinygltf::Texture& gltfTexture = gltfTextures[textureIndex];
        const tinygltf::Image& image = m_gltfModel->images[gltfTexture.source];
        // const std::string textureFilePath = m_sceneFilePath.parent_path().string() + "/" + image.uri;
        // std::cout << "Texture Name: " << image.name 
        //             << ", Type=" << image.mimeType 
        //             << ", width=" << image.width
        //             << ", height=" << image.height
        //             << ", URI=" << textureFilePath 
        //             << ", pixel_type=" << image.pixel_type 
        //             << ", component=" << image.component 
        //             << ", sampler=" << gltfTexture.sampler << std::endl;

        const auto colorSpace = isColorTexture[textureIndex] ? TextureColorSpace::SRGB : TextureColorSpace::LINEAR;
        m_textures.emplace_back(
            std::make_shared<Texture>(image.width, image.height, 1, TextureUsage::SAMPLED_TRANSFERDST_UNDEFINED, colorSpace));
        m_textures.back()->SetData((unsigned char*)image.image.data());
        // A texture without a sampler uses repeat wrapping and auto filtering (glTF 2.0, texture.sampler)
        const bool hasSampler = gltfTexture.sampler >= 0 && static_cast<size_t>(gltfTexture.sampler) < samplers.size();
        if (gltfTexture.sampler >= 0 && !hasSampler)
            std::cerr << "Texture " << textureIndex << " names missing sampler " << gltfTexture.sampler << ", using the default" << std::endl;
        m_textures.back()->SetSampler(hasSampler ? samplers[gltfTexture.sampler] : getDefaultSampler());
    }

    //std::cout << "Texture loading completed!" << std::endl;
}

RenderSys::TextureSampler::AddressMode getWrapMode(int32_t wrapMode)
{
    switch (wrapMode) {
    case -1:
    case 10497:
        return RenderSys::TextureSampler::AddressMode::REPEAT;
    case 33071:
        return RenderSys::TextureSampler::AddressMode::CLAMP_TO_EDGE;
    case 33648:
        return RenderSys::TextureSampler::AddressMode::MIRRORED_REPEAT;
    }

    std::cerr << "Unknown wrap mode for getVkWrapMode: " << wrapMode << std::endl;
    return RenderSys::TextureSampler::AddressMode::REPEAT;
}

RenderSys::TextureSampler::FilterMode getFilterMode(int32_t filterMode)
{
    // The *_MIPMAP_* modes name the texel filter first: 9985 is LINEAR_MIPMAP_NEAREST, 9986 is NEAREST_MIPMAP_LINEAR.
    // Only that texel filter is kept: glTF textures load with a single mip level, so there is no mip filter to set.
    switch (filterMode) {
    case 9728:
        return RenderSys::TextureSampler::FilterMode::NEAREST;
    case -1: // undefined: glTF leaves it to the implementation
    case 9729:
        return RenderSys::TextureSampler::FilterMode::LINEAR;
    case 9984:
        return RenderSys::TextureSampler::FilterMode::NEAREST;
    case 9985:
        return RenderSys::TextureSampler::FilterMode::LINEAR;
    case 9986:
        return RenderSys::TextureSampler::FilterMode::NEAREST;
    case 9987:
        return RenderSys::TextureSampler::FilterMode::LINEAR;
    }

    std::cerr << "Unknown filter mode for getVkFilterMode: " << filterMode << std::endl;
    return RenderSys::TextureSampler::FilterMode::LINEAR;
}

static RenderSys::TextureSampler getDefaultSampler()
{
    RenderSys::TextureSampler sampler{};
    sampler.minFilter = getFilterMode(-1);
    sampler.magFilter = getFilterMode(-1);
    sampler.addressModeU = getWrapMode(-1);
    sampler.addressModeV = getWrapMode(-1);
    sampler.addressModeW = sampler.addressModeV;
    return sampler;
}

void GLTFModel::loadTransform(entt::entity& nodeEntity, const tinygltf::Node &gltfNode, const uint32_t parent)
{
    assert(m_sceneRef.m_Registry.all_of<TransformComponent>(nodeEntity));
    TransformComponent& transform{m_sceneRef.m_Registry.get<TransformComponent>(nodeEntity)};
    if (gltfNode.matrix.size() == 16)
    {
        transform.SetMat4Local(glm::make_mat4x4(gltfNode.matrix.data()));
    }
    else
    {
        if (gltfNode.rotation.size() == 4)
        {
            float x = gltfNode.rotation[0];
            float y = gltfNode.rotation[1];
            float z = gltfNode.rotation[2];
            float w = gltfNode.rotation[3];

            transform.SetRotation({w, x, y, z});
        }
        if (gltfNode.scale.size() == 3)
        {
            transform.SetScale({gltfNode.scale[0], gltfNode.scale[1], gltfNode.scale[2]});
        }
        if (gltfNode.translation.size() == 3)
        {
            transform.SetTranslation({gltfNode.translation[0], gltfNode.translation[1], gltfNode.translation[2]});
        }
    }

    auto parentEntity = m_sceneRef.GetSceneGraphTreeNode(parent).GetGameObject();
    if (!m_sceneRef.m_Registry.all_of<TransformComponent>(parentEntity))
    {
        auto parentNodeMatrix = glm::mat4(1.0f);
        transform.SetMat4Global(parentNodeMatrix);
    }
    else
    {
        auto& parentTransform = m_sceneRef.m_Registry.get<RenderSys::TransformComponent>(parentEntity);
        transform.SetMat4Global(parentTransform.GetMat4Global());
    }
}

std::vector<TextureSampler> GLTFModel::loadTextureSamplers()
{
    std::vector<TextureSampler> samplers;
    for (const tinygltf::Sampler& smpl : m_gltfModel->samplers) {
        RenderSys::TextureSampler sampler{};
        sampler.minFilter = getFilterMode(smpl.minFilter);
        sampler.magFilter = getFilterMode(smpl.magFilter);
        sampler.addressModeU = getWrapMode(smpl.wrapS);
        sampler.addressModeV = getWrapMode(smpl.wrapT);
        sampler.addressModeW = sampler.addressModeV;
        samplers.push_back(sampler);
    }
    return samplers;
}

void GLTFModel::loadMaterials()
{
    if (m_gltfModel->materials.size() == 0)
        return;

    std::cout << "Loading Materials - " << m_gltfModel->materials.size() << std::endl;
    for (const auto& mat : m_gltfModel->materials)
    {
        auto materialProp = std::make_unique<MaterialProperties>();
        // materialProp.doubleSided = mat.doubleSided;
        materialProp->m_baseColor = glm::make_vec4(mat.pbrMetallicRoughness.baseColorFactor.data());
        materialProp->m_metallic = mat.pbrMetallicRoughness.metallicFactor;
        materialProp->m_roughness = mat.pbrMetallicRoughness.roughnessFactor;
        materialProp->m_AlphaCutoff = static_cast<float>(mat.alphaCutoff);
        if (mat.alphaMode == "MASK")
            materialProp->m_features |= RenderSys::MaterialFeatures::ALPHA_MODE_MASK;
        else if (mat.alphaMode == "BLEND")
            materialProp->m_features |= RenderSys::MaterialFeatures::ALPHA_MODE_BLEND;
        // std::cout << "Material Name: " << mat.name 
        //             << ", metallicFactor=" << material.metallicFactor 
        //             << ", roughnessFactor=" << material.roughnessFactor << std::endl;

        auto& material = m_materials.emplace_back(std::make_shared<RenderSys::Material>());

        if (mat.pbrMetallicRoughness.baseColorTexture.index != -1)
        {
            materialProp->m_features |= RenderSys::MaterialFeatures::HAS_DIFFUSE_MAP;
            auto baseColorTexture = m_textures[mat.pbrMetallicRoughness.baseColorTexture.index];
            material->SetMaterialTexture(RenderSys::TextureIndices::DIFFUSE_MAP_INDEX, baseColorTexture);
        }
        if (mat.normalTexture.index != -1)
        {
            materialProp->m_features |= RenderSys::MaterialFeatures::HAS_NORMAL_MAP;
            auto normalTexture = m_textures[mat.normalTexture.index];
            material->SetMaterialTexture(RenderSys::TextureIndices::NORMAL_MAP_INDEX, normalTexture);
        }
        if (mat.pbrMetallicRoughness.metallicRoughnessTexture.index != -1)
        {
            materialProp->m_features |= RenderSys::MaterialFeatures::HAS_ROUGHNESS_METALLIC_MAP;
            auto metallicRoughnessTexture = m_textures[mat.pbrMetallicRoughness.metallicRoughnessTexture.index];
            material->SetMaterialTexture(RenderSys::TextureIndices::ROUGHNESS_METALLIC_MAP_INDEX, metallicRoughnessTexture);
        }

        material->SetMaterialProperties(std::move(materialProp));
        
    }
    //std::cout << "Materials loading completed!" << std::endl;
}

void GLTFModel::getNodeGraphs()
{
    assert(m_gltfModel);
    const int nodeCount = m_gltfModel->nodes.size();
    assert(nodeCount > 0);

    assert(m_gltfModel->scenes.size() == 1);
    const int rootNodeCount = m_gltfModel->scenes.at(0).nodes.size(); // we are considering only one scene
    assert(rootNodeCount > 0);

    auto modelRootNodeIndex = m_sceneRef.m_rootNodeIndex;
    if (rootNodeCount > 1)
    {
        std::cout << "GLTFModel: Warning! Model has more than one root node." << std::endl;
        const std::string modelTopNodeName = m_modelFilePath.filename().string();
        auto modelTopEntity = m_sceneRef.CreateEntity(modelTopNodeName);
        modelRootNodeIndex = m_sceneRef.m_sceneGraph.CreateNode(m_sceneRef.m_rootNodeIndex, modelTopEntity, modelTopNodeName);
    }

    for (const auto &rootNodeNum : m_gltfModel->scenes.at(0).nodes)
    {
        traverse(modelRootNodeIndex, rootNodeNum);
    }
    std::cout << "model has " << nodeCount << " total nodes and " << rootNodeCount << " root nodes." << std::endl;
}

void GLTFModel::traverse(const uint32_t parent, uint32_t nodeIndex)
{
    const tinygltf::Node &node = m_gltfModel->nodes.at(nodeIndex);
    const auto name = parent == m_sceneRef.m_rootNodeIndex ? 
                                    m_modelFilePath.filename().string() + "_" + node.name + "_" + std::to_string(nodeIndex) : 
                                    node.name + "_" + std::to_string(nodeIndex);
    auto nodeEntity = m_sceneRef.CreateEntity(name);
    auto sceneNode = m_sceneRef.m_sceneGraph.CreateNode(parent, nodeEntity, name); 
    if (!node.name.empty())
    {
        m_sceneRef.m_Registry.emplace<ModelNodeNameComponent>(nodeEntity, node.name);
    }

    if (node.mesh > -1)
    {
        std::cout << node.name << " : Mesh= " << node.mesh << std::endl;
        const auto& gltfMesh = m_gltfModel->meshes.at(node.mesh);
        const auto skin = node.skin > -1 ? m_skins.at(node.skin) : nullptr;
        loadMesh(gltfMesh, nodeEntity, skin.get());
        if (skin)
        {
            m_sceneRef.m_Registry.emplace<SkinComponent>(nodeEntity, skin, glm::inverse(getNodeMatrixInModel(nodeIndex)));
        }
    }

    loadTransform(nodeEntity, node, parent);

    size_t childNodeCount = node.children.size();
    for (size_t childNodeIndex = 0; childNodeIndex < childNodeCount; ++childNodeIndex)
    {
        int gltfChildNodeIndex = node.children[childNodeIndex];
        traverse(sceneNode, gltfChildNodeIndex);
    }
}

std::shared_ptr<RenderSys::Material> GLTFModel::createMaterial(int materialIndex)
{
    if (materialIndex < 0 || materialIndex >= m_materials.size())
    {
        std::cerr << "Invalid material index: " << materialIndex << std::endl;
        return std::shared_ptr<RenderSys::Material>();
    }

    auto mat = m_materials[materialIndex];
    mat->Init();
    return mat;
}
}
