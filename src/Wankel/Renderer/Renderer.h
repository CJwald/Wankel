#pragma once

#include "DebugDraw.h"
#include "Wankel/Core/Base.h"

#include <glm/glm.hpp>
#include <cstdint>
#include <string>

namespace Wankel {

class Camera;
class Shader;
class Mesh;
class Font;
class Texture;
class OcclusionQuery;
class ChunkGeometryPool;
class SplitChunkGeometryPool;
class ShadowMap;
class RenderTarget;

// Off = today's smooth-interpolated vertex color (see u_VoxelSplitSharpness), zero extra cost.
// CpuSplit = de-indexed split-capable chunk mesh (SplitChunkGeometryPool) + the WA-recovery shader
// path - portable, costs extra vertex data. GpuSplit = hardware fragment-shader-barycentric
// extension - zero extra mesh data, but only usable when IsBarycentricExtensionSupported().
enum class VoxelSplitMode : uint8_t { Off, CpuSplit, GpuSplit };

// How a screen-space draw combines with what's under it. Multiply and Screen expect the shader to output colour
// premultiplied by alpha (they ignore alpha otherwise).
enum class BlendMode : uint8_t { Normal, Additive, Multiply, Screen, Premultiplied };

class Shader;

struct FogSettings {
    glm::vec3 Color = {0.12f, 0.1f, 0.2f};

    float Density = 0.01f;

    // Noise fog
    bool NoiseEnabled = true;
    float NoiseScale = 0.05f;
    glm::vec3 NoiseAxisScale = {1.0f, 1.0f, 1.0f}; // per-axis multiplier on NoiseScale, stretches/squashes the noise
    float NoiseStrength = 0.75f;
    int NoiseOctaves = 4;
    glm::vec3 WindDir = {1.0f, 0.0f, 0.0f};
    float WindSpeed = 0.2f;
};

struct LightSettings {
    // Direction the light travels (points FROM the light TOWARD the scene),
    // e.g. a sun low in the sky to the -X/-Z side.
    glm::vec3 Direction = glm::normalize(glm::vec3(-0.4f, -1.0f, -0.3f));
    glm::vec3 Color = {1.0f, 0.98f, 0.92f};

    float Ambient = 0.25f;
    float Specular = 0.35f; // scales total direct (diffuse + specular) light, not just specular
    glm::vec3 AmbientColor = {1.0f, 0.98f, 0.92f};
};

// Optional directional-light shadow + sky-occlusion inputs for shaders including WankelShaders/shadows.glsl
// (see Renderer::SetShadows). Both maps are ShadowMap depth textures rendered via BeginShadowPass. All
// distances are world units; *DepthRange is each map's far-near span, used to turn them into depth units.
struct ShadowSettings {
    bool SunEnabled = false;
    glm::mat4 SunViewProj {1.0f};
    uint32_t SunTexture = 0;
    float SunDepthRange = 1.0f;
    float DepthBias = 0.05f;
    float NormalBias = 0.15f;
    float PcfRadius = 1.0f; // texels between PCF taps
    int FilterTaps = 9;    // PCF taps per sun/sky lookup: 4 (2x2) or 9 (3x3) - a shader define, so recompiles on change
    float Strength = 1.0f; // 0 = shadows have no effect

    // Top-down depth of the highest surface per XZ: fragments well below it get no sky light (caves).
    bool SkyEnabled = false;
    glm::mat4 SkyViewProj {1.0f};
    uint32_t SkyTexture = 0;
    float SkyDepthRange = 1.0f;
    float SkyFadeDepth = 6.0f;    // depth below the surface over which sky light fades out
    float SkySoftness = 2.0f;     // texels between blur taps
    float SkyNormalOffset = 1.5f; // pushes lookups out along the surface normal so open cliff faces stay lit
    float CaveAmbient = 0.05f;    // fraction of ambient that remains with no sky visibility

    // > 0: shading lookups wrap world Y into [-WorldHalfY, WorldHalfY), for vertically tiled worlds.
    float WorldHalfY = 0.0f;
};

// GPU-ready snapshot of one point light: world position (read from the owning
// entity's Transform) plus the PointLight component's own fields. Built fresh
// each frame by whoever collects <Transform, PointLight> entities (Renderer
// has no ECS knowledge, same separation as Material vs MeshRenderer).
struct PointLightGPU {
    glm::vec3 Position {0.0f};
    glm::vec3 Color {1.0f};
    float Intensity = 1.0f;
    float Radius = 10.0f;
    int Falloff = 0; // LightFalloff
};

static constexpr size_t kMaxPointLights = 8;

// Solid-color, non-textured PBR material (metallic-roughness workflow).
// No UVs/textures in this pass - see Documents/TODO.md for the deferred
// texture-mapped-materials follow-up.
struct Material {
    glm::vec3 Albedo {0.8f, 0.8f, 0.8f};   // base color; also the F0 basis for metals
    float Roughness = 0.5f;                // 0 = mirror-smooth, 1 = fully rough
    float Metallic = 0.0f;                 // 0 = dielectric, 1 = metal
    glm::vec3 Emissive {0.0f, 0.0f, 0.0f}; // added post-lighting; default off, costs nothing unused

