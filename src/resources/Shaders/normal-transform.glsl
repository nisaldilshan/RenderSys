// Transforms a vertex normal by a model matrix. Multiplying by the model matrix itself is only right for rotation and
// uniform scale: under non-uniform scale or shear the normal leans away from the surface. The correct transform is
// the inverse transpose of the upper 3x3. This uses its cofactor matrix instead, which is the inverse transpose times
// the determinant and needs no inverse. The determinant only changes the length, which normalize() removes later, and
// its sign, which is put back so mirrored (negative scale) meshes keep their normals pointing out.
vec3 transformNormal(mat4 modelMatrix, vec3 normal)
{
    mat3 m = mat3(modelMatrix);
    mat3 cofactor = mat3(cross(m[1], m[2]), cross(m[2], m[0]), cross(m[0], m[1]));
    float determinantSign = dot(m[0], cofactor[0]) < 0.0 ? -1.0 : 1.0;
    return cofactor * normal * determinantSign;
}
