#include "wkpch.h"
#include "Renderer.h"
#include "VertexArray.h"
#include "Shader.h"
#include "Camera.h"
#include "Mesh.h"
#include "Buffer.h"
#include "Font.h"
#include "Texture.h"
#include "OcclusionQuery.h"
#include "ChunkGeometryPool.h"
#include "SplitChunkGeometryPool.h"
#include "ShadowMap.h"
#include "RenderTarget.h"
#include "TerrainMaterial.h"

#include "Wankel/Core/Time.h"

#include <glad/gl.h>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cstring>

namespace Wankel {


struct DebugVertex {
    glm::vec3 Position;
    glm::vec3 Color;
};


struct TextVertex {
    glm::vec2 Position;
    glm::vec2 UV;
};


bool Renderer::DebugEnabled = false;


struct RendererData {
    glm::mat4 View;
    glm::mat4 Projection;
    glm::vec3 CameraPos;

    FogSettings Fog;
    LightSettings Light;
    float VoxelSplitSharpness = 0.0f;               // see Renderer::SetVoxelSplitSharpness
    VoxelSplitMode SplitMode = VoxelSplitMode::Off; // see Renderer::SetVoxelSplitMode
    bool BarycentricSupported = false;              // see Renderer::IsBarycentricExtensionSupported, set in Init()
    std::array<PointLightGPU, kMaxPointLights> PointLights;
    int PointLightCount = 0;

    std::vector<DebugVertex> DebugVertices;
    // Same vertex format/shader/GL objects as DebugVertices, drawn every frame regardless of
    // DebugEnabled - see SubmitGameplayLines.
    std::vector<DebugVertex> GameplayLineVertices;
    // Same vertex format/shader/GL objects as DebugVertices, just drawn GL_TRIANGLES instead of
    // GL_LINES - see SubmitDebugTriangles/SubmitGameplayTriangles.
    std::vector<DebugVertex> DebugTriangleVertices;
    std::vector<DebugVertex> GameplayTriangleVertices;
    uint32_t DebugVAO = 0;
    uint32_t DebugVBO = 0;
    Shader* DebugShader = nullptr;

    uint32_t TextVAO = 0;
    uint32_t TextVBO = 0;
    Shader* TextShader = nullptr;

    // Screen-space filled rectangle pass (SubmitScreenQuad) - own shader rather than reusing
    // DebugShader, since its color/alpha are set via uniforms (not per-vertex like DebugVertex), and
    // a shared uniform mutated per-call would otherwise leak into unrelated SubmitDebugLines/
    // SubmitScreenLines draws using the same shader object unless carefully restored every time.
    uint32_t ScreenQuadVAO = 0;
    uint32_t ScreenQuadVBO = 0;
    Shader* ScreenQuadShader = nullptr;

    // SubmitScreenTriangles - per-vertex colored triangle list, grow-only VBO.
    uint32_t ScreenMeshVAO = 0;
    uint32_t ScreenMeshVBO = 0;
    size_t ScreenMeshCapacity = 0;
    Shader* ScreenMeshShader = nullptr;

    // SubmitScreenTexture - one textured quad per call, [position.xy, uv.xy] x 6.
    uint32_t ScreenTextureVAO = 0;
    uint32_t ScreenTextureVBO = 0;
    Shader* ScreenTextureShader = nullptr;

    // BlurScreen - two half-resolution ping-pong targets, grow-only.
    Shader* BlurShader = nullptr;
    uint32_t BlurFBO[2] = {0, 0};
    uint32_t BlurTexture[2] = {0, 0};
    int BlurWidth = 0;
    int BlurHeight = 0;

    // Occlusion-query proxy cube (DrawOcclusionProxyBox) - static geometry, transformed per call.
    uint32_t OcclusionBoxVAO = 0;
    uint32_t OcclusionBoxVBO = 0;
    uint32_t OcclusionBoxIBO = 0;
    Shader* OcclusionBoxShader = nullptr;

    uint32_t InstanceVBO = 0; // shared across every SubmitInstanced call - see Init()

    // Submit() dedup state - reset each BeginScene so a mid-scene SetFog/SetLight change still
    // lands on the next Submit even if the shader/material pointer/value hasn't changed.
    Shader* LastSubmitShader = nullptr;
    Material LastMaterial {};
    bool LastMaterialValid = false;

    ShadowSettings Shadows;
    // 1x1 compare-mode depth textures bound when a map is off, so shadows.glsl's samplers never alias
    // a 2D color texture on another unit (a GL draw-time error) - same reason as TerrainMaterials.
    uint32_t PlaceholderShadowTexture = 0;
    bool InShadowPass = false;
    glm::mat4 SavedView {1.0f};
    glm::mat4 SavedProjection {1.0f};
    int SavedViewport[4] = {0, 0, 0, 0};
    int SavedFramebuffer = 0; // restored by EndShadowPass - the scene may be drawing into an offscreen target

    // CaptureSceneDepth target - a depth texture the size of the viewport plus an FBO to blit into it.
    uint32_t SceneDepthFBO = 0;
    uint32_t SceneDepthTexture = 0;
    int SceneDepthWidth = 0;
    int SceneDepthHeight = 0;
    bool SceneDepthUseCopy = false; // blit rejected (depth formats differ) - copy via glCopyTexSubImage2D
    bool SceneDepthFloat = false;   // allocated as DEPTH32F_STENCIL8, matching a RenderTarget source
};

constexpr uint32_t kSunShadowUnit = 6; // after TerrainMaterials' units 1-5
constexpr uint32_t kSkyShadowUnit = 7;


static RendererData s_Data;
static bool s_ReverseDepth = false;

// Shadow maps keep the classic conventions (their matrices are glm::ortho and the sampling math expects -1..1).
static void UseClassicDepth(bool classic) {
    if (!s_ReverseDepth)
        return;
    glClipControl(GL_LOWER_LEFT, classic ? GL_NEGATIVE_ONE_TO_ONE : GL_ZERO_TO_ONE);
    glClearDepth(classic ? 1.0 : 0.0);
    glDepthFunc(classic ? GL_LEQUAL : GL_GEQUAL);
}
static constexpr size_t kMaxDebugVertices = 65536;
static constexpr size_t kMaxTextVertices = 256 * 6; // 256 glyphs/quads per SubmitText call
static constexpr size_t kMaxInstancesPerDraw =
    4096; // generous headroom over typical simultaneously-visible tile counts

// Static unit cube [0,1]^3, position only - the occlusion-query proxy volume (DrawOcclusionProxyBox).
// Winding is irrelevant: it's drawn with back-face culling disabled.
static constexpr float kUnitCubeVertices[] = {
    0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, // z = 0
    0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f, // z = 1
};
static constexpr uint32_t kUnitCubeIndices[] = {
    0, 1, 2, 2, 3, 0, // z = 0
    4, 5, 6, 6, 7, 4, // z = 1
    0, 4, 7, 7, 3, 0, // x = 0
    1, 5, 6, 6, 2, 1, // x = 1
    0, 1, 5, 5, 4, 0, // y = 0
    3, 2, 6, 6, 7, 3, // y = 1
};


void Renderer::Init() {
    glEnable(GL_DEPTH_TEST);
    // LEQUAL (not the default LESS) so a conditionally-rendered second pass over the same geometry
    // at the same depth (see BeginConditionalRender) doesn't fail its own depth test - see
    // OcclusionQuery.h/the occlusion-culling render-loop comments for why this pairing is needed.
    glDepthFunc(GL_LEQUAL);
    if (GLAD_GL_VERSION_4_5 && glClipControl) {
        glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
        glClearDepth(0.0);
        glDepthFunc(GL_GEQUAL); // the reversed twin of LEQUAL, same reason
        s_ReverseDepth = true;
    }
    WK_CORE_INFO("Renderer: {0} depth", s_ReverseDepth ? "reversed-Z" : "standard");
    glEnable(GL_CULL_FACE);
    //glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    //glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glCullFace(GL_BACK);
    glVertexAttribI4ui(kSurfaceIdLocation, 0, 0, 0, 0); // what a mesh without SurfaceId reads (context state)

    // DEBUG PASS GPU OBJECTS
    glGenVertexArrays(1, &s_Data.DebugVAO);
    glGenBuffers(1, &s_Data.DebugVBO);
    VertexArray::BindID(s_Data.DebugVAO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.DebugVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(DebugVertex) * kMaxDebugVertices, nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(DebugVertex), (void*)offsetof(DebugVertex, Position));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(DebugVertex), (void*)offsetof(DebugVertex, Color));
    s_Data.DebugShader = new Shader("WankelShaders/debug.vert", "WankelShaders/debug.frag");

