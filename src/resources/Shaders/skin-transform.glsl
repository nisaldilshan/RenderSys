// instance-transform.glsl for meshes with a skin: the matrix that bends a vertex from its bind pose to the instance's
// own pose, and then takes it into world space. Only for the "Skinned-Vertex" and "Skinned-Shadow-Vertex" shaders:
// other meshes have neither the joint buffer nor the two vertex attributes.
#include "instance-transform.glsl"

// The matrices of all skinned instances in the scene (RenderSys::JointMatrixBuffer)
layout(std430, set = 2, binding = 1) readonly buffer JointBuffer
{
    mat4 m_JointMatrices[];
} jointBuffer;

// After the attributes 0 to 4 that every mesh has (RenderSys::SkinVertex)
layout (location = 5) in uvec4 in_joints;
layout (location = 6) in vec4 in_weights;

mat4 skinnedModelMatrix()
{
    uvec4 joints = uboInstanced.m_InstanceData[gl_InstanceIndex].m_FirstJointMatrix + in_joints;
    mat4 skinMatrix = in_weights.x * jointBuffer.m_JointMatrices[joints.x]
                    + in_weights.y * jointBuffer.m_JointMatrices[joints.y]
                    + in_weights.z * jointBuffer.m_JointMatrices[joints.z]
                    + in_weights.w * jointBuffer.m_JointMatrices[joints.w];
    return instanceModelMatrix() * skinMatrix;
}
