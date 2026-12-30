// Checks skeletal animation from the glTF file to the pixels. A small skinned model is written to a temporary file,
// loaded, instanced 70 times and copied 4 times, and drawn with the shaders the examples use (instanced-vertex.glsl
// and instanced-skinned-vertex.glsl). Every instance plays its own clip, time and speed. Each frame is read back and
// compared, pixel by pixel, with the same model evaluated here on the CPU: the poses are written out by hand from the
// glTF specification and share no code with the engine. A pixel's colour is the normal of the surface, so positions
// and normals are both checked. All instances of a mesh must be drawn by a single call.
//
// The model covers what a loader or shader gets wrong easily: a scaled, rotated node above the joints, a node between
// two joints that no skin uses, a skin whose joints are not in hierarchy order, a skin without inverse bind matrices,
// a skinned mesh's own node transform (which must have no effect), meshes that share a skin, vertices with one to four joints, weights as floats
// and as normalized bytes, weights that do not add up to 1, a mesh without a skin, all three interpolation modes, a
// rotation keyframe stored as the negated quaternion, clips that do not start at 0 and one with a single keyframe.
// A second file breaks the rules of glTF in ways tinygltf lets through, to check that the loader copes with it.
// The 70 instances are more than the 64 an instance buffer starts with. One more instance and one more copy are added
// between two frames, so the scene's joint matrix buffer has to be replaced by a larger one while it is in use.
// Needs a Vulkan device. Exits with 0 on success.
#include <RenderSys/Renderer3D.h>
#include <RenderSys/Resource.h>
#include <RenderSys/Vulkan/VulkanContext.h>
#include <RenderSys/Scene/Scene.h>
#include <RenderSys/Scene/Model.h>
#include <RenderSys/Scene/Mesh.h>
#include <RenderSys/Components/AnimationComponents.h>
#include <RenderSys/Components/MeshComponent.h>
#include <RenderSys/Components/TagAndIDComponents.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace
{

glm::mat4 Translate(const glm::vec3& t) { return glm::translate(glm::mat4(1.0f), t); }
glm::mat4 RotateZ(float degrees) { return glm::rotate(glm::mat4(1.0f), glm::radians(degrees), glm::vec3(0, 0, 1)); }
glm::mat4 Scale(const glm::vec3& s) { return glm::scale(glm::mat4(1.0f), s); }

// ---- The model -----------------------------------------------------------------------------------------------------

// Node tree. Skin 0 binds Tip, Hip, Side and Toe, in that order; skin 1 binds Side and Tip.
//   Armature          translation (0.2, -0.6, 0), rotation -20 deg, scale 0.5
//   ├── Hip           a joint
//   │   ├── Spacer    in no skin, but it moves Tip
//   │   │   └── Tip   a joint
//   │   ├── Side      a joint
//   │   └── Toe       a joint
//   ├── Body          mesh with skin 0, and a transform that must have no effect
//   ├── Cap           mesh with skin 1, likewise
//   ├── Flag          mesh without a skin
//   ├── Badge         mesh with skin 0 and the same transform as Body, so the two can share their joint matrices
//   └── Pin           mesh with skin 0 and another transform, so it cannot
enum Node { ARMATURE, HIP, SPACER, TIP, SIDE, TOE, BODY, CAP, FLAG, BADGE, PIN };
constexpr int kMeshes = 5;

struct NodePose
{
    glm::vec3 translation{0.0f};
    float degrees = 0.0f; // about Z
    glm::vec3 scale{1.0f};

    glm::mat4 Matrix() const { return Translate(translation) * RotateZ(degrees) * Scale(scale); }
};

const NodePose kArmature{{0.2f, -0.6f, 0.0f}, -20.0f, glm::vec3(0.5f)};
const NodePose kFlag{{-1.4f, 0.3f, 0.0f}, 15.0f, {1.0f, 2.0f, 1.0f}};
const NodePose kBody{{0.3f, -0.2f, 0.7f}, 35.0f, {1.0f, 1.5f, 1.0f}}; // and Badge
const NodePose kPin{{-0.6f, 0.5f, 0.0f}, 120.0f, {1.5f, 1.0f, 1.0f}};

struct Pose
{
    NodePose hip{{0.0f, 0.4f, 0.0f}};
    NodePose spacer{{0.0f, 1.0f, 0.0f}, 10.0f};
    NodePose tip{{0.0f, 1.0f, 0.0f}};
    NodePose side{{1.2f, 0.2f, 0.0f}};
    NodePose toe{{0.5f, -0.8f, 0.0f}};
};

// Each joint's matrix relative to Armature
struct JointMatrices
{
    glm::mat4 hip, tip, side, toe;

    explicit JointMatrices(const Pose& pose)
        : hip(pose.hip.Matrix())
        , tip(hip * pose.spacer.Matrix() * pose.tip.Matrix())
        , side(hip * pose.side.Matrix())
        , toe(hip * pose.toe.Matrix())
    {}
};

struct Vertex
{
    glm::vec3 position;
    glm::vec3 normal;
    std::array<int, 4> joints{};      // of the mesh's skin
    std::array<float, 4> weights{};   // as in the file, so they may not add up to 1
};

// Four vertices each, in the order (0, 1, 2) (0, 2, 3)
using Mesh = std::vector<Vertex>;

// Flat quads at different depths. The normals are not those of the flat surface, but the shader does not know.
Mesh BodyMesh()
{
    const glm::vec3 n0 = glm::normalize(glm::vec3(0.6f, 0.0f, 0.8f));
    const glm::vec3 n1 = glm::normalize(glm::vec3(0.2f, 0.9f, 0.3f));
    return {
        // On Hip alone
        {{-0.3f, 0.4f, 0.1f}, n0, {1, 0, 0, 0}, {1, 0, 0, 0}},
        {{0.3f, 0.4f, 0.1f}, n0, {1, 0, 0, 0}, {1, 0, 0, 0}},
        {{0.3f, 1.4f, 0.1f}, n1, {1, 0, 0, 0}, {1, 0, 0, 0}},
        {{-0.3f, 1.4f, 0.1f}, n1, {1, 0, 0, 0}, {1, 0, 0, 0}},
        // Bends from Hip to Tip
        {{-0.3f, 1.5f, 0.2f}, n1, {1, 0, 0, 0}, {0.5f, 0.5f, 0, 0}},
        {{0.3f, 1.5f, 0.2f}, n1, {1, 0, 0, 0}, {0.5f, 0.5f, 0, 0}},
        {{0.2f, 2.7f, 0.2f}, n0, {0, 0, 0, 0}, {1, 0, 0, 0}},
        {{-0.2f, 2.7f, 0.2f}, n0, {0, 0, 0, 0}, {1, 0, 0, 0}},
        // On all four joints
        {{0.9f, 0.3f, 0.3f}, n0, {0, 1, 2, 3}, {0.2f, 0.3f, 0.4f, 0.1f}},
        {{1.6f, 0.3f, 0.3f}, n1, {3, 2, 1, 0}, {0.1f, 0.7f, 0.1f, 0.1f}},
        {{1.6f, 1.0f, 0.3f}, n0, {2, 3, 0, 1}, {0.4f, 0.1f, 0.1f, 0.4f}},
        {{0.9f, 1.0f, 0.3f}, n1, {0, 1, 2, 3}, {0.1f, 0.2f, 0.6f, 0.1f}},
        // Weights that add up to 0.5 and to 2
        {{0.3f, -0.5f, 0.4f}, n1, {3, 1, 0, 0}, {0.25f, 0.25f, 0, 0}},
        {{0.9f, -0.5f, 0.4f}, n1, {3, 1, 0, 0}, {0.5f, 0, 0, 0}},
        {{0.9f, 0.1f, 0.4f}, n0, {3, 1, 0, 0}, {1.0f, 1.0f, 0, 0}},
        {{0.3f, 0.1f, 0.4f}, n0, {3, 1, 0, 0}, {1.5f, 0.5f, 0, 0}},
    };
}

// Skin 1 has no inverse bind matrices, so these positions are relative to the joints
Mesh CapMesh()
{
    const glm::vec3 n = glm::normalize(glm::vec3(-0.5f, 0.5f, 0.7f));
    return {
        {{-0.4f, 0.1f, 0.5f}, n, {1, 0, 0, 0}, {1, 0, 0, 0}},
        {{0.4f, 0.1f, 0.5f}, n, {1, 0, 0, 0}, {1, 0, 0, 0}},
        {{0.4f, 0.6f, 0.5f}, n, {1, 0, 0, 0}, {0.8f, 0.2f, 0, 0}},
        {{-0.4f, 0.6f, 0.5f}, n, {1, 0, 0, 0}, {0.8f, 0.2f, 0, 0}},
    };
}

Mesh FlagMesh()
{
    const glm::vec3 n = glm::normalize(glm::vec3(0.5f, 0.6f, 0.4f));
    return {{{0, 0, 0.6f}, n}, {{0.5f, 0, 0.6f}, n}, {{0.5f, 0.4f, 0.6f}, n}, {{0, 0.4f, 0.6f}, n}};
}

// On Hip and Tip
Mesh BadgeMesh()
{
    const glm::vec3 n = glm::normalize(glm::vec3(-0.3f, -0.6f, 0.7f));
    return {
        {{-0.2f, 0.6f, 0.7f}, n, {1, 0, 0, 0}, {1, 0, 0, 0}},
        {{0.2f, 0.6f, 0.7f}, n, {1, 0, 0, 0}, {1, 0, 0, 0}},
        {{0.2f, 1.1f, 0.7f}, n, {1, 0, 0, 0}, {0.9f, 0.1f, 0, 0}},
        {{-0.2f, 1.1f, 0.7f}, n, {1, 0, 0, 0}, {0.9f, 0.1f, 0, 0}},
    };
}

// On Hip and Toe
Mesh PinMesh()
{
    const glm::vec3 n = glm::normalize(glm::vec3(0.8f, -0.4f, 0.5f));
    return {
        {{-0.9f, 0.2f, 0.8f}, n, {1, 0, 0, 0}, {1, 0, 0, 0}},
        {{-0.5f, 0.2f, 0.8f}, n, {1, 3, 0, 0}, {0.7f, 0.3f, 0, 0}},
        {{-0.5f, 0.7f, 0.8f}, n, {1, 3, 0, 0}, {0.7f, 0.3f, 0, 0}},
        {{-0.9f, 0.7f, 0.8f}, n, {1, 0, 0, 0}, {1, 0, 0, 0}},
    };
}

// ---- The clips, by hand --------------------------------------------------------------------------------------------

float Mix(float a, float b, float t) { return a + (b - a) * t; }

// "Bend", at a time in seconds since its first keyframe. In the file, its keyframes go from 1 s to 3 s.
Pose BendPose(float time)
{
    Pose pose;
    const float t = time / 2.0f;
    pose.hip.degrees = 90.0f * t;                                                     // LINEAR, the short way
    pose.spacer.degrees = Mix(10.0f, 50.0f, std::clamp(time - 0.5f, 0.0f, 1.0f));     // LINEAR, keyframes at 1.5 and 2.5 s
    pose.tip.translation = time < 1.0f ? glm::vec3(0, 1, 0) : glm::vec3(0.5f, 1, 0);  // STEP
    pose.side.scale.y = Mix(1.0f, 2.0f, t);                                           // LINEAR
    // CUBICSPLINE: the Hermite basis of the glTF specification, with tangents per second and 2 s between the keyframes
    const float h00 = 2 * t * t * t - 3 * t * t + 1, h10 = t * t * t - 2 * t * t + t;
    const float h01 = -2 * t * t * t + 3 * t * t, h11 = t * t * t - t * t;
    pose.side.translation = h00 * glm::vec3(1.2f, 0.2f, 0) + h10 * 2.0f * glm::vec3(0, 1, 0) +
                            h01 * glm::vec3(1.2f, 1.0f, 0) + h11 * 2.0f * glm::vec3(0.5f, 0, 0);
    // CUBICSPLINE rotation from 0 to 60 deg with zero tangents: the blended quaternion is normalized
    const float half = glm::radians(30.0f);
    pose.toe.degrees = glm::degrees(2.0f * std::atan2(h01 * std::sin(half), h00 + h01 * std::cos(half)));
    return pose;
}

// "Wave" has a single keyframe, at 5 s
Pose WavePose()
{
    Pose pose;
    pose.toe.degrees = -45.0f;
    return pose;
}

// ---- Writing the glTF file -----------------------------------------------------------------------------------------

struct GltfWriter
{
    std::string buffer; // the .bin file
    std::string bufferViews, accessors;
    int accessorCount = 0;

    template <typename T>
    int Add(const std::vector<T>& values, const char* type, int componentType, size_t count, bool normalized = false)
    {
        buffer.resize((buffer.size() + 3) / 4 * 4);
        const size_t byteOffset = buffer.size(), byteLength = values.size() * sizeof(T);
        buffer.append(reinterpret_cast<const char*>(values.data()), byteLength);
        const std::string separator = accessorCount > 0 ? ",\n    " : "";
        bufferViews += separator + "{\"buffer\": 0, \"byteOffset\": " + std::to_string(byteOffset) +
                       ", \"byteLength\": " + std::to_string(byteLength) + "}";
        accessors += separator + "{\"bufferView\": " + std::to_string(accessorCount) + ", \"componentType\": " +
                     std::to_string(componentType) + ", \"count\": " + std::to_string(count) + ", \"type\": \"" + type +
                     "\"" + (normalized ? ", \"normalized\": true" : "") + "}";
        return accessorCount++;
    }

    int AddFloats(const std::vector<float>& values, const char* type, int components)
    {
        return Add(values, type, 5126, values.size() / components);
    }

    // The JSON of a primitive. Joints and weights are written as uint16 and float, or both as bytes.
    enum class SkinFormat { NONE, SHORT_AND_FLOAT, BYTES };
    std::string AddMesh(const Mesh& mesh, SkinFormat skinFormat)
    {
        std::vector<float> positions, normals, weights;
        std::vector<uint16_t> joints, indices;
        std::vector<uint8_t> byteJoints, byteWeights;
        for (const Vertex& v : mesh)
        {
            positions.insert(positions.end(), {v.position.x, v.position.y, v.position.z});
            normals.insert(normals.end(), {v.normal.x, v.normal.y, v.normal.z});
            for (int i = 0; i < 4; i++)
            {
                joints.push_back(static_cast<uint16_t>(v.joints[i]));
                byteJoints.push_back(static_cast<uint8_t>(v.joints[i]));
                weights.push_back(v.weights[i]);
                byteWeights.push_back(static_cast<uint8_t>(std::lround(std::min(v.weights[i], 1.0f) * 255.0f)));
            }
        }
        for (uint16_t first = 0; first < mesh.size(); first += 4)
            for (const int corner : {0, 1, 2, 0, 2, 3})
                indices.push_back(static_cast<uint16_t>(first + corner));

        std::string json = "{\"attributes\": {\"POSITION\": " + std::to_string(AddFloats(positions, "VEC3", 3)) +
                           ", \"NORMAL\": " + std::to_string(AddFloats(normals, "VEC3", 3));
        if (skinFormat == SkinFormat::SHORT_AND_FLOAT)
            json += ", \"JOINTS_0\": " + std::to_string(Add(joints, "VEC4", 5123, mesh.size())) +
                    ", \"WEIGHTS_0\": " + std::to_string(AddFloats(weights, "VEC4", 4));
        else if (skinFormat == SkinFormat::BYTES)
            json += ", \"JOINTS_0\": " + std::to_string(Add(byteJoints, "VEC4", 5121, mesh.size())) +
                    ", \"WEIGHTS_0\": " + std::to_string(Add(byteWeights, "VEC4", 5121, mesh.size(), true));
        return json + "}, \"indices\": " + std::to_string(Add(indices, "SCALAR", 5123, indices.size())) + ", \"material\": 0}";
    }
};

struct GltfAnimation
{
    GltfWriter& writer;
    std::string samplers, channels;
    int count = 0;

    void Add(Node node, const char* path, const char* interpolation, const std::vector<float>& times, const std::vector<float>& values)
    {
        const bool isRotation = std::string(path) == "rotation";
        const std::string separator = count > 0 ? ", " : "";
        const int input = writer.AddFloats(times, "SCALAR", 1);
        const int output = writer.AddFloats(values, isRotation ? "VEC4" : "VEC3", isRotation ? 4 : 3);
        samplers += separator + "{\"input\": " + std::to_string(input) + ", \"output\": " + std::to_string(output) +
                    ", \"interpolation\": \"" + interpolation + "\"}";
        channels += separator + "{\"sampler\": " + std::to_string(count++) + ", \"target\": {\"node\": " +
                    std::to_string(node) + ", \"path\": \"" + path + "\"}}";
    }

    std::string Json(const char* name) const
    {
        return std::string("{\"name\": \"") + name + "\", \"samplers\": [" + samplers + "], \"channels\": [" + channels + "]}";
    }
};

std::string NodeJson(const char* name, const NodePose& pose, const std::string& extra = "")
{
    const float half = glm::radians(pose.degrees) / 2.0f;
    char json[512];
    snprintf(json, sizeof(json),
             "{\"name\": \"%s\", \"translation\": [%.9g, %.9g, %.9g], \"rotation\": [0, 0, %.9g, %.9g], \"scale\": [%.9g, %.9g, %.9g]%s}",
             name, pose.translation.x, pose.translation.y, pose.translation.z, std::sin(half), std::cos(half),
             pose.scale.x, pose.scale.y, pose.scale.z, extra.c_str());
    return json;
}

void WriteModel(const std::filesystem::path& gltfPath, const std::filesystem::path& binPath)
{
    GltfWriter writer;
    const std::string body = writer.AddMesh(BodyMesh(), GltfWriter::SkinFormat::SHORT_AND_FLOAT);
    const std::string cap = writer.AddMesh(CapMesh(), GltfWriter::SkinFormat::BYTES);
    const std::string flag = writer.AddMesh(FlagMesh(), GltfWriter::SkinFormat::NONE);
    const std::string badge = writer.AddMesh(BadgeMesh(), GltfWriter::SkinFormat::SHORT_AND_FLOAT);
    const std::string pin = writer.AddMesh(PinMesh(), GltfWriter::SkinFormat::SHORT_AND_FLOAT);

    const JointMatrices rest{Pose{}};
    std::vector<float> inverseBinds;
    for (const glm::mat4& joint : {rest.tip, rest.hip, rest.side, rest.toe})
    {
        const glm::mat4 inverse = glm::inverse(joint);
        inverseBinds.insert(inverseBinds.end(), glm::value_ptr(inverse), glm::value_ptr(inverse) + 16);
    }
    const int inverseBindAccessor = writer.AddFloats(inverseBinds, "MAT4", 16);

    const auto quat = [](float degrees, float sign = 1.0f) {
        const float half = glm::radians(degrees) / 2.0f;
        return std::array<float, 4>{0, 0, sign * std::sin(half), sign * std::cos(half)};
    };
    const auto a0 = quat(0), a90 = quat(90, -1.0f /* the same rotation, the long way round */), a10 = quat(10), a50 = quat(50),
               a60 = quat(60), m45 = quat(-45);
    GltfAnimation bend{writer};
    bend.Add(HIP, "rotation", "LINEAR", {1, 3}, {a0[0], a0[1], a0[2], a0[3], a90[0], a90[1], a90[2], a90[3]});
    bend.Add(SPACER, "rotation", "LINEAR", {1.5f, 2.5f}, {a10[0], a10[1], a10[2], a10[3], a50[0], a50[1], a50[2], a50[3]});
    bend.Add(TIP, "translation", "STEP", {1, 2, 3}, {0, 1, 0, 0.5f, 1, 0, 0.5f, 1, 0});
    bend.Add(SIDE, "scale", "LINEAR", {1, 3}, {1, 1, 1, 1, 2, 1});
    bend.Add(SIDE, "translation", "CUBICSPLINE", {1, 3}, {9, 9, 9, 1.2f, 0.2f, 0, 0, 1, 0, 0.5f, 0, 0, 1.2f, 1, 0, 9, 9, 9});
    bend.Add(TOE, "rotation", "CUBICSPLINE", {1, 3},
             {0, 0, 0, 0, a0[0], a0[1], a0[2], a0[3], 0, 0, 0, 0, 0, 0, 0, 0, a60[0], a60[1], a60[2], a60[3], 0, 0, 0, 0});
    bend.Add(FLAG, "translation", "LINEAR", {1, 3}, {0, 0, 0, 5, 5, 5}); // not a joint, so it is ignored
    GltfAnimation wave{writer};
    wave.Add(TOE, "rotation", "LINEAR", {5}, {m45[0], m45[1], m45[2], m45[3]});
    GltfAnimation flagOnly{writer};
    flagOnly.Add(FLAG, "translation", "LINEAR", {0, 1}, {0, 0, 0, 5, 5, 5});

    const Pose pose;
    std::ofstream(gltfPath) << "{\n  \"asset\": {\"version\": \"2.0\"},\n  \"scene\": 0,\n  \"scenes\": [{\"nodes\": [0]}],\n  \"nodes\": [\n    "
        << NodeJson("Armature", kArmature, ", \"children\": [1, 6, 7, 8, 9, 10]") << ",\n    "
        << NodeJson("Hip", pose.hip, ", \"children\": [2, 4, 5]") << ",\n    "
        << NodeJson("Spacer", pose.spacer, ", \"children\": [3]") << ",\n    "
        << NodeJson("Tip", pose.tip) << ",\n    "
        << NodeJson("Side", pose.side) << ",\n    "
        << NodeJson("Toe", pose.toe) << ",\n    "
        << NodeJson("Body", kBody, ", \"mesh\": 0, \"skin\": 0") << ",\n    "
        << NodeJson("Cap", {{-0.4f, 0.9f, 0.0f}, -70.0f, {2.0f, 1.0f, 1.0f}}, ", \"mesh\": 1, \"skin\": 1") << ",\n    "
        << NodeJson("Flag", kFlag, ", \"mesh\": 2") << ",\n    "
        << NodeJson("Badge", kBody, ", \"mesh\": 3, \"skin\": 0") << ",\n    "
        << NodeJson("Pin", kPin, ", \"mesh\": 4, \"skin\": 0")
        << "\n  ],\n  \"skins\": [{\"joints\": [3, 1, 4, 5], \"inverseBindMatrices\": " << inverseBindAccessor
        << "}, {\"joints\": [4, 3]}],\n  \"materials\": [{\"doubleSided\": true}],\n  \"meshes\": [{\"name\": \"Body\", \"primitives\": [" << body
        << "]}, {\"name\": \"Cap\", \"primitives\": [" << cap << "]}, {\"name\": \"Flag\", \"primitives\": [" << flag
        << "]}, {\"name\": \"Badge\", \"primitives\": [" << badge << "]}, {\"name\": \"Pin\", \"primitives\": [" << pin
        << "]}],\n  \"animations\": [" << bend.Json("Bend") << ",\n    " << flagOnly.Json("FlagOnly") << ",\n    " << wave.Json("Wave")
        << "],\n  \"accessors\": [\n    " << writer.accessors << "\n  ],\n  \"bufferViews\": [\n    " << writer.bufferViews
        << "\n  ],\n  \"buffers\": [{\"byteLength\": " << writer.buffer.size() << ", \"uri\": \"" << binPath.filename().string() << "\"}]\n}\n";
    std::ofstream(binPath, std::ios::binary) << writer.buffer;
}

// Joints that tinygltf accepts and glTF does not allow. Every vertex has half its weight on one of them and the other
// half on joint 0, the only one that skin 0 has.
const std::vector<float> kInvalidJoints{-1.0f, NAN, 4294967296.0f /* 0, if it wraps around */, 1.0f};

void WriteMalformedModel(const std::filesystem::path& gltfPath, const std::filesystem::path& binPath)
{
    GltfWriter writer;
    const Mesh quad = FlagMesh();
    std::vector<float> positions, joints, weights;
    for (size_t i = 0; i < quad.size(); i++)
    {
        positions.insert(positions.end(), {quad[i].position.x, quad[i].position.y, quad[i].position.z});
        joints.insert(joints.end(), {kInvalidJoints[i], 0, 0, 0});
        weights.insert(weights.end(), {0.5f, 0.5f, 0, 0});
    }
    const std::string mesh = "{\"primitives\": [{\"attributes\": {\"POSITION\": " + std::to_string(writer.AddFloats(positions, "VEC3", 3)) +
                             ", \"JOINTS_0\": " + std::to_string(writer.AddFloats(joints, "VEC4", 4)) +
                             ", \"WEIGHTS_0\": " + std::to_string(writer.AddFloats(weights, "VEC4", 4)) +
                             "}, \"indices\": " + std::to_string(writer.Add(std::vector<uint16_t>{0, 1, 2, 0, 2, 3}, "SCALAR", 5123, 6)) +
                             ", \"material\": 0}]}";
    GltfAnimation nod{writer};
    nod.Add(static_cast<Node>(99), "translation", "LINEAR", {0, 1}, {0, 0, 0, 1, 1, 1}); // there is no node 99
    nod.Add(static_cast<Node>(1), "translation", "LINEAR", {0, 1}, {0, 0, 0, 1, 1, 1});

    std::ofstream(gltfPath) << "{\"asset\": {\"version\": \"2.0\"}, \"scene\": 0, \"scenes\": [{\"nodes\": [0]}], \"nodes\": ["
        << "{\"name\": \"Root\", \"children\": [1, 2, 3, 4]}, {\"name\": \"Joint\"}, "
        << "{\"name\": \"Skinned\", \"mesh\": 0, \"skin\": 0}, "
        << "{\"name\": \"NoJoints\", \"mesh\": 0, \"skin\": 1}, "
        << "{\"name\": \"NoSuchJoint\", \"mesh\": 0, \"skin\": 2}], "
        << "\"skins\": [{\"joints\": [1]}, {\"joints\": []}, {\"joints\": [1, 99]}], \"materials\": [{}], \"meshes\": [" << mesh
        << "], \"animations\": [" << nod.Json("Nod") << "], \"accessors\": [" << writer.accessors << "], \"bufferViews\": ["
        << writer.bufferViews << "], \"buffers\": [{\"byteLength\": " << writer.buffer.size() << ", \"uri\": \""
        << binPath.filename().string() << "\"}]}\n";
    std::ofstream(binPath, std::ios::binary) << writer.buffer;
}

// ---- The expected image --------------------------------------------------------------------------------------------

constexpr int kColumns = 10;
constexpr int kInstances = 70;
constexpr int kCopies = 4;
constexpr float kCellSize = 3.0f;
constexpr uint32_t kPixelsPerUnit = 24;
constexpr uint32_t kWidth = kColumns * 3 * kPixelsPerUnit;
constexpr uint32_t kHeight = 8 * 3 * kPixelsPerUnit;

// Every instance and copy has a cell of the image, a turn of its own, and a depth of its own for where they overlap
glm::mat4 Placement(int i)
{
    const glm::vec3 cell((i % kColumns + 0.5f) * kCellSize, (i / kColumns + 0.5f) * kCellSize, 0.001f * i);
    const glm::vec3 scale = i % 3 == 0 ? glm::vec3(2.4f, 1.6f, 1.0f) : glm::vec3(2.0f, 2.0f, 1.0f);
    return Translate(cell) * RotateZ(11.0f * i) * Scale(scale);
}

// World to clip space: x and y fill the image from its lower left corner, and a larger z is closer
glm::mat4 Projection()
{
    glm::mat4 projection(1.0f);
    projection[0][0] = 2.0f * kPixelsPerUnit / kWidth;
    projection[1][1] = 2.0f * kPixelsPerUnit / kHeight;
    projection[2][2] = -0.25f;
    projection[3] = glm::vec4(-1.0f, -1.0f, 0.5f, 1.0f);
    return projection;
}

struct ExpectedImage
{
    // A pixel this close to a triangle's edge may go either way on the GPU, so it is not compared
    static constexpr float kEdgePixels = 0.02f;

    std::vector<glm::vec3> normals = std::vector<glm::vec3>(kWidth * kHeight, glm::vec3(0.0f));
    std::vector<float> depths = std::vector<float>(kWidth * kHeight, -1e9f);
    std::vector<uint8_t> unsure = std::vector<uint8_t>(kWidth * kHeight, 0);

    // The three corners in world space, and their normals
    void AddTriangle(const std::array<glm::vec3, 3>& corners, const std::array<glm::vec3, 3>& cornerNormals)
    {
        std::array<glm::vec2, 3> p;
        for (int i = 0; i < 3; i++)
            p[i] = {corners[i].x * kPixelsPerUnit, kHeight - corners[i].y * kPixelsPerUnit};
        const auto cross2 = [](const glm::vec2& a, const glm::vec2& b) { return a.x * b.y - a.y * b.x; };
        const float area = cross2(p[1] - p[0], p[2] - p[0]);
        const int minX = std::max(0, static_cast<int>(std::min({p[0].x, p[1].x, p[2].x})) - 1);
        const int maxX = std::min<int>(kWidth - 1, static_cast<int>(std::max({p[0].x, p[1].x, p[2].x})) + 1);
        const int minY = std::max(0, static_cast<int>(std::min({p[0].y, p[1].y, p[2].y})) - 1);
        const int maxY = std::min<int>(kHeight - 1, static_cast<int>(std::max({p[0].y, p[1].y, p[2].y})) + 1);
        for (int y = minY; y <= maxY; y++)
        {
            for (int x = minX; x <= maxX; x++)
            {
                const glm::vec2 centre(x + 0.5f, y + 0.5f);
                std::array<float, 3> weight;
                float edgeDistance = 1e9f; // to the nearest edge, negative outside
                for (int i = 0; i < 3; i++)
                {
                    const glm::vec2 &a = p[(i + 1) % 3], &b = p[(i + 2) % 3];
                    weight[i] = cross2(b - a, centre - a) / area;
                    edgeDistance = std::min(edgeDistance, weight[i] * std::abs(area) / glm::length(b - a));
                }
                const size_t pixel = static_cast<size_t>(y) * kWidth + x;
                if (std::abs(edgeDistance) < kEdgePixels)
                    unsure[pixel] = 1;
                if (edgeDistance < 0.0f)
                    continue;
                const float depth = weight[0] * corners[0].z + weight[1] * corners[1].z + weight[2] * corners[2].z;
                if (depth > depths[pixel])
                {
                    depths[pixel] = depth;
                    normals[pixel] = glm::normalize(weight[0] * cornerNormals[0] + weight[1] * cornerNormals[1] + weight[2] * cornerNormals[2]);
                }
            }
        }
    }

    // joints holds each joint matrix of the mesh's skin times its inverse bind matrix. Empty for a mesh without a skin.
    void AddMesh(const Mesh& mesh, const glm::mat4& modelMatrix, const std::vector<glm::mat4>& joints)
    {
        std::vector<glm::vec3> positions, normals;
        for (const Vertex& v : mesh)
        {
            glm::mat4 matrix = modelMatrix;
            if (!joints.empty())
            {
                glm::mat4 blended(0.0f);
                float weightSum = 0.0f;
                for (int i = 0; i < 4; i++)
                {
                    blended += v.weights[i] * joints[v.joints[i]];
                    weightSum += v.weights[i];
                }
                matrix = modelMatrix * (blended / weightSum);
            }
            positions.push_back(matrix * glm::vec4(v.position, 1.0f));
            // The inverse transpose. Its length matters between vertices, where the normals are interpolated.
            const glm::mat3 linear(matrix);
            normals.push_back(std::abs(glm::determinant(linear)) * glm::transpose(glm::inverse(linear)) * v.normal);
        }
        for (size_t first = 0; first < mesh.size(); first += 4)
            for (const auto& [a, b, c] : {std::array<size_t, 3>{0, 1, 2}, std::array<size_t, 3>{0, 2, 3}})
                AddTriangle({positions[first + a], positions[first + b], positions[first + c]},
                            {normals[first + a], normals[first + b], normals[first + c]});
    }

    void AddModel(const glm::mat4& placement, const Pose& pose)
    {
        static const JointMatrices rest{Pose{}};
        const JointMatrices posed(pose);
        const glm::mat4 armature = placement * kArmature.Matrix();
        const std::vector<glm::mat4> skin0{posed.tip * glm::inverse(rest.tip), posed.hip * glm::inverse(rest.hip),
                                           posed.side * glm::inverse(rest.side), posed.toe * glm::inverse(rest.toe)};
        AddMesh(BodyMesh(), armature, skin0);
        AddMesh(BadgeMesh(), armature, skin0);
        AddMesh(PinMesh(), armature, skin0);
        AddMesh(CapMesh(), armature, {posed.side, posed.tip});
        AddMesh(FlagMesh(), armature * kFlag.Matrix(), {});
    }
};

// Compares the rendered image with the expected one
bool CheckImage(const std::vector<uint8_t>& image, const ExpectedImage& expected, const char* label)
{
    if (image.size() != kWidth * kHeight * 4)
    {
        printf("  %s: read back %zu bytes, expected %u\n", label, image.size(), kWidth * kHeight * 4);
        return false;
    }
    size_t covered = 0, unsure = 0, different = 0;
    int largest = 0;
    for (size_t i = 0; i < expected.normals.size(); i++)
    {
        const bool isCovered = expected.depths[i] > -1e8f;
        covered += isCovered;
        if (expected.unsure[i])
        {
            unsure++;
            continue;
        }
        const glm::vec3 color = isCovered ? (expected.normals[i] * 0.5f + 0.5f) * 255.0f : glm::vec3(0.0f);
        int difference = 0;
        for (int c = 0; c < 3; c++)
            difference = std::max(difference, std::abs(static_cast<int>(image[4 * i + c]) - static_cast<int>(std::lround(color[c]))));
        largest = std::max(largest, difference);
        if (difference > 2) // of 255
        {
            if (different++ < 3)
                printf("    pixel (%zu, %zu): got (%d %d %d), expected (%.0f %.0f %.0f)\n", i % kWidth, i / kWidth,
                       image[4 * i], image[4 * i + 1], image[4 * i + 2], color.r, color.g, color.b);
        }
    }
    const bool ok = different == 0 && covered > expected.normals.size() / 10 && unsure < covered / 20;
    printf("  %s: %zu pixels covered, %zu on an edge and not compared, largest difference %d/255, %zu differ: %s\n",
           label, covered, unsure, largest, different, ok ? "ok" : "MISMATCH");
    return ok;
}

// ---- The engine ----------------------------------------------------------------------------------------------------

struct Uniforms // must match UniformBufferObject in instanced-vertex.glsl and instanced-skinned-vertex.glsl
{
    glm::mat4 projectionMatrix;
    glm::mat4 viewMatrix;
    glm::vec3 cameraWorldPosition;
    float time;
};

const char* kFragmentShader = R"(
    #version 450
    layout(location = 2) in vec3 in_normal;
    layout(location = 0) out vec4 FragColor;
    void main() { FragColor = vec4(normalize(in_normal) * 0.5 + 0.5, 1.0); }
)";