    // TEXT PASS GPU OBJECTS
    glGenVertexArrays(1, &s_Data.TextVAO);
    glGenBuffers(1, &s_Data.TextVBO);
    VertexArray::BindID(s_Data.TextVAO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.TextVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(TextVertex) * kMaxTextVertices, nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(TextVertex), (void*)offsetof(TextVertex, Position));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(TextVertex), (void*)offsetof(TextVertex, UV));
    s_Data.TextShader = new Shader("WankelShaders/text.vert", "WankelShaders/text.frag");

    // SCREEN QUAD PASS GPU OBJECTS (SubmitScreenQuad) - position-only, 2 triangles (6 verts) per call,
    // color/alpha come from uniforms instead of per-vertex attributes.
    glGenVertexArrays(1, &s_Data.ScreenQuadVAO);
    glGenBuffers(1, &s_Data.ScreenQuadVBO);
    VertexArray::BindID(s_Data.ScreenQuadVAO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.ScreenQuadVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(glm::vec3) * 6, nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);
    s_Data.ScreenQuadShader = new Shader("WankelShaders/screenquad.vert", "WankelShaders/screenquad.frag");

    glGenVertexArrays(1, &s_Data.ScreenMeshVAO);
    glGenBuffers(1, &s_Data.ScreenMeshVBO);
    VertexArray::BindID(s_Data.ScreenMeshVAO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.ScreenMeshVBO);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(ScreenVertex), (void*)offsetof(ScreenVertex, Position));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(ScreenVertex), (void*)offsetof(ScreenVertex, Color));
    s_Data.ScreenMeshShader = new Shader("WankelShaders/screenmesh.vert", "WankelShaders/screenmesh.frag");

    glGenVertexArrays(1, &s_Data.ScreenTextureVAO);
    glGenBuffers(1, &s_Data.ScreenTextureVBO);
    VertexArray::BindID(s_Data.ScreenTextureVAO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.ScreenTextureVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(glm::vec4) * 6, nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(glm::vec4), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(glm::vec4), (void*)(sizeof(float) * 2));
    s_Data.ScreenTextureShader = new Shader("WankelShaders/screentexture.vert", "WankelShaders/screentexture.frag");
    s_Data.BlurShader = new Shader("WankelShaders/blur.vert", "WankelShaders/blur.frag");

    // OCCLUSION PROXY CUBE (DrawOcclusionProxyBox) - a static unit [0,1]^3 box, transformed per call
    // into a chunk's world-space AABB and drawn as a stable occlusion-query proxy volume.
    glGenVertexArrays(1, &s_Data.OcclusionBoxVAO);
    glGenBuffers(1, &s_Data.OcclusionBoxVBO);
    glGenBuffers(1, &s_Data.OcclusionBoxIBO);
    VertexArray::BindID(s_Data.OcclusionBoxVAO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.OcclusionBoxVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(kUnitCubeVertices), kUnitCubeVertices, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(float) * 3, nullptr);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s_Data.OcclusionBoxIBO);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kUnitCubeIndices), kUnitCubeIndices, GL_STATIC_DRAW);
    s_Data.OcclusionBoxShader = new Shader("WankelShaders/occlusionbox.vert", "WankelShaders/occlusionbox.frag");

    // SHARED INSTANCE-OFFSET BUFFER (SubmitInstanced) - re-bound as a per-instance attribute onto
    // whichever mesh VAO is current at draw time, refreshed via glBufferSubData each call, same
    // "allocate once in Init, glBufferSubData per use" pattern as DebugVBO/TextVBO above.
    glGenBuffers(1, &s_Data.InstanceVBO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.InstanceVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(glm::vec3) * kMaxInstancesPerDraw, nullptr, GL_DYNAMIC_DRAW);

    // One-time fragment-shader-barycentric extension scan (glGetStringi is core GL >=3.0, already
    // loaded regardless of glad's zero-extensions generation config - see IsBarycentricExtensionSupported's
    // own comment). ARB is checked first since it's the realistic candidate on this project's Mesa/
    // Intel iris dev hardware; NV/EXT are the original/GLES-oriented variants, checked as a fallback
    // in case either happens to be present instead.
    static constexpr const char* kBarycentricExtensions[] = {
        "GL_ARB_fragment_shader_barycentric",
        "GL_NV_fragment_shader_barycentric",
        "GL_EXT_fragment_shader_barycentric",
    };
    GLint extensionCount = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &extensionCount);
    for (GLint i = 0; i < extensionCount && !s_Data.BarycentricSupported; i++) {
        const char* ext = (const char*)glGetStringi(GL_EXTENSIONS, (GLuint)i);
        if (!ext)
            continue;
        for (const char* candidate : kBarycentricExtensions) {
            if (std::strcmp(ext, candidate) == 0) {
                s_Data.BarycentricSupported = true;
                WK_CORE_INFO("Renderer::Init - found {0}, GPU voxel color split mode available", candidate);
                break;
            }
        }
    }

    TerrainMaterials::Init();

    glGenTextures(1, &s_Data.PlaceholderShadowTexture);
    glBindTexture(GL_TEXTURE_2D, s_Data.PlaceholderShadowTexture);
    const float farDepth = 1.0f;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, 1, 1, 0, GL_DEPTH_COMPONENT, GL_FLOAT, &farDepth);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glBindTexture(GL_TEXTURE_2D, 0);
}


