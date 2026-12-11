#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Wankel::Math {

// The rotation in a transform matrix that may carry scale (or a mirror): glm::quat_cast assumes an orthonormal
// basis, and on a scaled one returns a wrong rotation that jumps as the matrix turns.
inline glm::quat RotationOf(const glm::mat4& m) {
    glm::vec3 x(m[0]), y(m[1]), z(m[2]);
    float lx = glm::length(x), ly = glm::length(y), lz = glm::length(z);
    if (lx < 1e-8f || ly < 1e-8f || lz < 1e-8f)
        return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    glm::mat3 basis(x / lx, y / ly, z / lz);
    if (glm::determinant(basis) < 0.0f)
        basis[0] = -basis[0]; // a mirror: keep the rotation part
    return glm::normalize(glm::quat_cast(basis));
}

} // namespace Wankel::Math