void SetShaders(RenderSys::Renderer3D& renderer)
{
    const std::string shaderDir = std::string(RESOURCE_DIR) + "/Shaders";
    for (const auto& [name, fileName] : {std::pair{"Vertex", "/instanced-vertex.glsl"},
                                         std::pair{"Skinned-Vertex", "/instanced-skinned-vertex.glsl"}})
    {
        std::ifstream file(shaderDir + fileName, std::ios::binary);
        const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        RenderSys::Shader shader(name, source);
        shader.type = RenderSys::ShaderType::SPIRV;
        shader.stage = RenderSys::ShaderStage::Vertex;
        shader.SetIncludeDirectory(shaderDir);
        renderer.SetShader(shader);
    }
    RenderSys::Shader fragmentShader("Fragment", kFragmentShader);
    fragmentShader.type = RenderSys::ShaderType::SPIRV;
    fragmentShader.stage = RenderSys::ShaderStage::Fragment;
    renderer.SetShader(fragmentShader);
}

void UploadMeshes(RenderSys::Renderer3D& renderer, RenderSys::Scene& scene)
{
    std::vector<RenderSys::VertexAttribute> attributes(5);
    const auto setAttribute = [&](uint32_t location, RenderSys::VertexFormat format, size_t offset) {
        attributes[location].location = location;
        attributes[location].format = format;
        attributes[location].offset = offset;
    };
    setAttribute(0, RenderSys::VertexFormat::Float32x3, offsetof(RenderSys::Vertex, position));
    setAttribute(1, RenderSys::VertexFormat::Float32x3, offsetof(RenderSys::Vertex, normal));
    setAttribute(2, RenderSys::VertexFormat::Float32x2, offsetof(RenderSys::Vertex, texcoord0));
    setAttribute(3, RenderSys::VertexFormat::Float32x3, offsetof(RenderSys::Vertex, color));
    setAttribute(4, RenderSys::VertexFormat::Float32x4, offsetof(RenderSys::Vertex, tangent));
    RenderSys::VertexBufferLayout layout;
    layout.attributeCount = static_cast<uint32_t>(attributes.size());
    layout.attributes = attributes.data();
    layout.arrayStride = sizeof(RenderSys::Vertex);
    layout.stepMode = RenderSys::VertexStepMode::Vertex;

    for (const auto entity : scene.m_Registry.view<RenderSys::MeshComponent>())
    {
        const auto& mesh = scene.m_Registry.get<RenderSys::MeshComponent>(entity).m_Mesh;
        mesh->vertexBufferID = renderer.SetVertexBufferData(mesh->m_meshData->getVertexBufferForRenderer(), layout);
        // Both windings, so the check does not depend on the renderer's cull mode
        std::vector<uint32_t>& indices = mesh->m_meshData->indices;
        const std::vector<uint32_t> front = indices;
        indices.insert(indices.end(), front.rbegin(), front.rend());
        mesh->subMeshes.at(0).m_IndexCount = static_cast<uint32_t>(indices.size());
        renderer.SetIndexBufferData(mesh->vertexBufferID, indices);
        const auto skinVertices = mesh->m_meshData->getSkinVerticesForRenderer();
        if (!skinVertices.empty())
            renderer.SetSkinVertexData(mesh->vertexBufferID, skinVertices);
    }
}