void Renderer::Shutdown() {
    delete s_Data.DebugShader;
    s_Data.DebugShader = nullptr;

    glDeleteBuffers(1, &s_Data.DebugVBO);
    glDeleteVertexArrays(1, &s_Data.DebugVAO);

    delete s_Data.TextShader;
    s_Data.TextShader = nullptr;

    glDeleteBuffers(1, &s_Data.TextVBO);
    glDeleteVertexArrays(1, &s_Data.TextVAO);

    delete s_Data.ScreenQuadShader;
    s_Data.ScreenQuadShader = nullptr;

    glDeleteBuffers(1, &s_Data.ScreenQuadVBO);
    glDeleteVertexArrays(1, &s_Data.ScreenQuadVAO);

    delete s_Data.ScreenMeshShader;
    s_Data.ScreenMeshShader = nullptr;
    glDeleteBuffers(1, &s_Data.ScreenMeshVBO);
    glDeleteVertexArrays(1, &s_Data.ScreenMeshVAO);

    delete s_Data.ScreenTextureShader;
    s_Data.ScreenTextureShader = nullptr;
    glDeleteBuffers(1, &s_Data.ScreenTextureVBO);
    glDeleteVertexArrays(1, &s_Data.ScreenTextureVAO);

    delete s_Data.BlurShader;
    s_Data.BlurShader = nullptr;
    glDeleteFramebuffers(2, s_Data.BlurFBO);
    glDeleteTextures(2, s_Data.BlurTexture);

    delete s_Data.OcclusionBoxShader;
    s_Data.OcclusionBoxShader = nullptr;

    glDeleteBuffers(1, &s_Data.OcclusionBoxIBO);
    glDeleteBuffers(1, &s_Data.OcclusionBoxVBO);
    glDeleteVertexArrays(1, &s_Data.OcclusionBoxVAO);

    glDeleteBuffers(1, &s_Data.InstanceVBO);
    glDeleteTextures(1, &s_Data.PlaceholderShadowTexture);
    glDeleteTextures(1, &s_Data.SceneDepthTexture);
    glDeleteFramebuffers(1, &s_Data.SceneDepthFBO);
    s_Data.SceneDepthTexture = 0;
    s_Data.SceneDepthFBO = 0;
    s_Data.PlaceholderShadowTexture = 0;

    TerrainMaterials::Shutdown();
}


void Renderer::BeginScene(const Camera& camera) {
    s_Data.View = camera.GetViewMatrix();
    s_Data.Projection = camera.GetProjectionMatrix();
    s_Data.CameraPos = camera.GetPosition();
    TerrainMaterials::SyncShaderDefines();
    s_Data.DebugVertices.clear();
    s_Data.GameplayLineVertices.clear();
    s_Data.DebugTriangleVertices.clear();
    s_Data.GameplayTriangleVertices.clear();
    s_Data.LastSubmitShader = nullptr;
    s_Data.LastMaterialValid = false;
}


namespace {

// Shared by both line queues below - same shader/VAO/VBO either way, just a different vertex source.
void FlushLineQueue(const std::vector<DebugVertex>& vertices) {
    if (vertices.empty())
        return;

    size_t vertexCount = vertices.size();
    if (vertexCount > kMaxDebugVertices) {
        WK_CORE_WARNING("Renderer::EndScene - {0} line vertices submitted, truncating to capacity ({1})", vertexCount,
                        kMaxDebugVertices);
        vertexCount = kMaxDebugVertices;
    }

    s_Data.DebugShader->Bind();
    s_Data.DebugShader->SetMat4("view", s_Data.View);
    s_Data.DebugShader->SetMat4("projection", s_Data.Projection);

    VertexArray::BindID(s_Data.DebugVAO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.DebugVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, vertexCount * sizeof(DebugVertex), vertices.data());
    glDisable(GL_CULL_FACE);
    glDrawArrays(GL_LINES, 0, (GLsizei)vertexCount);
    glEnable(GL_CULL_FACE);
}

// Shared by both triangle queues below - same shader/VAO/VBO as FlushLineQueue (identical
// DebugVertex layout), just GL_TRIANGLES instead of GL_LINES. Cull face is disabled around the draw
// so procedurally generated geometry (cones, fans) doesn't need carefully-consistent winding order.
void FlushTriangleQueue(const std::vector<DebugVertex>& vertices) {
    if (vertices.empty())
        return;

    size_t vertexCount = vertices.size();
    if (vertexCount > kMaxDebugVertices) {
        WK_CORE_WARNING("Renderer::EndScene - {0} triangle vertices submitted, truncating to capacity ({1})",
                        vertexCount, kMaxDebugVertices);
        vertexCount = kMaxDebugVertices;
    }

    s_Data.DebugShader->Bind();
    s_Data.DebugShader->SetMat4("view", s_Data.View);
    s_Data.DebugShader->SetMat4("projection", s_Data.Projection);

    VertexArray::BindID(s_Data.DebugVAO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.DebugVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, vertexCount * sizeof(DebugVertex), vertices.data());
    glDisable(GL_CULL_FACE);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)vertexCount);
    glEnable(GL_CULL_FACE);
}

} // namespace

void Renderer::EndScene() {
    // DEBUG PASS - gated, only visible with the "Debug Draw" toggle on.
    if (DebugEnabled) {
        FlushLineQueue(s_Data.DebugVertices);
        FlushTriangleQueue(s_Data.DebugTriangleVertices);
    }

    // GAMEPLAY PASS - always drawn, see SubmitGameplayLines/SubmitGameplayTriangles.
    FlushLineQueue(s_Data.GameplayLineVertices);
    FlushTriangleQueue(s_Data.GameplayTriangleVertices);
}


