#include "wkpch.h"
#include "Wankel/Particles/ParticleLibrary.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_map>

namespace Wankel::ParticleLibrary {

using json = nlohmann::json;

namespace {

std::unordered_map<std::string, Ref<ParticleEffect>> s_Cache;

bool IsInline(const json& j) {
    if (!j.is_array())
        return !j.is_object();
    return std::all_of(j.begin(), j.end(), [](const json& e) { return !e.is_object() && IsInline(e); });
}

// Like dump(2), but keeps vectors/curve keys on one line and prints floats at float precision, not 0.60000002384.
void Write(std::ostream& out, const json& j, int indent) {
    if (j.is_number_float()) {
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%.6g", j.get<double>());
        out << buffer;
        if (!std::strpbrk(buffer, ".eEn"))
            out << ".0";
    } else if (IsInline(j) && j.is_array()) {
        out << '[';
        for (size_t i = 0; i < j.size(); i++) {
            if (i > 0)
                out << ", ";
            Write(out, j[i], indent);
        }
        out << ']';
    } else if (j.is_array() || j.is_object()) {
        bool object = j.is_object();
        if (j.empty()) {
            out << (object ? "{}" : "[]");
            return;
        }
        out << (object ? "{\n" : "[\n");
        size_t i = 0;
        for (auto it = j.begin(); it != j.end(); ++it, ++i) {
            out << std::string(indent + 2, ' ');
            if (object)
                out << json(it.key()).dump() << ": ";
            Write(out, *it, indent + 2);
            out << (i + 1 < j.size() ? ",\n" : "\n");
        }
        out << std::string(indent, ' ') << (object ? '}' : ']');
    } else {
        out << j.dump();
    }
}

json Vec(const glm::vec3& v) {
    return json::array({v.x, v.y, v.z});
}
json Vec(const glm::vec2& v) {
    return json::array({v.x, v.y});
}
json Vec(const glm::vec4& v) {
    return json::array({v.x, v.y, v.z, v.w});
}

template <typename T>
void Read(const json& j, const char* key, T& out) {
    if (j.contains(key))
        out = j.at(key).get<T>();
}
void Read(const json& j, const char* key, glm::vec2& out) {
    if (j.contains(key) && j.at(key).is_array() && j.at(key).size() == 2)
        out = {j[key][0].get<float>(), j[key][1].get<float>()};
}
void Read(const json& j, const char* key, glm::vec3& out) {
    if (j.contains(key) && j.at(key).is_array() && j.at(key).size() == 3)
        out = {j[key][0].get<float>(), j[key][1].get<float>(), j[key][2].get<float>()};
}
void Read(const json& j, const char* key, glm::vec4& out) {
    if (j.contains(key) && j.at(key).is_array() && j.at(key).size() == 4)
        out = {j[key][0].get<float>(), j[key][1].get<float>(), j[key][2].get<float>(), j[key][3].get<float>()};
}

// Enums as readable strings - the file stays meaningful (and diffable) without the C++ header at hand.
template <typename E, size_t N>
const char* EnumName(E value, const char* const (&names)[N]) {
    size_t i = (size_t)value;
    return i < N ? names[i] : names[0];
}
template <typename E, size_t N>
void ReadEnum(const json& j, const char* key, E& out, const char* const (&names)[N]) {
    if (!j.contains(key) || !j.at(key).is_string())
        return;
    std::string name = j.at(key).get<std::string>();
    for (size_t i = 0; i < N; i++)
        if (name == names[i])
            out = (E)i;
}

constexpr const char* kShapeNames[] = {"Point", "Cone", "Sphere", "Box"};
constexpr const char* kBlendNames[] = {"Alpha", "Additive"};
constexpr const char* kOrientationNames[] = {"Billboard",   "VelocityAligned", "VelocityStretched", "EmitterAligned",
                                             "AxisAligned", "FacingEmitter",   "FacingAxis"};
constexpr const char* kPlaybackNames[] = {"OverLife", "FixedRate"};
constexpr const char* kAlphaSourceNames[] = {"Texture", "BlackTransparent", "WhiteTransparent"};
constexpr const char* kGradientSourceNames[] = {"Keys", "Texture"};

// Curves/gradients as [[t, v], ...] / [[t, r, g, b, a], ...] - compact and easy to hand-edit.
json CurveJson(const ParticleCurve& curve) {
    json keys = json::array();
    for (const auto& k : curve.Keys)
        keys.push_back({k.Time, k.Value});
    return keys;
}
void ReadCurve(const json& j, const char* key, ParticleCurve& out) {
    if (!j.contains(key) || !j.at(key).is_array())
        return;
    out.Keys.clear();
    for (const json& k : j.at(key))
        if (k.is_array() && k.size() == 2)
            out.Keys.push_back({k[0].get<float>(), k[1].get<float>()});
}
json GradientJson(const ParticleGradient& gradient) {
    json keys = json::array();
    for (const auto& k : gradient.Keys)
        keys.push_back({k.Time, k.Color.r, k.Color.g, k.Color.b, k.Color.a});
    return keys;
}
void ReadGradient(const json& j, const char* key, ParticleGradient& out) {
    if (!j.contains(key) || !j.at(key).is_array())
        return;
    out.Keys.clear();
    for (const json& k : j.at(key))
        if (k.is_array() && k.size() == 5)
            out.Keys.push_back(
                {k[0].get<float>(), {k[1].get<float>(), k[2].get<float>(), k[3].get<float>(), k[4].get<float>()}});
}

json LayerJson(const ParticleLayer& layer) {
    const ParticleEmission& em = layer.Emission;
    const ParticleMotion& mo = layer.Motion;
    const ParticleAppearance& ap = layer.Appearance;
    const ParticleMaterial& ma = layer.Material;
    const ParticleFlipbook& fb = ma.Flipbook;
    return {
        {"Name", layer.Name},
        {"Enabled", layer.Enabled},
        {"Emission",
         {{"Rate", em.Rate},
          {"BurstCount", em.BurstCount},
          {"StartDelay", em.StartDelay},
          {"Shape", EnumName(em.Shape, kShapeNames)},
          {"ConeAngleDegrees", em.ConeAngleDegrees},
          {"Radius", em.Radius},
          {"SurfaceOnly", em.SurfaceOnly},
          {"BoxHalfExtents", Vec(em.BoxHalfExtents)},
          {"LocalOffset", Vec(em.LocalOffset)},
          {"FrameRotation", Vec(em.FrameRotation)},
          {"LifetimeMin", em.LifetimeMin},
          {"LifetimeMax", em.LifetimeMax},
          {"SpeedMin", em.SpeedMin},
          {"SpeedMax", em.SpeedMax},
          {"InheritVelocity", em.InheritVelocity},
          {"AddedVelocity", Vec(em.AddedVelocity)}}},
        {"Motion",
         {{"Gravity", Vec(mo.Gravity)},
          {"Drag", mo.Drag},
          {"TurbulenceStrength", mo.TurbulenceStrength},
          {"TurbulenceFrequency", mo.TurbulenceFrequency},
          {"TurbulenceScroll", mo.TurbulenceScroll}}},
        {"Appearance",
         {{"SizeMin", ap.SizeMin},
          {"SizeMax", ap.SizeMax},
          {"SizeOverLife", CurveJson(ap.SizeOverLife)},
          {"ColorOverLife", GradientJson(ap.ColorOverLife)},
          {"AlphaOverLife", CurveJson(ap.AlphaOverLife)},
          {"BaseRotation", ap.BaseRotation},
          {"StartRotationJitter", ap.StartRotationJitter},
          {"AngularVelocityMin", ap.AngularVelocityMin},
          {"AngularVelocityMax", ap.AngularVelocityMax},
          {"Orientation", EnumName(ap.Orientation, kOrientationNames)},
          {"Aspect", ap.Aspect},
          {"StretchFactor", ap.StretchFactor},
          {"Axis", Vec(ap.Axis)}}},
        {"Material",
         {{"TexturePath", ma.TexturePath},
          {"AtlasRect", Vec(ma.AtlasRect)},
          {"AlphaSource", EnumName(ma.AlphaSource, kAlphaSourceNames)},
          {"TextureOffset", Vec(ma.TextureOffset)},
          {"TextureRotation", ma.TextureRotation},
          {"TextureScale", Vec(ma.TextureScale)},
          {"Blend", EnumName(ma.Blend, kBlendNames)},
          {"EmissiveStrength", ma.EmissiveStrength},
          {"SoftParticles", ma.SoftParticles},
          {"SoftDistance", ma.SoftDistance},
          {"Erosion", ma.Erosion},
          {"ErosionOverLife", CurveJson(ma.ErosionOverLife)},
          {"ErosionSoftness", ma.ErosionSoftness},
          {"Distortion", ma.Distortion},
          {"DistortionStrength", ma.DistortionStrength},
          {"DistortionScale", ma.DistortionScale},
          {"DistortionScroll", ma.DistortionScroll},
          {"Flipbook",
           {{"Enabled", fb.Enabled},
            {"Columns", fb.Columns},
            {"Rows", fb.Rows},
            {"FrameCount", fb.FrameCount},
            {"Playback", EnumName(fb.Playback, kPlaybackNames)},
            {"Cycles", fb.Cycles},
            {"FramesPerSecond", fb.FramesPerSecond},
            {"Loop", fb.Loop},
            {"RandomStartFrame", fb.RandomStartFrame},
            {"RateOverLife", CurveJson(fb.RateOverLife)},
            {"FrameBlend", fb.FrameBlend}}},
          {"GradientMap",
           {{"Enabled", ma.GradientMap.Enabled},
            {"Source", EnumName(ma.GradientMap.Source, kGradientSourceNames)},
            {"TexturePath", ma.GradientMap.TexturePath},
            {"Resolution", ma.GradientMap.Resolution},
            {"Keys", GradientJson(ma.GradientMap.Keys)}}},
          {"AlphaMap",
           {{"Enabled", ma.AlphaMap.Enabled},
            {"TexturePath", ma.AlphaMap.TexturePath},
            {"Invert", ma.AlphaMap.Invert},
            {"ThresholdOverLife", CurveJson(ma.AlphaMap.ThresholdOverLife)},
            {"Softness", ma.AlphaMap.Softness}}},
          {"Volume", {{"Enabled", ma.Volume.Enabled}, {"Slices", ma.Volume.Slices}, {"Density", ma.Volume.Density}}}}},
    };
}

ParticleLayer LayerFromJson(const json& j) {
    ParticleLayer layer;
    Read(j, "Name", layer.Name);
    Read(j, "Enabled", layer.Enabled);

    if (j.contains("Emission")) {
        const json& e = j["Emission"];
        ParticleEmission& em = layer.Emission;
        Read(e, "Rate", em.Rate);
        Read(e, "BurstCount", em.BurstCount);
        Read(e, "StartDelay", em.StartDelay);
        ReadEnum(e, "Shape", em.Shape, kShapeNames);
        Read(e, "ConeAngleDegrees", em.ConeAngleDegrees);
        Read(e, "Radius", em.Radius);
        Read(e, "SurfaceOnly", em.SurfaceOnly);
        Read(e, "BoxHalfExtents", em.BoxHalfExtents);
        Read(e, "LocalOffset", em.LocalOffset);
        Read(e, "FrameRotation", em.FrameRotation);
        Read(e, "LifetimeMin", em.LifetimeMin);
        Read(e, "LifetimeMax", em.LifetimeMax);
        Read(e, "SpeedMin", em.SpeedMin);
        Read(e, "SpeedMax", em.SpeedMax);
        Read(e, "InheritVelocity", em.InheritVelocity);
        Read(e, "AddedVelocity", em.AddedVelocity);
    }
    if (j.contains("Motion")) {
        const json& m = j["Motion"];
        ParticleMotion& mo = layer.Motion;
        Read(m, "Gravity", mo.Gravity);
        Read(m, "Drag", mo.Drag);
        Read(m, "TurbulenceStrength", mo.TurbulenceStrength);
        Read(m, "TurbulenceFrequency", mo.TurbulenceFrequency);
        Read(m, "TurbulenceScroll", mo.TurbulenceScroll);
    }
    if (j.contains("Appearance")) {
        const json& a = j["Appearance"];
        ParticleAppearance& ap = layer.Appearance;
        Read(a, "SizeMin", ap.SizeMin);
        Read(a, "SizeMax", ap.SizeMax);
        ReadCurve(a, "SizeOverLife", ap.SizeOverLife);
        ReadGradient(a, "ColorOverLife", ap.ColorOverLife);
        ReadCurve(a, "AlphaOverLife", ap.AlphaOverLife);
        Read(a, "BaseRotation", ap.BaseRotation);
        Read(a, "StartRotationJitter", ap.StartRotationJitter);
        Read(a, "AngularVelocityMin", ap.AngularVelocityMin);
        Read(a, "AngularVelocityMax", ap.AngularVelocityMax);
        ReadEnum(a, "Orientation", ap.Orientation, kOrientationNames);
        Read(a, "Aspect", ap.Aspect);
        Read(a, "StretchFactor", ap.StretchFactor);
        Read(a, "Axis", ap.Axis);
    }
    if (j.contains("Material")) {
        const json& m = j["Material"];
        ParticleMaterial& ma = layer.Material;
        Read(m, "TexturePath", ma.TexturePath);
        Read(m, "AtlasRect", ma.AtlasRect);
        ReadEnum(m, "AlphaSource", ma.AlphaSource, kAlphaSourceNames);
        Read(m, "TextureOffset", ma.TextureOffset);
        Read(m, "TextureRotation", ma.TextureRotation);
        Read(m, "TextureScale", ma.TextureScale);
        ReadEnum(m, "Blend", ma.Blend, kBlendNames);
        Read(m, "EmissiveStrength", ma.EmissiveStrength);
        Read(m, "SoftParticles", ma.SoftParticles);
        Read(m, "SoftDistance", ma.SoftDistance);
        Read(m, "Erosion", ma.Erosion);
        ReadCurve(m, "ErosionOverLife", ma.ErosionOverLife);
        Read(m, "ErosionSoftness", ma.ErosionSoftness);
        Read(m, "Distortion", ma.Distortion);
        Read(m, "DistortionStrength", ma.DistortionStrength);
        Read(m, "DistortionScale", ma.DistortionScale);
        Read(m, "DistortionScroll", ma.DistortionScroll);
        if (m.contains("Flipbook")) {
            const json& f = m["Flipbook"];
            ParticleFlipbook& fb = ma.Flipbook;
            Read(f, "Enabled", fb.Enabled);
            Read(f, "Columns", fb.Columns);
            Read(f, "Rows", fb.Rows);
            Read(f, "FrameCount", fb.FrameCount);
            float fps = 0.0f;
            Read(f, "FramesPerSecond", fps);
            if (fps > 0.0f)
                fb.FramesPerSecond = fps;
            // Pre-Playback files used FramesPerSecond == 0 to mean "over life".
            fb.Playback = fps > 0.0f ? FlipbookPlayback::FixedRate : FlipbookPlayback::OverLife;
            ReadEnum(f, "Playback", fb.Playback, kPlaybackNames);
            Read(f, "Cycles", fb.Cycles);
            Read(f, "Loop", fb.Loop);
            Read(f, "RandomStartFrame", fb.RandomStartFrame);
            ReadCurve(f, "RateOverLife", fb.RateOverLife);
            Read(f, "FrameBlend", fb.FrameBlend);
        }
        if (m.contains("GradientMap")) {
            const json& g = m["GradientMap"];
            ParticleGradientMap& gm = ma.GradientMap;
            Read(g, "Enabled", gm.Enabled);
            ReadEnum(g, "Source", gm.Source, kGradientSourceNames);
            Read(g, "TexturePath", gm.TexturePath);
            Read(g, "Resolution", gm.Resolution);
            ReadGradient(g, "Keys", gm.Keys);
        }
        if (m.contains("AlphaMap")) {
            const json& a = m["AlphaMap"];
            ParticleAlphaMap& am = ma.AlphaMap;
            Read(a, "Enabled", am.Enabled);
            Read(a, "TexturePath", am.TexturePath);
            Read(a, "Invert", am.Invert);
            ReadCurve(a, "ThresholdOverLife", am.ThresholdOverLife);
            Read(a, "Softness", am.Softness);
        }
        if (m.contains("Volume")) {
            const json& v = m["Volume"];
            Read(v, "Enabled", ma.Volume.Enabled);
            Read(v, "Slices", ma.Volume.Slices);
            Read(v, "Density", ma.Volume.Density);
        }
    }
    return layer;
}

bool ReadFile(const std::string& path, ParticleEffect& out) {
    std::ifstream file(path);
    if (!file) {
        WK_CORE_ERROR("ParticleLibrary - can't open '{0}'", path);
        return false;
    }
    try {
        out = FromJson(json::parse(file));
    } catch (const std::exception& e) {
        WK_CORE_ERROR("ParticleLibrary - failed to parse '{0}': {1}", path, e.what());
        return false;
    }
    out.SourcePath = path;
    return true;
}

} // namespace

json ToJson(const ParticleEffect& effect) {
    json layers = json::array();
    for (const ParticleLayer& layer : effect.Layers)
        layers.push_back(LayerJson(layer));
    return {{"Name", effect.Name}, {"Duration", effect.Duration}, {"Layers", layers}};
}

ParticleEffect FromJson(const json& j) {
    ParticleEffect effect;
    Read(j, "Name", effect.Name);
    Read(j, "Duration", effect.Duration);
    if (j.contains("Layers") && j["Layers"].is_array())
        for (const json& layer : j["Layers"])
            effect.Layers.push_back(LayerFromJson(layer));
    effect.Validate();
    return effect;
}

Ref<ParticleEffect> Load(const std::string& path) {
    auto it = s_Cache.find(path);
    if (it != s_Cache.end())
        return it->second;

    auto effect = CreateRef<ParticleEffect>();
    if (!ReadFile(path, *effect))
        return nullptr; // not cached, so a file fixed on disk loads next time
    s_Cache[path] = effect;
    return effect;
}

bool Save(const ParticleEffect& effect, const std::string& path) {
    std::error_code ec;
    std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (!parent.empty())
        std::filesystem::create_directories(parent, ec);

    std::ofstream file(path);
    if (!file) {
        WK_CORE_ERROR("ParticleLibrary - can't write '{0}'", path);
        return false;
    }
    Write(file, ToJson(effect), 0);
    file << '\n';
    return (bool)file;
}

bool Reload(const std::string& path) {
    auto it = s_Cache.find(path);
    if (it == s_Cache.end())
        return Load(path) != nullptr;

    ParticleEffect fresh;
    if (!ReadFile(path, fresh))
        return false;
    *it->second = std::move(fresh);
    return true;
}

void Forget(const std::string& path) {
    s_Cache.erase(path);
}

void Clear() {
    s_Cache.clear();
}

} // namespace Wankel::ParticleLibrary