    // Multiplies the final fragment alpha (see cube.frag) - 1 = fully opaque (every material that
    // doesn't touch this). No sorted transparent pass; apps draw these after opaque with SetDepthWrite(false),
    // relying on the opaque path's always-on blend state, same tier of
    // transparency the Structure Builder's translucent air markers already get via baked vertex alpha.
    // Appended last so every existing positional Material{...} initializer keeps compiling unchanged.
    float Alpha = 1.0f;

    // Exact equality (not approximate) - used by Renderer::Submit to skip re-uploading material
    // uniforms when consecutive draws share the identical value (e.g. every voxel chunk).
    bool operator==(const Material& other) const {
        return Albedo == other.Albedo && Roughness == other.Roughness && Metallic == other.Metallic &&
               Emissive == other.Emissive && Alpha == other.Alpha;
    }
};

class Renderer {
public:
    static void Init();
    static void Shutdown();

    static void BeginScene(const Camera& camera);
    static void EndScene();

    // Opaque Mesh Pass
    static void Submit(const glm::mat4& transform, const Mesh& mesh, Shader* shader, const Material& material);

    // Draws the same mesh once per entry in instanceOffsets (each a world-space translation added to
    // the vertex position after `transform`, via the aInstanceOffset vertex attribute at location 3 -
    // see cube.vert) in a single glDrawElementsInstanced call, instead of one Submit() per offset.
    static void SubmitInstanced(const glm::mat4& transform, const Mesh& mesh, Shader* shader, const Material& material,
                                const std::vector<glm::vec3>& instanceOffsets);

    // Draws every chunk uploaded via pool.UploadFrameData() in one glMultiDrawElementsIndirect call -
    // see ChunkGeometryPool's own comment. Per-chunk Model/NormalMatrix come from the pool's SSBO
    // (indexed by aChunkIndex in chunk.vert), not a per-draw uniform - shader must be built from
    // chunk.vert (or an equivalent reading the same SSBO layout), not cube.vert.
    static void SubmitIndirect(Shader* shader, const Material& material, const ChunkGeometryPool& pool);

    // Same as above, for the CPU voxel color split-sharpness path's SplitChunkGeometryPool - see
    // that class and SetVoxelSplitMode's own comment.
    static void SubmitIndirect(Shader* shader, const Material& material, const SplitChunkGeometryPool& pool);

    // Occlusion culling - see OcclusionQuery.h. Typical use: BeginOcclusionQuery/EndOcclusionQuery
    // around a cheap proxy draw (DrawOcclusionProxyBox), then in a *later frame* (never the same one -
    // see OcclusionQuery::GetLastIssuedFrame()) BeginConditionalRender/EndConditionalRender around the
    // real draw so the GPU itself skips it if the query found nothing visible - no CPU readback/stall.
    static void SetColorWrite(bool enabled);
    static void BeginOcclusionQuery(const OcclusionQuery& query);
    static void EndOcclusionQuery();
    static void BeginConditionalRender(const OcclusionQuery& query);
    static void EndConditionalRender();

    // Draws a unit cube (local [0,1]^3) transformed by boxModel, as a conservative occlusion-query
    // proxy for a chunk's world-space AABB. Depth test on, depth writes OFF, back-face cull OFF, so
    // the sample count is a stable "is this volume visible" answer regardless of camera angle - unlike
    // testing the chunk's real (possibly sparse / back-facing) triangles. Caller brackets this with
    // SetColorWrite(false) + BeginOcclusionQuery/EndOcclusionQuery.
    static void DrawOcclusionProxyBox(const glm::mat4& boxModel);

    // Debug Pass
    static void SubmitDebugLines(const std::vector<DebugLine>& lines);

    // Gameplay Pass - unlike SubmitDebugLines, always drawn regardless of Renderer::DebugEnabled.
    // For player-facing wireframes (e.g. a voxel targeting highlight) that must be visible in
    // normal play, not just when the debug overlay is toggled on.
    static void SubmitGameplayLines(const std::vector<DebugLine>& lines);