namespace {

// shadows.glsl inputs - see ShadowSettings. Textures are left alone during a shadow pass, whose own target
// must not be bound for sampling while it's being written.
void UploadShadowUniforms(Shader* shader) {
    const ShadowSettings& sh = s_Data.Shadows;
    shader->SetInt("u_SunShadowMap", (int)kSunShadowUnit);
    shader->SetInt("u_SkyShadowMap", (int)kSkyShadowUnit);
    shader->SetInt("u_SunShadowEnabled", sh.SunEnabled && sh.SunTexture ? 1 : 0);
    shader->SetMat4("u_SunViewProj", sh.SunViewProj);
    shader->SetFloat("u_SunDepthRange", sh.SunDepthRange);
    shader->SetFloat("u_ShadowDepthBias", sh.DepthBias);
    shader->SetFloat("u_ShadowNormalBias", sh.NormalBias);
    shader->SetFloat("u_ShadowPcfRadius", sh.PcfRadius);
    shader->SetFloat("u_ShadowStrength", sh.Strength);
    shader->SetInt("u_SkyOcclusionEnabled", sh.SkyEnabled && sh.SkyTexture ? 1 : 0);
    shader->SetMat4("u_SkyViewProj", sh.SkyViewProj);
    shader->SetFloat("u_SkyDepthRange", sh.SkyDepthRange);
    shader->SetFloat("u_SkyFadeDepth", sh.SkyFadeDepth);
    shader->SetFloat("u_SkySoftness", sh.SkySoftness);
    shader->SetFloat("u_SkyNormalOffset", sh.SkyNormalOffset);
    shader->SetFloat("u_CaveAmbient", sh.CaveAmbient);
    shader->SetFloat("u_WorldHalfY", sh.WorldHalfY);

    if (s_Data.InShadowPass)
        return;
    glActiveTexture(GL_TEXTURE0 + kSunShadowUnit);
    glBindTexture(GL_TEXTURE_2D, sh.SunEnabled && sh.SunTexture ? sh.SunTexture : s_Data.PlaceholderShadowTexture);
    glActiveTexture(GL_TEXTURE0 + kSkyShadowUnit);
    glBindTexture(GL_TEXTURE_2D, sh.SkyEnabled && sh.SkyTexture ? sh.SkyTexture : s_Data.PlaceholderShadowTexture);
    glActiveTexture(GL_TEXTURE0); // every other texture user assumes unit 0 is active
}

// Shared by every draw path (Submit/SubmitInstanced/SubmitIndirect): shader bind + frame-constant
// uniform dedup (view/projection/camera/light/fog/time) + material dedup. Frame-constant uniforms
// only need re-uploading to a given shader once per frame, not once per draw - re-set them only the
// first time this particular shader is used since BeginScene. Material uniforms only need
// re-uploading when they actually differ from the last draw's - e.g. every voxel chunk shares one
// identical Material, so this collapses to one upload total regardless of which draw path is used.
void UploadSharedDrawState(Shader* shader, const Material& material, bool useVertexColor) {
    if (shader != s_Data.LastSubmitShader)
        shader->ApplyGlobalDefines(); // may recompile - must precede this frame's first uniform upload to it
    shader->Bind();                   // no-op if already the current program

    if (shader != s_Data.LastSubmitShader) {
        shader->SetMat4("view", s_Data.View);
        shader->SetMat4("projection", s_Data.Projection);
        shader->SetVec3("u_CameraPos", s_Data.CameraPos);

        shader->SetVec3("u_LightDir", s_Data.Light.Direction);
        shader->SetVec3("u_LightColor", s_Data.Light.Color);
        shader->SetFloat("u_AmbientStrength", s_Data.Light.Ambient);
        shader->SetFloat("u_SpecularStrength", s_Data.Light.Specular);
        shader->SetVec3("u_AmbientColor", s_Data.Light.AmbientColor);
        UploadShadowUniforms(shader);

        shader->SetInt("u_PointLightCount", s_Data.PointLightCount);
        for (int i = 0; i < s_Data.PointLightCount; ++i) {
            std::string prefix = "u_PointLights[" + std::to_string(i) + "].";
            shader->SetVec3(prefix + "Position", s_Data.PointLights[i].Position);
            shader->SetVec3(prefix + "Color", s_Data.PointLights[i].Color);
            shader->SetFloat(prefix + "Intensity", s_Data.PointLights[i].Intensity);
            shader->SetFloat(prefix + "Radius", s_Data.PointLights[i].Radius);
            shader->SetInt(prefix + "Falloff", s_Data.PointLights[i].Falloff);
        }

        shader->SetVec3("u_FogColor", s_Data.Fog.Color);
        shader->SetFloat("u_FogDensity", s_Data.Fog.Density);
        shader->SetFloat("u_Time", (float)Time::GetTime());

        shader->SetFloat("u_FogNoiseScale", s_Data.Fog.NoiseScale);
        shader->SetVec3("u_FogNoiseAxisScale", s_Data.Fog.NoiseAxisScale);
        shader->SetFloat("u_FogNoiseStrength", s_Data.Fog.NoiseStrength);
        shader->SetInt("u_FogNoiseOctaves", s_Data.Fog.NoiseOctaves);
        shader->SetInt("u_FogNoiseEnabled", s_Data.Fog.NoiseEnabled ? 1 : 0);
        shader->SetVec3("u_FogWindDir", s_Data.Fog.WindDir);
        shader->SetFloat("u_FogWindSpeed", s_Data.Fog.WindSpeed);

        // Harmless no-op uniform on a shader that doesn't declare it (e.g. cube.frag) - see
        // SetVoxelSplitSharpness's own comment; only split-capable shaders (cube_split.frag/
        // cube_gpu_split.frag) actually read this.
        shader->SetFloat("u_VoxelSplitSharpness", s_Data.VoxelSplitSharpness);
        TerrainMaterials::UploadUniforms(shader);

        s_Data.LastSubmitShader = shader;
        s_Data.LastMaterialValid = false; // this program hasn't seen a material upload yet this frame
    }

    // Not frame-constant, so not part of the dedup block above - different draw paths can alternate
    // within the same frame using the same shader, so this must be set on every draw, not just the
    // shader's first use this frame. Gates whether the fragment shader multiplies Vertex::Color into
    // the surface color.
    shader->SetInt("u_UseVertexColor", useVertexColor ? 1 : 0);
    if (useVertexColor)
        TerrainMaterials::BindTextures();

    if (!s_Data.LastMaterialValid || !(material == s_Data.LastMaterial)) {
        shader->SetVec3("u_Albedo", material.Albedo);
        shader->SetFloat("u_Roughness", material.Roughness);
        shader->SetFloat("u_Metallic", material.Metallic);
        shader->SetVec3("u_Emissive", material.Emissive);
        shader->SetFloat("u_Alpha", material.Alpha);
        s_Data.LastMaterial = material;
        s_Data.LastMaterialValid = true;
    }
}

// Submit/SubmitInstanced-only: the per-draw `model`/`u_NormalMatrix` uniforms these two paths still
// use (SubmitIndirect instead reads both per-chunk from a SSBO - see ChunkGeometryPool/chunk.vert).
void UploadPerDrawTransform(Shader* shader, const glm::mat4& transform, const Mesh& mesh) {
    // Position-quantized meshes (Mesh's quantizing ctor) store [0,1]-normalized positions - folding
    // the dequantization into `model` here means the vertex shader needs no changes at all;
    // identity ({0,0,0}/{1,1,1}) for a non-quantized mesh, so this is always safe to apply. Must NOT
    // feed into u_NormalMatrix below - that's a packing-artifact correction on position only, not a
    // real transform of the object, and normals are already correct relative to the original
    // (pre-quantization) local space.
    glm::mat4 model = transform * glm::translate(glm::mat4(1.0f), mesh.GetQuantizeMin()) *
                      glm::scale(glm::mat4(1.0f), mesh.GetQuantizeExtent());
    shader->SetMat4("model", model);
    shader->SetMat3("u_NormalMatrix", glm::inverseTranspose(glm::mat3(transform)));
}

} // namespace

void Renderer::SetDepthWrite(bool enabled) {
    glDepthMask(enabled ? GL_TRUE : GL_FALSE);
}

void Renderer::Submit(const glm::mat4& transform, const Mesh& mesh, Shader* shader, const Material& material) {
    UploadSharedDrawState(shader, material, /*useVertexColor=*/false);
    UploadPerDrawTransform(shader, transform, mesh);

    mesh.Bind(); // no-op if already the current VAO

    glDrawElements(GL_TRIANGLES, mesh.GetIndexCount(), GL_UNSIGNED_INT, nullptr);
}

void Renderer::SubmitInstanced(const glm::mat4& transform, const Mesh& mesh, Shader* shader, const Material& material,
                               const std::vector<glm::vec3>& instanceOffsets) {
    if (instanceOffsets.empty())
        return;

    // Exclusively used for voxel terrain today - real per-voxel color (see VoxelMesher) lives in
    // Vertex::Color, so this is the one draw path that wants it multiplied in.
    UploadSharedDrawState(shader, material, /*useVertexColor=*/true);
    UploadPerDrawTransform(shader, transform, mesh);

    mesh.Bind(); // binds this chunk's VAO - the attribute setup below applies to it, not whatever was bound before

    size_t count = instanceOffsets.size();
    if (count > kMaxInstancesPerDraw) {
        WK_CORE_WARNING("Renderer::SubmitInstanced - {0} instances submitted, truncating to capacity ({1})", count,
                        kMaxInstancesPerDraw);
        count = kMaxInstancesPerDraw;
    }

    glBindBuffer(GL_ARRAY_BUFFER, s_Data.InstanceVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, count * sizeof(glm::vec3), instanceOffsets.data());
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);
    glVertexAttribDivisor(3, 1);

    glDrawElementsInstanced(GL_TRIANGLES, mesh.GetIndexCount(), GL_UNSIGNED_INT, nullptr, (GLsizei)count);
}

void Renderer::SubmitIndirect(Shader* shader, const Material& material, const ChunkGeometryPool& pool) {
    uint32_t commandCount = pool.GetLastUploadedCommandCount(); // set by ChunkGeometryPool::UploadFrameData
    if (commandCount == 0)
        return;

    // Per-chunk Model/NormalMatrix come from the pool's SSBO (indexed by aChunkIndex in chunk.vert)
    // instead of a per-draw uniform - see UploadPerDrawTransform, deliberately not called here.
    UploadSharedDrawState(shader, material, /*useVertexColor=*/true);

    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, pool.GetTransformSSBO()); // binding=0, matches chunk.vert
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, pool.GetIndirectBuffer());
    pool.Bind(); // VAO wired to the pool's combined vertex/index/instance buffers

    glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT, nullptr, (GLsizei)commandCount, 0);
}

