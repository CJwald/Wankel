#include "wkpch.h"
#include "AssetManager.h"

#include "MeshLoader.h"
#include "Wankel/Renderer/Mesh.h"
#include "Wankel/Renderer/Shader.h"
#include "Wankel/Renderer/Font.h"
#include "Wankel/Audio/AudioClip.h"
#include "Wankel/Renderer/Texture.h"

namespace Wankel {

std::unordered_map<std::string, Ref<Mesh>> AssetManager::s_Meshes;
std::unordered_map<std::string, Ref<Shader>> AssetManager::s_Shaders;
std::unordered_map<std::string, Ref<Font>> AssetManager::s_Fonts;
std::unordered_map<std::string, Ref<AudioClip>> AssetManager::s_AudioClips;
std::unordered_map<std::string, Ref<Texture>> AssetManager::s_Textures;

Ref<Mesh> AssetManager::GetMesh(const std::string& path) {
    auto it = s_Meshes.find(path);
    if (it != s_Meshes.end())
        return it->second;

    // A bad path (empty, missing, unsupported, unreadable) logs once and caches null, like GetFont - callers
    // fall back rather than the whole app aborting on a typo in a data file.
    Ref<Mesh> mesh;
    if (path.empty()) {
        WK_CORE_ERROR("AssetManager: GetMesh called with an empty path");
    } else {
        try {
            mesh = Ref<Mesh>(MeshLoader::Load(path).release());
        } catch (const std::exception& e) {
            WK_CORE_ERROR("AssetManager: failed to load mesh '{0}': {1}", path, e.what());
        }
    }
    s_Meshes[path] = mesh;
    return mesh;
}

Ref<Shader> AssetManager::GetShader(const std::string& vertexPath, const std::string& fragmentPath) {
    std::string key = vertexPath + "|" + fragmentPath;

    auto it = s_Shaders.find(key);
    if (it != s_Shaders.end())
        return it->second;

    Ref<Shader> shader = CreateRef<Shader>(vertexPath, fragmentPath);
    s_Shaders[key] = shader;
    return shader;
}

Ref<Font> AssetManager::GetFont(const std::string& ttfPath, float pixelHeight) {
    std::string key = ttfPath + "@" + std::to_string(pixelHeight);

    auto it = s_Fonts.find(key);
    if (it != s_Fonts.end())
        return it->second;

    try {
        Ref<Font> font = Font::Load(ttfPath, pixelHeight);
        s_Fonts[key] = font;
        return font;
    } catch (const std::exception& e) {
        WK_CORE_ERROR("AssetManager: failed to load font '{0}': {1}", ttfPath, e.what());
        return nullptr;
    }
}

Ref<AudioClip> AssetManager::GetAudioClip(const std::string& path) {
    auto it = s_AudioClips.find(path);
    if (it != s_AudioClips.end())
        return it->second;

    Ref<AudioClip> clip = AudioClip::LoadFromFile(path);
    s_AudioClips[path] = clip;
    return clip;
}

Ref<Texture> AssetManager::GetTexture(const std::string& path) {
    auto it = s_Textures.find(path);
    if (it != s_Textures.end())
        return it->second;

    Ref<Texture> texture = Texture::LoadFromFile(path);
    s_Textures[path] = texture;
    return texture;
}

Ref<Mesh> AssetManager::GetOrCreateMesh(const std::string& key, const std::function<Ref<Mesh>()>& factory) {
    auto it = s_Meshes.find(key);
    if (it != s_Meshes.end())
        return it->second;

    Ref<Mesh> mesh = factory();
    s_Meshes[key] = mesh;
    return mesh;
}

Ref<Mesh> AssetManager::GetMirroredMesh(const std::string& sourcePath, bool mirrorX, bool mirrorY, bool mirrorZ) {
    std::string key = sourcePath + "|mirror:" + (mirrorX ? "1" : "0") + (mirrorY ? "1" : "0") + (mirrorZ ? "1" : "0");

    return GetOrCreateMesh(key, [&]() {
        Ref<Mesh> source = GetMesh(sourcePath);
        return source ? Ref<Mesh>(source->CreateMirrored(mirrorX, mirrorY, mirrorZ).release()) : nullptr;
    });
}

void AssetManager::Clear() {
    s_Meshes.clear();
    s_Shaders.clear();
    s_Fonts.clear();
    s_AudioClips.clear();
    s_Textures.clear();
}

} // namespace Wankel