bool Check(bool condition, const char* label)
{
    printf("  %s: %s\n", label, condition ? "ok" : "FAILED");
    return condition;
}

// Needs an initialized renderer, for the instance buffers
bool CheckMalformedModel(const std::filesystem::path& modelPath)
{
    RenderSys::Scene scene;
    RenderSys::Model model(scene);
    if (!Check(model.load(modelPath), "a malformed model loads"))
        return false;

    int skinned = 0, unskinned = 0;
    bool weightsOk = true;
    for (const auto entity : scene.m_Registry.view<RenderSys::MeshComponent>())
    {
        const auto& meshData = *scene.m_Registry.get<RenderSys::MeshComponent>(entity).m_Mesh->m_meshData;
        const bool hasSkin = scene.m_Registry.all_of<RenderSys::SkinComponent>(entity);
        if (!meshData.m_isSkinned && !hasSkin)
        {
            unskinned++;
            continue;
        }
        skinned += meshData.m_isSkinned && hasSkin;
        for (const auto& vertex : meshData.vertices)
            weightsOk &= vertex.joint0 == glm::uvec4(0) && vertex.weight0 == glm::vec4(0, 1, 0, 0);
    }
    bool ok = Check(skinned == 1 && unskinned == 2, "skins without joints, or with invalid ones, are dropped");
    ok &= Check(weightsOk, "negative, NaN and too large joints get no weight");

    const uint32_t modelNode = scene.GetSceneGraphTreeNode(scene.m_rootNodeIndex).GetChildren().at(0);
    const auto root = scene.AddInstanceOfSubTree(0, glm::mat4(1.0f), modelNode, scene.m_instancedRootNodeIndex);
    ok &= Check(scene.PlayAnimation(root, "Nod"), "a clip with a channel for a missing node plays");
    scene.Update(0.5f);
    return ok;
}