void Renderer::SubmitIndirect(Shader* shader, const Material& material, const SplitChunkGeometryPool& pool) {
    uint32_t commandCount = pool.GetLastUploadedCommandCount();
    if (commandCount == 0)
        return;

    UploadSharedDrawState(shader, material, /*useVertexColor=*/true);

    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, pool.GetTransformSSBO()); // binding=0, matches chunk_split.vert
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, pool.GetIndirectBuffer());
    pool.Bind();

    glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT, nullptr, (GLsizei)commandCount, 0);
}

void Renderer::DrawOcclusionProxyBox(const glm::mat4& boxModel) {
    s_Data.OcclusionBoxShader->Bind();
    s_Data.OcclusionBoxShader->SetMat4("model", boxModel);
    s_Data.OcclusionBoxShader->SetMat4("view", s_Data.View);
    s_Data.OcclusionBoxShader->SetMat4("projection", s_Data.Projection);

    VertexArray::BindID(s_Data.OcclusionBoxVAO);
    glDepthMask(GL_FALSE);   // proxy must not write depth - a full cube would stomp the depth buffer
    glDisable(GL_CULL_FACE); // register samples regardless of which way the box faces the camera
    glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_INT, nullptr);
    glEnable(GL_CULL_FACE);
    glDepthMask(GL_TRUE);
}


void Renderer::SetColorWrite(bool enabled) {
    glColorMask(enabled, enabled, enabled, enabled);
}

void Renderer::BeginOcclusionQuery(const OcclusionQuery& query) {
    glBeginQuery(GL_ANY_SAMPLES_PASSED, query.GetID());
}

void Renderer::EndOcclusionQuery() {
    glEndQuery(GL_ANY_SAMPLES_PASSED);
}

void Renderer::BeginConditionalRender(const OcclusionQuery& query) {
    // NO_WAIT: if the result isn't ready yet (e.g. a chunk queried for the first time this frame),
    // render anyway rather than stalling for it - safe/conservative, never wrongly hides geometry.
    glBeginConditionalRender(query.GetID(), GL_QUERY_NO_WAIT);
}

void Renderer::EndConditionalRender() {
    glEndConditionalRender();
}


void Renderer::SubmitDebugLines(const std::vector<DebugLine>& lines) {
    if (!DebugEnabled)
        return;

    for (const auto& line : lines) {
        s_Data.DebugVertices.push_back({line.P0, line.Color});
        s_Data.DebugVertices.push_back({line.P1, line.Color});
    }
}

void Renderer::SubmitGameplayLines(const std::vector<DebugLine>& lines) {
    for (const auto& line : lines) {
        s_Data.GameplayLineVertices.push_back({line.P0, line.Color});
        s_Data.GameplayLineVertices.push_back({line.P1, line.Color});
    }
}

void Renderer::SubmitDebugTriangles(const std::vector<DebugTriangle>& triangles) {
    if (!DebugEnabled)
        return;

    for (const auto& tri : triangles) {
        s_Data.DebugTriangleVertices.push_back({tri.P0, tri.Color});
        s_Data.DebugTriangleVertices.push_back({tri.P1, tri.Color});
        s_Data.DebugTriangleVertices.push_back({tri.P2, tri.Color});
    }
}

void Renderer::SubmitGameplayTriangles(const std::vector<DebugTriangle>& triangles) {
    for (const auto& tri : triangles) {
        s_Data.GameplayTriangleVertices.push_back({tri.P0, tri.Color});
        s_Data.GameplayTriangleVertices.push_back({tri.P1, tri.Color});
        s_Data.GameplayTriangleVertices.push_back({tri.P2, tri.Color});
    }
}

void Renderer::SubmitScreenLines(const std::vector<DebugLine>& lines, uint32_t screenWidth, uint32_t screenHeight) {
    if (lines.empty() || screenWidth == 0 || screenHeight == 0)
        return;

    std::vector<DebugVertex> vertices;
    vertices.reserve(lines.size() * 2);
    for (const auto& line : lines) {
        vertices.push_back({line.P0, line.Color});
        vertices.push_back({line.P1, line.Color});
    }

    size_t vertexCount = vertices.size();
    if (vertexCount > kMaxDebugVertices) {
        WK_CORE_WARNING("Renderer::SubmitScreenLines - {0} vertices submitted, truncating to capacity ({1})",
                        vertexCount, kMaxDebugVertices);
        vertexCount = kMaxDebugVertices;
    }

    // Same DebugVAO/DebugVBO/DebugShader as the 3D line queues, just fed an orthographic pixel-space
    // projection and an identity view instead - reuses the shader's `projection * view * position`
    // transform for 2D screen space rather than adding a second shader/GL object set.
    glm::mat4 projection = glm::ortho(0.0f, (float)screenWidth, (float)screenHeight, 0.0f);

    s_Data.DebugShader->Bind();
    s_Data.DebugShader->SetMat4("view", glm::mat4(1.0f));
    s_Data.DebugShader->SetMat4("projection", projection);

    VertexArray::BindID(s_Data.DebugVAO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.DebugVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, vertexCount * sizeof(DebugVertex), vertices.data());

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDrawArrays(GL_LINES, 0, (GLsizei)vertexCount);
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
}


void Renderer::SubmitText(const std::string& text, const Ref<Font>& font, const glm::vec2& screenPos,
                          uint32_t screenWidth, uint32_t screenHeight, const glm::vec3& color) {
    SubmitText(text, font, screenPos, screenWidth, screenHeight, glm::vec4(color, 1.0f));
}

void Renderer::SubmitText(const std::string& text, const Ref<Font>& font, const glm::vec2& screenPos,
                          uint32_t screenWidth, uint32_t screenHeight, const glm::vec4& color) {
    if (!font || text.empty() || color.a <= 0.0f)
        return;

    // A 0-sized viewport (e.g. a minimized/iconified window - GLFW commonly
    // reports a 0x0 framebuffer in that state) would make glm::ortho divide
    // by (right-left)/(top-bottom) == 0, injecting Inf/NaN into the
    // projection matrix uploaded below.
    if (screenWidth == 0 || screenHeight == 0)
        return;

    std::vector<GlyphQuad> quads;
    font->BuildQuads(text, screenPos, quads);

    if (quads.empty())
        return;

    std::vector<TextVertex> vertices;
    vertices.reserve(quads.size() * 6);

    for (const auto& q : quads) {
        TextVertex v0 {{q.Min.x, q.Min.y}, {q.UVMin.x, q.UVMin.y}};
        TextVertex v1 {{q.Max.x, q.Min.y}, {q.UVMax.x, q.UVMin.y}};
        TextVertex v2 {{q.Max.x, q.Max.y}, {q.UVMax.x, q.UVMax.y}};
        TextVertex v3 {{q.Min.x, q.Max.y}, {q.UVMin.x, q.UVMax.y}};

        vertices.push_back(v0);
        vertices.push_back(v1);
        vertices.push_back(v2);

        vertices.push_back(v0);
        vertices.push_back(v2);
        vertices.push_back(v3);
    }

    size_t vertexCount = vertices.size();
    if (vertexCount > kMaxTextVertices) {
        WK_CORE_WARNING("Renderer::SubmitText - {0} vertices submitted, truncating to capacity ({1})", vertexCount,
                        kMaxTextVertices);
        vertexCount = kMaxTextVertices;
    }

    glm::mat4 projection = glm::ortho(0.0f, (float)screenWidth, (float)screenHeight, 0.0f);

    s_Data.TextShader->Bind();
    s_Data.TextShader->SetMat4("u_Projection", projection);
    s_Data.TextShader->SetVec3("u_Color", glm::vec3(color));
    s_Data.TextShader->SetFloat("u_Alpha", color.a);
    font->GetAtlasTexture()->Bind(0);
    s_Data.TextShader->SetInt("u_FontAtlas", 0);

    VertexArray::BindID(s_Data.TextVAO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.TextVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, vertexCount * sizeof(TextVertex), vertices.data());

    // Screen-space overlay - not part of the depth-tested 3D scene, and the
    // ortho projection's Y-flip (screen Y-down -> NDC Y-up) makes the quad
    // winding come out clockwise in the final rasterized image, so it's
    // back-face culled under the engine's default GL_CULL_FACE/GL_BACK -
    // disable culling for this pass, there's no "back side" of 2D text
    // that should ever be culled anyway.
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)vertexCount);
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
}


