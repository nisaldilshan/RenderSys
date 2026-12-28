// The per-instance data of a draw (descriptor set 2, filled by RenderSys::InstanceBuffer), and the matrix that takes
// a vertex from its mesh into world space. With SKINNED defined, for meshes that have a skin, that matrix also bends
// the vertex from its bind pose to the instance's own pose. A shader that uses only instanceModelMatrix() can so be
// compiled for both kinds of meshes.

struct InstanceData
{
    mat4 m_ModelMatrix;
    uint m_FirstJointMatrix; // the instance's first matrix in the joint buffer
};

layout(std430, set = 2, binding = 0) readonly buffer InstanceBuffer
{
    InstanceData m_InstanceData[];
} uboInstanced;

#ifdef SKINNED
layout(std430, set = 2, binding = 1) readonly buffer JointBuffer
{
    mat4 m_JointMatrices[];
} jointBuffer;

// After the attributes 0 to 4 that every mesh has (RenderSys::SkinVertex)
layout (location = 5) in uvec4 in_joints;
layout (location = 6) in vec4 in_weights;
#endif

mat4 instanceModelMatrix()
{
    mat4 modelMatrix = uboInstanced.m_InstanceData[gl_InstanceIndex].m_ModelMatrix;
#ifdef SKINNED
    uvec4 joints = uboInstanced.m_InstanceData[gl_InstanceIndex].m_FirstJointMatrix + in_joints;
    mat4 skinMatrix = in_weights.x * jointBuffer.m_JointMatrices[joints.x]
                    + in_weights.y * jointBuffer.m_JointMatrices[joints.y]
                    + in_weights.z * jointBuffer.m_JointMatrices[joints.z]
                    + in_weights.w * jointBuffer.m_JointMatrices[joints.w];
    modelMatrix = modelMatrix * skinMatrix;
#endif
    return modelMatrix;
}