// Which joint matrices the meshes get, and that all of them follow when their buffer is replaced
bool CheckJointMatrixBuffer(const std::filesystem::path& modelPath)
{
    RenderSys::Scene scene;
    RenderSys::Model model(scene);
    if (!model.load(modelPath))
        return false;
    const uint32_t modelNode = scene.GetSceneGraphTreeNode(scene.m_rootNodeIndex).GetChildren().at(0);

    // The joint buffer that every skinned mesh with instances reads, or null if they differ. Meshes without a skin
    // must have none.
    const auto commonJointBuffer = [&]() {
        std::shared_ptr<RenderSys::Buffer> common;
        bool same = true;
        for (const auto entity : scene.m_Registry.view<RenderSys::MeshComponent, RenderSys::InstanceTagComponent>())
        {
            const auto& meshComponent = scene.m_Registry.get<RenderSys::MeshComponent>(entity);
            for (const auto& resource : meshComponent.m_SubMeshResources)
            {
                const auto buffer = resource->GetBuffer(RenderSys::Resource::SKELETAL_ANIMATION_BUFFER_INDEX);
                if (!meshComponent.m_Mesh->m_meshData->m_isSkinned)
                    same &= !buffer;
                else if (!common)
                    common = buffer;
                else
                    same &= buffer == common;
            }
        }
        return same ? common : nullptr;
    };
    const auto addInstance = [&](uint32_t i) {
        const auto root = scene.AddInstanceOfSubTree(i, Placement(i), modelNode, scene.m_instancedRootNodeIndex);
        scene.Update();
        return root;
    };

    const auto root = addInstance(0);
    const auto first = commonJointBuffer();
    const auto& skeletons = scene.m_Registry.get<RenderSys::AnimatorComponent>(root).GetSkeletons();
    bool ok = Check(skeletons.size() == 1 && skeletons[0].m_jointRanges.size() == 3,
                    "Body and Badge share their joint matrices, Pin and Cap have their own");
    addInstance(1);
    const auto second = commonJointBuffer();
    addInstance(2); // there is now room for 4
    const auto third = commonJointBuffer();
    ok &= Check(first && second && third && first != second && second != third, "every mesh follows when the joint buffer grows");
    scene.AddCopyOfSubTree(0, Placement(3), modelNode, scene.m_instancedRootNodeIndex);
    scene.Update();
    ok &= Check(commonJointBuffer() == third, "a new copy reads the joint buffer that is there");
    return ok;
}