void Renderer::SubmitScreenQuad(const glm::vec2& min, const glm::vec2& max, const glm::vec3& color, float alpha,
                                uint32_t screenWidth, uint32_t screenHeight) {
    // Same 0x0-framebuffer guard as SubmitText - see its own comment.
    if (screenWidth == 0 || screenHeight == 0)
        return;

    glm::vec3 vertices[6] = {
        {min.x, min.y, 0.0f}, {max.x, min.y, 0.0f}, {max.x, max.y, 0.0f},
        {min.x, min.y, 0.0f}, {max.x, max.y, 0.0f}, {min.x, max.y, 0.0f},
    };

    glm::mat4 projection = glm::ortho(0.0f, (float)screenWidth, (float)screenHeight, 0.0f);

    s_Data.ScreenQuadShader->Bind();
    s_Data.ScreenQuadShader->SetMat4("view", glm::mat4(1.0f));
    s_Data.ScreenQuadShader->SetMat4("projection", projection);
    s_Data.ScreenQuadShader->SetVec3("u_Color", color);
    s_Data.ScreenQuadShader->SetFloat("u_Alpha", alpha);

    VertexArray::BindID(s_Data.ScreenQuadVAO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.ScreenQuadVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);

    // Screen-space overlay, same reasoning as SubmitText's own comment: the ortho Y-flip makes this
    // quad's winding come out clockwise, which would otherwise be back-face culled.
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
}


// The blur passes shared by BlurScreen and BlurScreenToTexture: the bound framebuffer, downsampled and blurred into
// BlurTexture[0]. Leaves the blur shader and screen VAO bound and the GL state BlurScreen restores.
static glm::vec2 RunBlurPasses(uint32_t screenWidth, uint32_t screenHeight, float radius, int iterations, GLint& source,
                               GLint* viewport, const glm::vec4* region = nullptr) {
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &source);
    glGetIntegerv(GL_VIEWPORT, viewport);

    int width = std::max((int)screenWidth / 2, 1), height = std::max((int)screenHeight / 2, 1);
    if (!s_Data.BlurFBO[0] || width > s_Data.BlurWidth || height > s_Data.BlurHeight) {
        s_Data.BlurWidth = std::max(width, s_Data.BlurWidth);
        s_Data.BlurHeight = std::max(height, s_Data.BlurHeight);
        if (!s_Data.BlurFBO[0]) {
            glGenFramebuffers(2, s_Data.BlurFBO);
            glGenTextures(2, s_Data.BlurTexture);
        }
        for (int i = 0; i < 2; i++) {
            glBindTexture(GL_TEXTURE_2D, s_Data.BlurTexture[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, s_Data.BlurWidth, s_Data.BlurHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                         nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_FRAMEBUFFER, s_Data.BlurFBO[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_Data.BlurTexture[i], 0);
        }
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    // Downsample the screen into target 0 (linear blit = a free 2x box filter). Blits obey the scissor test.
    GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
    GLint scissorBox[4];
    glGetIntegerv(GL_SCISSOR_BOX, scissorBox);
    glDisable(GL_SCISSOR_TEST);
    if (region) {
        // Each pass reads 4 taps of `radius` texels either way, so stale texels outside this box reach in at most
        // that far per pass: padding by the total keeps the region itself clean.
        int reach = (int)std::ceil(4.0f * radius * (float)iterations) + 2;
        int x0 = (int)std::floor(region->x * 0.5f) - reach;
        int x1 = (int)std::ceil(region->z * 0.5f) + reach;
        int y0 = (int)std::floor(((float)screenHeight - region->w) * 0.5f) - reach; // GL is bottom-left
        int y1 = (int)std::ceil(((float)screenHeight - region->y) * 0.5f) + reach;
        x0 = std::clamp(x0, 0, width);
        x1 = std::clamp(x1, 0, width);
        y0 = std::clamp(y0, 0, height);
        y1 = std::clamp(y1, 0, height);
        glEnable(GL_SCISSOR_TEST);
        glScissor(x0, y0, std::max(x1 - x0, 0), std::max(y1 - y0, 0));
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)source);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_Data.BlurFBO[0]);
    glBlitFramebuffer(0, 0, (GLint)screenWidth, (GLint)screenHeight, 0, 0, width, height, GL_COLOR_BUFFER_BIT,
                      GL_LINEAR);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    s_Data.BlurShader->Bind();
    s_Data.BlurShader->SetInt("u_Texture", 0);
    glActiveTexture(GL_TEXTURE0);
    VertexArray::BindID(s_Data.ScreenQuadVAO); // core profile needs a bound VAO; the shader reads no attributes

    // Targets are allocated grow-only, so UVs only span the used width x height corner.
    glm::vec2 uvScale = {(float)width / (float)s_Data.BlurWidth, (float)height / (float)s_Data.BlurHeight};
    auto pass = [&](int from, int to, glm::vec2 axis) {
        glBindFramebuffer(GL_FRAMEBUFFER, s_Data.BlurFBO[to]);
        glViewport(0, 0, width, height);
        glBindTexture(GL_TEXTURE_2D, s_Data.BlurTexture[from]);
        glm::vec2 step = axis * radius / glm::vec2((float)s_Data.BlurWidth, (float)s_Data.BlurHeight);
        s_Data.BlurShader->SetVec3("u_Step", {step, 0.0f});
        s_Data.BlurShader->SetVec3("u_UVScale", {uvScale, 0.0f});
        glDrawArrays(GL_TRIANGLES, 0, 3);
    };
    for (int i = 0; i < iterations; i++) {
        pass(0, 1, {1.0f, 0.0f});
        pass(1, 0, {0.0f, 1.0f});
    }
    glScissor(scissorBox[0], scissorBox[1], scissorBox[2], scissorBox[3]);
    if (scissor)
        glEnable(GL_SCISSOR_TEST);
    else
        glDisable(GL_SCISSOR_TEST);
    return uvScale;
}

void Renderer::BlurScreen(uint32_t screenWidth, uint32_t screenHeight, float radius, int iterations) {
    if (screenWidth == 0 || screenHeight == 0 || iterations <= 0)
        return;
    GLint source = 0;
    GLint viewport[4];
    glm::vec2 uvScale = RunBlurPasses(screenWidth, screenHeight, radius, iterations, source, viewport);

    // Upsample the result back over the source framebuffer.
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)source);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glBindTexture(GL_TEXTURE_2D, s_Data.BlurTexture[0]);
    s_Data.BlurShader->SetVec3("u_Step", glm::vec3(0.0f));
    s_Data.BlurShader->SetVec3("u_UVScale", {uvScale, 0.0f});
    glDrawArrays(GL_TRIANGLES, 0, 3);

    glBindTexture(GL_TEXTURE_2D, 0);
    glEnable(GL_BLEND);
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
}

