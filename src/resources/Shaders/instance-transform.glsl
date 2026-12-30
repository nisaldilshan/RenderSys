// The per-instance data of a draw (descriptor set 2, filled by RenderSys::InstanceBuffer), and the matrix that takes
// a vertex from its mesh into world space. Shaders for meshes with a skin include skin-transform.glsl instead.

struct InstanceData
{
    mat4 m_ModelMatrix;
    uint m_FirstJointMatrix; // the instance's first matrix in the joint buffer, see skin-transform.glsl
};

layout(std430, set = 2, binding = 0) readonly buffer InstanceBuffer
{
    InstanceData m_InstanceData[];
} uboInstanced;

mat4 instanceModelMatrix()
{
    return uboInstanced.m_InstanceData[gl_InstanceIndex].m_ModelMatrix;
}