bool RunChecks(const std::filesystem::path& modelPath, const std::filesystem::path& malformedModelPath)
{
    auto renderer = std::make_unique<RenderSys::Renderer3D>();
    renderer->Init();
    bool ok = true;
    {
        RenderSys::Scene scene;
        RenderSys::Model model(scene);
        if (!model.load(modelPath))
            return false;
        SetShaders(*renderer);
        UploadMeshes(*renderer, scene);

        const uint32_t modelNode = scene.GetSceneGraphTreeNode(scene.m_rootNodeIndex).GetChildren().at(0);
        std::vector<entt::entity> roots; // the instances, then the copies
        for (int i = 0; i < kInstances; i++)
            roots.push_back(scene.AddInstanceOfSubTree(i, Placement(i), modelNode, scene.m_instancedRootNodeIndex));
        for (int i = 0; i < kCopies; i++)
            roots.push_back(scene.AddCopyOfSubTree(i, Placement(kInstances + i), modelNode, scene.m_instancedRootNodeIndex));

        ok &= Check(scene.GetAnimationNames(roots[0]) == std::vector<std::string>{"Bend", "Wave"}, "the clips of the joints, and only those");
        ok &= Check(!scene.PlayAnimation(roots[0], "Missing") && !scene.PlayAnimation(entt::null, "Bend") &&
                    !scene.SetAnimationSpeed(roots[0], 2.0f), "an unknown clip, a missing instance and an idle one are refused");

        // What each one plays. The poses expected of them are worked out from this below.
        struct Playing
        {
            const char* clip = "Bend";
            float time = 0.0f, speed = 1.0f;
            bool loop = true;
        };
        std::vector<Playing> playing(roots.size());
        for (size_t i = 0; i < roots.size(); i++)
            playing[i].time = std::fmod(0.137f * i, 2.0f);
        playing[1].clip = nullptr;                // the rest pose
        playing[2] = {"Bend", 1.9f, 1.0f, false}; // reaches the end and holds it
        playing[3] = {"Bend", 0.1f, -1.0f, true}; // wraps around backwards
        playing[4] = {"Bend", 0.8f, 0.0f, true};  // paused
        playing[5] = {"Wave"};
        playing[6] = {"Bend", 0.3f, 2.5f, true};
        playing[kInstances + 1].clip = nullptr;   // a copy in the rest pose
        for (size_t i = 0; i < roots.size(); i++)
            if (playing[i].clip)
                ok &= scene.PlayAnimation(roots[i], playing[i].clip, {playing[i].time, playing[i].speed, playing[i].loop});
        ok &= Check(ok, "every clip starts");

        std::vector<RenderSys::BindGroupLayoutEntry> bindings(1);
        bindings[0].setDefault();
        bindings[0].binding = 0;
        bindings[0].visibility = RenderSys::ShaderStage::Vertex;
        bindings[0].buffer.type = RenderSys::BufferBindingType::Uniform;
        bindings[0].buffer.minBindingSize = sizeof(Uniforms);
        bindings[0].buffer.hasDynamicOffset = false;
        renderer->CreateUniformBuffer(0, sizeof(Uniforms), 1);
        renderer->CreateBindGroup(bindings);
        renderer->CreatePipeline();
        renderer->SetClearColor({0.0f, 0.0f, 0.0f, 1.0f});
        renderer->OnResize(kWidth, kHeight);

        int copies = kCopies;
        const auto checkFrame = [&](float deltaTime, const char* label) {
            for (Playing& p : playing)
            {
                p.time += deltaTime * p.speed;
                p.time = p.loop ? p.time - 2.0f * std::floor(p.time / 2.0f) : std::clamp(p.time, 0.0f, 2.0f);
            }
            ExpectedImage expected;
            for (size_t i = 0; i < roots.size(); i++)
            {
                const bool bends = playing[i].clip && std::string(playing[i].clip) == "Bend";
                expected.AddModel(Placement(static_cast<int>(i)), !playing[i].clip ? Pose{} : bends ? BendPose(playing[i].time) : WavePose());
            }

            scene.Update(deltaTime);
            renderer->BeginFrame();
            renderer->BeginRenderPass();
            const Uniforms uniforms{Projection(), glm::mat4(1.0f), glm::vec3(0.0f), 0.0f};
            renderer->SetUniformBufferData(0, &uniforms, 0);
            renderer->BindResources();
            int draws = 0;
            for (const auto entity : scene.m_Registry.view<RenderSys::MeshComponent, RenderSys::InstanceTagComponent>())
            {
                renderer->RenderMesh(scene.m_Registry.get<RenderSys::MeshComponent>(entity),
                                     scene.m_Registry.get<RenderSys::InstanceTagComponent>(entity).GetInstanceCount());
                draws++;
            }
            renderer->EndRenderPass();
            renderer->EndFrame();
            const bool drawsMatch = draws == kMeshes * (1 + copies); // one draw per mesh for all instances, one per copy
            if (!drawsMatch)
                printf("  %s: %d draws of %d meshes with %d copies\n", label, draws, kMeshes, copies);
            return CheckImage(renderer->GetRenderedImageData(), expected, label) && drawsMatch;
        };

        ok &= checkFrame(0.0f, "start");
        ok &= checkFrame(0.35f, "after 0.35 s");
        ok &= checkFrame(1.4f, "after 1.75 s");

        // Changes while the others go on: one starts, one switches clips, one resumes and one pauses
        playing[1] = {"Bend", 0.6f, 1.0f, true};
        playing[7] = {"Wave"};
        playing[4].speed = 1.0f;
        playing[8].speed = 0.0f;
        ok &= Check(scene.PlayAnimation(roots[1], "Bend", {0.6f}) && scene.PlayAnimation(roots[7], "Wave") &&
                    scene.SetAnimationSpeed(roots[4], 1.0f) && scene.SetAnimationSpeed(roots[8], 0.0f), "changes while playing");
        ok &= checkFrame(0.5f, "after 2.25 s");

        // The pipelines can be made again while the last frame may still use the old ones
        renderer->CreatePipeline();
        ok &= checkFrame(0.25f, "with new pipelines");

        // The first buffer of joint matrices has exactly the size the first frame needed, so these do not fit
        const int added = static_cast<int>(roots.size());
        roots.push_back(scene.AddInstanceOfSubTree(kInstances, Placement(added), modelNode, scene.m_instancedRootNodeIndex));
        roots.push_back(scene.AddCopyOfSubTree(kCopies, Placement(added + 1), modelNode, scene.m_instancedRootNodeIndex));
        copies++;
        playing.push_back({"Bend", 0.9f});
        playing.push_back({"Bend", 1.3f});
        ok &= Check(scene.PlayAnimation(roots[added], "Bend", {0.9f}) && scene.PlayAnimation(roots[added + 1], "Bend", {1.3f}),
                    "an instance and a copy are added");
        ok &= checkFrame(0.2f, "with more instances");

        ok &= CheckJointMatrixBuffer(modelPath);
        ok &= CheckMalformedModel(malformedModelPath);
    }
    renderer->Destroy();
    return ok;
}

} // namespace