Renderer::BlurredScreen Renderer::BlurScreenToTexture(uint32_t screenWidth, uint32_t screenHeight, float radius,
                                                      int iterations, const glm::vec4* region) {
    if (screenWidth == 0 || screenHeight == 0 || iterations <= 0)
        return {};
    GLint source = 0;
    GLint viewport[4];
    glm::vec2 uvScale = RunBlurPasses(screenWidth, screenHeight, radius, iterations, source, viewport, region);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)source);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glBindTexture(GL_TEXTURE_2D, 0);
    glEnable(GL_BLEND);
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
    return {s_Data.BlurTexture[0], uvScale};
}

void Renderer::SubmitScreenShaderQuad(Shader& shader, const glm::vec2& min, const glm::vec2& max,
                                      uint32_t screenWidth, uint32_t screenHeight) {
    if (screenWidth == 0 || screenHeight == 0)
        return;
    // UV (0,0) at min (top-left), (1,1) at max.
    const glm::vec4 vertices[6] = {{min.x, min.y, 0.0f, 0.0f}, {max.x, min.y, 1.0f, 0.0f}, {max.x, max.y, 1.0f, 1.0f},
                                   {min.x, min.y, 0.0f, 0.0f}, {max.x, max.y, 1.0f, 1.0f}, {min.x, max.y, 0.0f, 1.0f}};
    VertexArray::BindID(s_Data.ScreenTextureVAO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.ScreenTextureVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);
    shader.Bind();
    shader.SetMat4("u_Projection", glm::ortho(0.0f, (float)screenWidth, (float)screenHeight, 0.0f));
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
}

void Renderer::SetBlendMode(BlendMode mode) {
    glBlendEquation(GL_FUNC_ADD);
    switch (mode) {
        case BlendMode::Additive:
            glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            break;
        case BlendMode::Multiply: // dst * mix(1, src, srcAlpha)
            glBlendFuncSeparate(GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
            break;
        case BlendMode::Screen:
            glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_COLOR, GL_ZERO, GL_ONE);
            break;
        case BlendMode::Premultiplied:
            glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            break;
        default:
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            break;
    }
}



void Renderer::SubmitScreenTriangle(const glm::vec2& p0, const glm::vec2& p1, const glm::vec2& p2,
                                    const glm::vec3& color, float alpha, uint32_t screenWidth, uint32_t screenHeight) {
    // Same 0x0-framebuffer guard as SubmitScreenQuad - see its own comment.
    if (screenWidth == 0 || screenHeight == 0)
        return;

    glm::vec3 vertices[3] = {{p0.x, p0.y, 0.0f}, {p1.x, p1.y, 0.0f}, {p2.x, p2.y, 0.0f}};

    glm::mat4 projection = glm::ortho(0.0f, (float)screenWidth, (float)screenHeight, 0.0f);

    // Reuses SubmitScreenQuad's GPU objects (ScreenQuadVAO/VBO/Shader) - the VBO is already sized for
    // 6 vertices, so 3 fit with no reallocation, and the shader takes color/alpha as uniforms rather
    // than per-vertex attributes, so nothing about it is quad-specific.
    s_Data.ScreenQuadShader->Bind();
    s_Data.ScreenQuadShader->SetMat4("view", glm::mat4(1.0f));
    s_Data.ScreenQuadShader->SetMat4("projection", projection);
    s_Data.ScreenQuadShader->SetVec3("u_Color", color);
    s_Data.ScreenQuadShader->SetFloat("u_Alpha", alpha);

    VertexArray::BindID(s_Data.ScreenQuadVAO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.ScreenQuadVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);

    // Screen-space overlay, same reasoning as SubmitScreenQuad's own comment: the ortho Y-flip makes
    // this triangle's winding come out clockwise, which would otherwise be back-face culled.
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
}

void Renderer::SubmitScreenTriangles(const std::vector<ScreenVertex>& vertices, uint32_t screenWidth,
                                     uint32_t screenHeight) {
    if (screenWidth == 0 || screenHeight == 0 || vertices.size() < 3)
        return;

    VertexArray::BindID(s_Data.ScreenMeshVAO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.ScreenMeshVBO);
    size_t bytes = vertices.size() * sizeof(ScreenVertex);
    if (bytes > s_Data.ScreenMeshCapacity) {
        s_Data.ScreenMeshCapacity = bytes * 2;
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)s_Data.ScreenMeshCapacity, nullptr, GL_DYNAMIC_DRAW);
    }
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, vertices.data());

    s_Data.ScreenMeshShader->Bind();
    s_Data.ScreenMeshShader->SetMat4("projection", glm::ortho(0.0f, (float)screenWidth, (float)screenHeight, 0.0f));

    // Same overlay state as SubmitScreenTriangle: no depth, no culling (winding is caller-defined).
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)(vertices.size() / 3 * 3));
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
}

void Renderer::SubmitScreenTexture(const Texture& texture, const glm::vec2& min, const glm::vec2& max,
                                   const glm::vec4& tint, uint32_t screenWidth, uint32_t screenHeight) {
    if (screenWidth == 0 || screenHeight == 0)
        return;

    // Textures load flipped (Texture::LoadFromFile), so v = 1 is the image's top row.
    const glm::vec4 vertices[6] = {{min.x, min.y, 0.0f, 1.0f}, {max.x, min.y, 1.0f, 1.0f}, {max.x, max.y, 1.0f, 0.0f},
                                   {min.x, min.y, 0.0f, 1.0f}, {max.x, max.y, 1.0f, 0.0f}, {min.x, max.y, 0.0f, 0.0f}};
    VertexArray::BindID(s_Data.ScreenTextureVAO);
    glBindBuffer(GL_ARRAY_BUFFER, s_Data.ScreenTextureVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);

    texture.Bind(0);
    s_Data.ScreenTextureShader->Bind();
    s_Data.ScreenTextureShader->SetMat4("projection", glm::ortho(0.0f, (float)screenWidth, (float)screenHeight, 0.0f));
    s_Data.ScreenTextureShader->SetInt("u_Texture", 0);
    s_Data.ScreenTextureShader->SetVec3("u_Tint", glm::vec3(tint));
    s_Data.ScreenTextureShader->SetFloat("u_Alpha", tint.a);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
}


void Renderer::PresentRenderTarget(const RenderTarget& target, uint32_t screenWidth, uint32_t screenHeight) {
    GLint previousRead = 0, previousDraw = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousRead);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDraw);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, target.GetFramebufferID());
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, (GLint)target.GetWidth(), (GLint)target.GetHeight(), 0, 0, (GLint)screenWidth,
                      (GLint)screenHeight, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)previousRead);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)previousDraw);
}

void Renderer::SetScissorRect(const glm::vec2& min, const glm::vec2& max, uint32_t screenWidth, uint32_t screenHeight) {
    if (screenWidth == 0 || screenHeight == 0)
        return;

    glEnable(GL_SCISSOR_TEST);

    // glScissor's origin is bottom-left; every screen-space Submit* here is authored top-left/Y-down
    // (see SubmitScreenQuad's own comment) - flip before handing off, clamped to the framebuffer so an
    // out-of-range rect (e.g. a panel partly above the screen) can't pass GL a negative width/height.
    float x = glm::clamp(min.x, 0.0f, (float)screenWidth);
    float yTop = glm::clamp(min.y, 0.0f, (float)screenHeight);
    float yBottom = glm::clamp(max.y, 0.0f, (float)screenHeight);
    float w = glm::clamp(max.x, 0.0f, (float)screenWidth) - x;
    float h = yBottom - yTop;

    glScissor((GLint)x, (GLint)((float)screenHeight - yBottom), (GLsizei)w, (GLsizei)h);
}