    // Solid (filled) 3D debug geometry - same vertex format/shader/GL objects as SubmitDebugLines,
    // just drawn as GL_TRIANGLES instead of GL_LINES. Same DebugEnabled gating as its line counterpart.
    static void SubmitDebugTriangles(const std::vector<DebugTriangle>& triangles);

    // Solid 3D debug geometry, always drawn regardless of Renderer::DebugEnabled - see
    // SubmitGameplayLines's own comment for why this variant exists (e.g. a selection gizmo that must
    // stay visible independent of the global debug-draw toggle).
    static void SubmitGameplayTriangles(const std::vector<DebugTriangle>& triangles);

    // Screen-space line overlay (pixels, Y-down, origin top-left; DebugLine.P0/P1.z is ignored) -
    // draws immediately, independent of BeginScene/EndScene's 3D camera, same as SubmitText. For
    // simple UI wireframes (e.g. a center-screen crosshair) where a font glyph isn't the right tool.
    static void SubmitScreenLines(const std::vector<DebugLine>& lines, uint32_t screenWidth, uint32_t screenHeight);

    // Screen-space text overlay (pixels, Y-down, origin top-left) - draws
    // immediately, independent of BeginScene/EndScene's 3D camera. Call
    // after EndScene(), same spot the ImGui pass runs.
    static void SubmitText(const std::string& text, const Ref<Font>& font, const glm::vec2& screenPos,
                           uint32_t screenWidth, uint32_t screenHeight, const glm::vec3& color = {1.0f, 1.0f, 1.0f});
    static void SubmitText(const std::string& text, const Ref<Font>& font, const glm::vec2& screenPos,
                           uint32_t screenWidth, uint32_t screenHeight, const glm::vec4& color);

    // A pixel-space quad (Y-down) drawn with the caller's shader, which takes a_Position (location 0, pixels),
    // a_UV (location 1, (0,0) at min, (1,1) at max) and a mat4 u_Projection that this sets. Bind its other
    // uniforms and textures first. Immediate, like SubmitScreenQuad.
    static void SubmitScreenShaderQuad(Shader& shader, const glm::vec2& min, const glm::vec2& max, uint32_t screenWidth,
                                       uint32_t screenHeight);

    // Blend state for the screen-space Submit* calls after it; Normal is the engine's default.
    static void SetBlendMode(BlendMode mode);

    // Screen-space filled rectangle (pixels, Y-down, origin top-left) - same conventions/call timing as
    // SubmitText above. Solid color via `color`/`alpha` (blending is enabled globally in Init(), so
    // alpha < 1 works with no extra state) - for in-game UI panels/buttons that aren't ImGui debug
    // tooling (see MechtrixLayer's Backpack/Pause Menu).
    static void SubmitScreenQuad(const glm::vec2& min, const glm::vec2& max, const glm::vec3& color, float alpha,
                                 uint32_t screenWidth, uint32_t screenHeight);

    // Screen-space filled triangle (pixels, Y-down, origin top-left) - same conventions/call timing/GPU
    // objects as SubmitScreenQuad (a 3-vertex subset of the same buffer), for icons SubmitScreenQuad's
    // axis-aligned rect can't express (e.g. a directional player marker).
    static void SubmitScreenTriangle(const glm::vec2& p0, const glm::vec2& p1, const glm::vec2& p2,
                                     const glm::vec3& color, float alpha, uint32_t screenWidth, uint32_t screenHeight);

    // Screen-space triangle list (3 vertices per triangle) with per-vertex color/alpha interpolated across
    // each triangle, in one draw call - gradients, vignettes, soft shapes. Immediate, like SubmitScreenQuad.
    static void SubmitScreenTriangles(const std::vector<ScreenVertex>& vertices, uint32_t screenWidth,
                                      uint32_t screenHeight);

    // Screen-space textured rectangle (pixels, Y-down), the whole texture stretched to fit, multiplied by
    // tint (alpha included) - overlays, vignettes, splash images. Immediate, like SubmitScreenQuad.
    static void SubmitScreenTexture(const Texture& texture, const glm::vec2& min, const glm::vec2& max,
                                    const glm::vec4& tint, uint32_t screenWidth, uint32_t screenHeight);

    // Gaussian-blurs whatever is already drawn to the bound framebuffer (half-res separable passes, then
    // upsampled back) - e.g. behind a full-screen menu. Immediate, like SubmitScreenQuad; call before drawing the UI.
    static void BlurScreen(uint32_t screenWidth, uint32_t screenHeight, float radius = 1.5f, int iterations = 3);