int main()
{
    const auto modelPath = std::filesystem::temp_directory_path() / "rendersys_skeletal_animation.gltf";
    const auto bufferPath = std::filesystem::temp_directory_path() / "rendersys_skeletal_animation.bin";
    WriteModel(modelPath, bufferPath);
    const auto malformedModelPath = std::filesystem::temp_directory_path() / "rendersys_malformed_skin.gltf";
    const auto malformedBufferPath = std::filesystem::temp_directory_path() / "rendersys_malformed_skin.bin";
    WriteMalformedModel(malformedModelPath, malformedBufferPath);

    RenderSys::Vulkan::ContextCreateInfo createInfo;
    createInfo.applicationName = "SkeletalAnimation";
    createInfo.validation = true;
    if (!RenderSys::Vulkan::CreateContext(createInfo))
        return EXIT_FAILURE;

    const bool ok = RunChecks(modelPath, malformedModelPath);
    const uint32_t validationErrors = RenderSys::Vulkan::GetValidationErrorCount();
    RenderSys::Vulkan::DestroyContext();
    std::filesystem::remove(modelPath);
    std::filesystem::remove(bufferPath);
    std::filesystem::remove(malformedModelPath);
    std::filesystem::remove(malformedBufferPath);

    printf("skeletal animation %s, validation errors: %u\n", ok ? "matches" : "DIFFERS", validationErrors);
    return ok && validationErrors == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