void Renderer::ClearScissorRect() {
    glDisable(GL_SCISSOR_TEST);
}

void Renderer::Draw(const Mesh& mesh) {
    mesh.Bind();
    glDrawElements(GL_TRIANGLES, mesh.GetIndexCount(), GL_UNSIGNED_INT, nullptr);
}


void Renderer::Clear() {
    const auto& fog = s_Data.Fog;

    glClearColor(fog.Color.r, fog.Color.g, fog.Color.b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}


bool Renderer::IsReverseDepth() {
    return s_ReverseDepth;
}

void Renderer::OnWindowResize(uint32_t width, uint32_t height) {
    glViewport(0, 0, width, height);
}

void Renderer::SetFog(const FogSettings& fog) {
    s_Data.Fog = fog;
}

void Renderer::SetLight(const LightSettings& light) {
    s_Data.Light = light;
}

void Renderer::SetShadows(const ShadowSettings& shadows) {
    s_Data.Shadows = shadows;
    Shader::SetGlobalDefine("SHADOW_FILTER_TAPS", shadows.FilterTaps >= 9 ? 9 : 4);
    s_Data.LastSubmitShader = nullptr; // re-upload on each shader's next draw
}

void Renderer::BeginShadowPass(const ShadowMap& target, const glm::mat4& view, const glm::mat4& proj,
                               bool cullFrontFaces, float slopeBias) {
    if (!s_Data.InShadowPass) {
        s_Data.SavedView = s_Data.View;
        s_Data.SavedProjection = s_Data.Projection;
        glGetIntegerv(GL_VIEWPORT, s_Data.SavedViewport);
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &s_Data.SavedFramebuffer);
    }
    s_Data.InShadowPass = true;
    s_Data.View = view;
    s_Data.Projection = proj;
    s_Data.LastSubmitShader = nullptr;
    s_Data.LastMaterialValid = false;

    glBindFramebuffer(GL_FRAMEBUFFER, target.GetFramebufferID());
    glViewport(0, 0, (GLsizei)target.GetResolution(), (GLsizei)target.GetResolution());
    UseClassicDepth(true);
    glClear(GL_DEPTH_BUFFER_BIT);
    glCullFace(cullFrontFaces ? GL_FRONT : GL_BACK);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(slopeBias, 1.0f);
}

uint32_t Renderer::CaptureSceneDepth() {
    GLint viewport[4];
    glGetIntegerv(GL_VIEWPORT, viewport);
    int width = viewport[2], height = viewport[3];
    if (width <= 0 || height <= 0)
        return 0;
    // Captures from whatever is bound: the screen, or a RenderTarget such as an editor preview.
    GLint source = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &source);

    // A depth blit needs matching formats: the screen is D24S8, a RenderTarget is DEPTH32F_STENCIL8.
    GLint componentType = GL_UNSIGNED_NORMALIZED;
    if (source != 0)
        glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                              GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &componentType);
    bool floatDepth = componentType == GL_FLOAT;

    // Grow-only, so alternating between the screen and a smaller preview target doesn't reallocate every frame.
    if (!s_Data.SceneDepthTexture || width > s_Data.SceneDepthWidth || height > s_Data.SceneDepthHeight ||
        floatDepth != s_Data.SceneDepthFloat) {
        int allocWidth = std::max(width, s_Data.SceneDepthWidth);
        int allocHeight = std::max(height, s_Data.SceneDepthHeight);
        if (!s_Data.SceneDepthFBO)
            glGenFramebuffers(1, &s_Data.SceneDepthFBO);
        if (s_Data.SceneDepthTexture)
            glDeleteTextures(1, &s_Data.SceneDepthTexture);
        glGenTextures(1, &s_Data.SceneDepthTexture);
        glBindTexture(GL_TEXTURE_2D, s_Data.SceneDepthTexture);
        if (floatDepth)
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH32F_STENCIL8, allocWidth, allocHeight, 0, GL_DEPTH_STENCIL,
                         GL_FLOAT_32_UNSIGNED_INT_24_8_REV, nullptr);
        else
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, allocWidth, allocHeight, 0, GL_DEPTH_STENCIL,
                         GL_UNSIGNED_INT_24_8, nullptr);
        s_Data.SceneDepthFloat = floatDepth;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, s_Data.SceneDepthFBO);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, s_Data.SceneDepthTexture, 0);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)source);
        glBindTexture(GL_TEXTURE_2D, 0);
        s_Data.SceneDepthWidth = allocWidth;
        s_Data.SceneDepthHeight = allocHeight;
    }

    if (!s_Data.SceneDepthUseCopy) {
        while (glGetError() != GL_NO_ERROR) {
        } // so a stale error isn't mistaken for the blit failing
        glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)source);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_Data.SceneDepthFBO);
        glBlitFramebuffer(viewport[0], viewport[1], viewport[0] + width, viewport[1] + height, 0, 0, width, height,
                          GL_DEPTH_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)source);
        if (glGetError() != GL_NO_ERROR) {
            WK_CORE_WARNING("Renderer::CaptureSceneDepth - depth blit unsupported here, using a texture copy");
            s_Data.SceneDepthUseCopy = true;
        }
    }
    if (s_Data.SceneDepthUseCopy) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)source);
        glBindTexture(GL_TEXTURE_2D, s_Data.SceneDepthTexture);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, viewport[0], viewport[1], width, height);
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)source);
    }
    return s_Data.SceneDepthTexture;
}

void Renderer::EndShadowPass() {
    if (!s_Data.InShadowPass)
        return;
    glDisable(GL_POLYGON_OFFSET_FILL);
    glCullFace(GL_BACK);
    UseClassicDepth(false);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)s_Data.SavedFramebuffer);
    glViewport(s_Data.SavedViewport[0], s_Data.SavedViewport[1], s_Data.SavedViewport[2], s_Data.SavedViewport[3]);
    s_Data.View = s_Data.SavedView;
    s_Data.Projection = s_Data.SavedProjection;
    s_Data.InShadowPass = false;
    s_Data.LastSubmitShader = nullptr;
    s_Data.LastMaterialValid = false;
}

void Renderer::SetVoxelSplitSharpness(float sharpness) {
    s_Data.VoxelSplitSharpness = sharpness;
}

void Renderer::SetVoxelSplitMode(VoxelSplitMode mode) {
    s_Data.SplitMode = mode;
}

VoxelSplitMode Renderer::GetVoxelSplitMode() {
    return s_Data.SplitMode;
}

bool Renderer::IsBarycentricExtensionSupported() {
    return s_Data.BarycentricSupported;
}

void Renderer::SetPointLights(const std::vector<PointLightGPU>& lights) {
    size_t count = lights.size();
    if (count > kMaxPointLights) {
        WK_CORE_WARNING("Renderer::SetPointLights - {0} point lights submitted, truncating to capacity ({1})", count,
                        kMaxPointLights);
        count = kMaxPointLights;
    }

    for (size_t i = 0; i < count; ++i)
        s_Data.PointLights[i] = lights[i];
    s_Data.PointLightCount = (int)count;
}

} // namespace Wankel
