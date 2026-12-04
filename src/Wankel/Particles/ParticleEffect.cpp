#include "wkpch.h"
#include "Wankel/Particles/ParticleEffect.h"

#include <algorithm>
#include <cmath>

namespace Wankel {

namespace {

void OrderRange(float& min, float& max, float floor) {
    min = std::max(min, floor);
    max = std::max(max, floor);
    if (min > max)
        std::swap(min, max);
}

} // namespace

FlipbookSample SampleFlipbook(const ParticleFlipbook& flipbook, float age, float lifetime, float t) {
    uint32_t frames = std::max(flipbook.FrameCount, 1u);
    float position;
    bool wraps;
    if (flipbook.Playback == FlipbookPlayback::FixedRate) {
        // The rate curve is integrated over the life, so slowing it holds the frame rather than jumping back.
        float played =
            lifetime > 0.0f ? lifetime * flipbook.RateOverLife.Integral(t) : age * flipbook.RateOverLife.Evaluate(0.0f);
        position = std::max(played, 0.0f) * flipbook.FramesPerSecond;
        wraps = flipbook.Loop;
    } else {
        float whole = flipbook.RateOverLife.Integral(1.0f);
        float progress = whole > 1e-6f ? flipbook.RateOverLife.Integral(t) / whole : t;
        position = std::max(progress, 0.0f) * flipbook.Cycles * (float)frames;
        // A single cycle ends on the last frame instead of wrapping back to the first at t == 1.
        wraps = flipbook.Cycles > 1.0f;
    }
    float last = (float)(frames - 1);
    if (wraps)
        position = std::fmod(position, (float)frames);
    else
        position = std::min(position, last);

    FlipbookSample sample;
    sample.Frame = std::min((uint32_t)position, frames - 1);
    sample.Blend = position - (float)sample.Frame;
    sample.Next = sample.Frame + 1 < frames ? sample.Frame + 1 : (wraps ? 0 : sample.Frame);
    return sample;
}

void ParticleLayer::Validate() {
    ParticleEmission& em = Emission;
    em.Rate = std::max(em.Rate, 0.0f);
    em.StartDelay = std::max(em.StartDelay, 0.0f);
    em.ConeAngleDegrees = std::clamp(em.ConeAngleDegrees, 0.0f, 180.0f);
    em.Radius = std::max(em.Radius, 0.0f);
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
    fb.RateOverLife.Sort();
    Material.TextureScale = glm::max(Material.TextureScale, glm::vec2(0.01f));

    ParticleGradientMap& gm = Material.GradientMap;
    gm.Keys.Sort();
    if (gm.Keys.Keys.size() > ParticleGradientMap::kMaxResolution)
        gm.Keys.Keys.resize(ParticleGradientMap::kMaxResolution);
    gm.Resolution = std::clamp(gm.Resolution, std::max<uint32_t>(2u, (uint32_t)gm.Keys.Keys.size()),
                               ParticleGradientMap::kMaxResolution);

    Material.AlphaMap.ThresholdOverLife.Sort();
    Material.AlphaMap.Softness = std::clamp(Material.AlphaMap.Softness, 0.001f, 1.0f);
    Material.Volume.Slices = std::clamp(Material.Volume.Slices, 1u, 32u);
    Material.Volume.Density = std::max(Material.Volume.Density, 0.0f);
}

} // namespace Wankel
