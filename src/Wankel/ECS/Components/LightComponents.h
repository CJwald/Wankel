#pragma once
#include <glm/glm.hpp>

#include <cstdint>
#include <cstring>

namespace Wankel {

// How a point light dims from its centre to Radius. InverseSquare is windowed to reach 0 at Radius; the others
// are 1 at the centre, so the same Intensity reads brighter.
enum class LightFalloff : uint8_t { InverseSquare, Linear, Smooth, Constant, Inverse, Exponential, Count };

inline constexpr const char* kLightFalloffNames[] = {"InverseSquare", "Linear",  "Smooth",
                                                     "Constant",      "Inverse", "Exponential"};

inline const char* LightFalloffName(LightFalloff falloff) {
    return falloff < LightFalloff::Count ? kLightFalloffNames[(int)falloff] : kLightFalloffNames[0];
}

// The falloff named `name`, or `fallback` when none matches.
inline LightFalloff LightFalloffFromName(const char* name, LightFalloff fallback) {
    for (int i = 0; i < (int)LightFalloff::Count; i++)
        if (std::strcmp(name, kLightFalloffNames[i]) == 0)
            return (LightFalloff)i;
    return fallback;
}

// Emits light from the owning entity's world position in all directions,
// falling off with distance. Pair with Transform (position comes from
// Transform::FinalTransform each frame) - same pairing as MeshRenderer.
struct PointLight {
    glm::vec3 Color = {1.0f, 1.0f, 1.0f};
    float Intensity = 1.0f;
    float Radius = 10.0f; // distance at which attenuation reaches ~0
    LightFalloff Falloff = LightFalloff::InverseSquare;
};

} // namespace Wankel
