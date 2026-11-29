#pragma once

#include <glm/glm.hpp>

namespace Wankel {

struct DebugLine {
    glm::vec3 P0;
    glm::vec3 P1;
    glm::vec3 Color;
};

// Screen-space vertex (pixels, Y-down) with its own color + alpha - see Renderer::SubmitScreenTriangles.
struct ScreenVertex {
    glm::vec2 Position;
    glm::vec4 Color;
};

struct DebugTriangle {
    glm::vec3 P0;
    glm::vec3 P1;
    glm::vec3 P2;
    glm::vec3 Color;
};

} // namespace Wankel