    // BlurScreen's blur of the bound framebuffer, left in a texture instead of drawn back: sample it at
    // screenUV * UVScale (screenUV (0,0) = bottom-left). Valid until the next blur call.
    struct BlurredScreen {
        uint32_t TextureID = 0;
        glm::vec2 UVScale {1.0f};
    };
    // region (top-left pixels: min x, min y, max x, max y) blurs only that area, enough to sample inside it;
    // the texture outside it is stale.
    static BlurredScreen BlurScreenToTexture(uint32_t screenWidth, uint32_t screenHeight, float radius = 1.5f,
                                             int iterations = 3, const glm::vec4* region = nullptr);

    // Stretches `target`'s color over the whole default framebuffer (linear filter) - e.g. a scene rendered
    // at a lower/higher resolution than the window, before the UI is drawn on top at native resolution.
    static void PresentRenderTarget(const RenderTarget& target, uint32_t screenWidth, uint32_t screenHeight);

    // Clips every subsequent Submit* call (screen-space or 3D) to `min`/`max` (pixels, Y-down,
    // origin top-left - same convention as the screen-space Submit* calls above) until
    // ClearScissorRect() - a thin GL_SCISSOR_TEST wrapper, for UI that needs to cut off content at a
    // panel's own edge (e.g. a partially-visible scrolled row) that plain draw calls can't express on
    // their own. Caller must pair every SetScissorRect with a ClearScissorRect, same discipline as
    // BeginScene/EndScene.
    static void SetScissorRect(const glm::vec2& min, const glm::vec2& max, uint32_t screenWidth, uint32_t screenHeight);
    static void ClearScissorRect();

    // Off while drawing translucent meshes after the opaque ones, so they don't hide what's behind/inside them.
    static void SetDepthWrite(bool enabled);

    static void Draw(const Mesh& mesh);
    static void Clear();
    // True once Init found glClipControl (GL 4.5): camera depth is reversed 0..1 (near = 1, far = 0, GEQUAL),
    // which with a float depth buffer (RenderTarget) keeps precision nearly uniform out to the far plane.
    // Shadow passes keep the classic -1..1 / LEQUAL conventions.
    static bool IsReverseDepth();
    static void OnWindowResize(uint32_t width, uint32_t height);
    static void SetFog(const FogSettings& fog);
    static void SetLight(const LightSettings& light);
    static void SetPointLights(const std::vector<PointLightGPU>& lights);
    static void SetShadows(const ShadowSettings& shadows);

    // Redirects subsequent Submit*/SubmitIndirect draws into `target`'s depth buffer using view/proj in
    // place of the scene camera (pass depth-only shaders). EndShadowPass restores the camera, viewport and
    // framebuffer. cullFrontFaces renders back faces only - fewer self-shadowing artifacts on closed meshes.
    static void BeginShadowPass(const ShadowMap& target, const glm::mat4& view, const glm::mat4& proj,
                                bool cullFrontFaces = false, float slopeBias = 2.0f);
    static void EndShadowPass();

    // Copies the screen's depth buffer as it stands right now into a texture (recreated on resize) and
    // returns its GL name - for effects that read scene depth, e.g. soft particles. Call mid-scene, after
    // the opaque geometry it should see. Sample with texelFetch at gl_FragCoord.xy (no comparison mode).
    static uint32_t CaptureSceneDepth();

    // [0,1], default 0 (unchanged behavior/zero cost): how sharply a marching-cubes terrain
    // triangle's fragment color splits between its two dominant vertex colors instead of smoothly
    // interpolating across the whole triangle. 0 = today's plain smooth blend; 1 = a true hard edge
    // at the 50%-barycentric-weight boundary; in between = the same hard edge with a feathered
    // transition band that narrows as this rises. Only takes effect on draws using a split-capable
    // shader (cube_split.frag/cube_gpu_split.frag) - see SetVoxelSplitMode.
    static void SetVoxelSplitSharpness(float sharpness);

    // Which split implementation is active - see VoxelSplitMode's own comment. Purely informational
    // bookkeeping the caller (MechtrixLayer et al) uses to decide which shader/geometry pool pairing
    // to draw with this frame; Renderer itself doesn't branch on it.
    static void SetVoxelSplitMode(VoxelSplitMode mode);
    static VoxelSplitMode GetVoxelSplitMode();

    // True if a fragment-shader-barycentric extension (GL_ARB/NV/EXT_fragment_shader_barycentric)
    // was found during Init()'s one-time extension scan - gates whether GpuSplit mode/its shader may
    // ever be selected/compiled at all (see cube_gpu_split.frag - compiling it without real support
    // fails outright).
    static bool IsBarycentricExtensionSupported();

    static bool DebugEnabled; // Global toggle
};

} // namespace Wankel
