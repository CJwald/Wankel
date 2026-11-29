#include "wkpch.h"
#include "Wankel/Particles/ParticleEffect.h"

#include <algorithm>

namespace Wankel {

namespace {

void OrderRange(float& min, float& max, float floor) {
    min = std::max(min, floor);
    max = std::max(max, floor);
    if (min > max)
        std::swap(min, max);
}

} // namespace

uint32_t FlipbookFrame(const ParticleFlipbook& flipbook, float age, float t) {
    uint32_t frames = std::max(flipbook.FrameCount, 1u);
    if (flipbook.Playback == FlipbookPlayback::FixedRate) {
        auto frame = (uint32_t)(age * flipbook.FramesPerSecond);
        return flipbook.Loop ? frame % frames : std::min(frame, frames - 1);
    }
    float position = t * flipbook.Cycles * (float)frames;
    // A single cycle ends on the last frame instead of wrapping back to the first at t == 1.
    if (flipbook.Cycles <= 1.0f)
        return std::min((uint32_t)position, frames - 1);
    return (uint32_t)position % frames;
}

void ParticleLayer::Validate() {
    ParticleEmission& em = Emission;
    em.Rate = std::max(em.Rate, 0.0f);
    em.StartDelay = std::max(em.StartDelay, 0.0f);
    em.ConeAngleDegrees = std::clamp(em.ConeAngleDegrees, 0.0f, 180.0f);
    em.BoxHalfExtents = glm::max(em.BoxHalfExtents, glm::vec3(0.0f));
    OrderRange(em.LifetimeMin, em.LifetimeMax, 0.001f); // a zero lifetime would divide by zero in t = age/life
    OrderRange(em.SpeedMin, em.SpeedMax, 0.0f);

    Motion.Drag = std::max(Motion.Drag, 0.0f);
    Motion.TurbulenceStrength = std::max(Motion.TurbulenceStrength, 0.0f);

    OrderRange(Appearance.SizeMin, Appearance.SizeMax, 0.0f);
    if (Appearance.AngularVelocityMin > Appearance.AngularVelocityMax)
        std::swap(Appearance.AngularVelocityMin, Appearance.AngularVelocityMax);
    Appearance.Aspect = std::max(Appearance.Aspect, 0.01f);
    Appearance.StretchFactor = std::max(Appearance.StretchFactor, 0.0f);
    float axisLength = glm::length(Appearance.Axis);
    Appearance.Axis = axisLength > 1e-5f ? Appearance.Axis / axisLength : glm::vec3(0.0f, 1.0f, 0.0f);
    Appearance.SizeOverLife.Sort();
    Appearance.AlphaOverLife.Sort();
    Appearance.ColorOverLife.Sort();

    ParticleFlipbook& fb = Material.Flipbook;
    fb.Columns = std::max(fb.Columns, 1u);
    fb.Rows = std::max(fb.Rows, 1u);
    fb.FrameCount = std::clamp(fb.FrameCount, 1u, fb.Columns * fb.Rows);
    fb.Cycles = std::max(fb.Cycles, 0.01f);
    fb.FramesPerSecond = std::max(fb.FramesPerSecond, 0.01f);
    Material.EmissiveStrength = std::max(Material.EmissiveStrength, 0.0f);
    Material.SoftDistance = std::max(Material.SoftDistance, 0.01f);
    Material.ErosionSoftness = std::clamp(Material.ErosionSoftness, 0.001f, 1.0f);
    Material.ErosionOverLife.Sort();
    Material.DistortionScale = std::max(Material.DistortionScale, 0.01f);
}

} // namespace Wankel
