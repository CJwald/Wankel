#version 330 core

in vec2 v_CellUV;
in vec2 v_QuadUV;
flat in vec4 v_UVRect;
flat in vec4 v_UVRect2;
flat in vec2 v_Extra;  // erosion threshold, noise seed
flat in vec4 v_Extra2; // frame blend, volume slice depth, alpha-map threshold, -
in vec4 v_Color;
in float v_Distance;

out vec4 FragColor;

// RGBA particle texture (or the built-in white soft sprite) - multiplied by the per-particle color.
uniform sampler2D u_Texture;
uniform sampler2D u_Noise;      // tiling value noise (r)
uniform sampler2D u_SceneDepth; // opaque scene depth, only bound when a batch uses soft particles
uniform float u_Emissive;       // rgb multiplier, > 1 for bright additive effects
uniform float u_Time;
uniform vec3 u_NearFar; // camera near, far, reversed depth (1/0)
uniform vec3 u_FogColor;
uniform vec3 u_FogParams; // density, fade start, fade end (0 = none) - see Wankel::ParticleFog
uniform int u_Additive;

// Per batch (one layer) - each feature is skipped entirely unless the layer's material enables it.
uniform int u_Soft;
uniform float u_SoftDistance;
uniform int u_Erosion;
uniform float u_ErosionSoftness;
uniform int u_Distortion;
uniform vec3 u_DistortionParams; // strength, scale, scroll speed
uniform int u_AlphaSource;       // 0 texture alpha, 1 black = transparent, 2 white = transparent
uniform int u_GradientMap;
uniform sampler2D u_GradientLUT; // Resolution x 1, nearest - grey value -> color
uniform int u_AlphaMapOn;
uniform sampler2D u_AlphaMap;
uniform int u_AlphaMapInvert;
uniform float u_AlphaMapSoftness;
uniform int u_Volume;
uniform vec3 u_VolumeOrigin; // atlas top-left in GL UV
uniform vec3 u_VolumeCell;   // one depth slice's size in UV
uniform vec3 u_VolumeGrid;   // columns, depth slices
uniform float u_VolumeSliceAlpha;

float LinearDepth(float depth) {
    float n = u_NearFar.x, f = u_NearFar.y;
    if (u_NearFar.z > 0.5)
        return n * f / (n + depth * (f - n)); // reversed 0..1: near = 1, far = 0
    float z = depth * 2.0 - 1.0;
    return 2.0 * n * f / (f + n - z * (f - n));
}

// Cell rect (u0, v0, du, dv) of volume depth slice i, walking the grid left to right, then top to bottom.
vec4 VolumeSlice(float i) {
    float col = mod(i, u_VolumeGrid.x);
    float row = floor(i / u_VolumeGrid.x);
    return vec4(u_VolumeOrigin.x + col * u_VolumeCell.x, u_VolumeOrigin.y - (row + 1.0) * u_VolumeCell.y,
                u_VolumeCell.xy);
}

vec4 SampleCell(vec4 rect, vec2 q) {
    return texture(u_Texture, rect.xy + clamp(q, 0.0, 1.0) * rect.zw);
}

void main() {
    float seed = v_Extra.y;
    vec2 q = v_CellUV;
    // Moved/turned/shrunk textures show nothing outside their cell instead of smearing its edge (judged before
    // distortion, which only ever wobbles inside the cell).
    float inside = step(0.0, q.x) * step(q.x, 1.0) * step(0.0, q.y) * step(q.y, 1.0);
    if (u_Distortion == 1) {
        vec2 n = v_QuadUV * u_DistortionParams.y + vec2(seed * 7.31, seed * 3.17) +
                 vec2(0.3, 1.0) * u_Time * u_DistortionParams.z;
        vec2 wobble = vec2(texture(u_Noise, n).r, texture(u_Noise, n + vec2(0.37, 0.61)).r) - 0.5;
        q += wobble * 2.0 * u_DistortionParams.x; // quad space - SampleCell keeps it inside the cell
    }

    vec4 tex;
    float sliceAlpha = 1.0;
    if (u_Volume == 1) {
        float depth = v_Extra2.y * max(u_VolumeGrid.y - 1.0, 0.0);
        float i0 = floor(depth);
        float i1 = min(i0 + 1.0, u_VolumeGrid.y - 1.0);
        tex = mix(SampleCell(VolumeSlice(i0), q), SampleCell(VolumeSlice(i1), q), depth - i0);
        sliceAlpha = u_VolumeSliceAlpha;
    } else {
        tex = SampleCell(v_UVRect, q);
        if (v_Extra2.x > 0.0)
            tex = mix(tex, SampleCell(v_UVRect2, q), v_Extra2.x);
    }

    float grey = dot(tex.rgb, vec3(0.299, 0.587, 0.114));
    if (u_AlphaSource == 1)
        tex.a *= grey;
    else if (u_AlphaSource == 2)
        tex.a *= 1.0 - grey;
    if (u_GradientMap == 1) {
        vec4 mapped = texture(u_GradientLUT, vec2(grey, 0.5));
        tex = vec4(mapped.rgb, tex.a * mapped.a);
    }

    float alpha = tex.a * v_Color.a * inside * sliceAlpha;

    if (u_AlphaMapOn == 1) {
        float m = texture(u_AlphaMap, v_QuadUV).r;
        if (u_AlphaMapInvert == 1)
            m = 1.0 - m;
        // Threshold 0 shows the whole quad and 1 hides it (remapped past the softness band); bright mask
        // areas outlast dark ones.
        float s = u_AlphaMapSoftness;
        float threshold = v_Extra2.z * (1.0 + 2.0 * s) - s;
        alpha *= smoothstep(threshold - s, threshold + s, m);
    }

    if (u_Erosion == 1) {
        float n = texture(u_Noise, v_QuadUV * 0.75 + vec2(seed * 5.13, seed * 9.71)).r;
        float threshold = v_Extra.x;
        alpha *= smoothstep(threshold - u_ErosionSoftness, threshold + u_ErosionSoftness, n);
    }

    if (u_Soft == 1) {
        float sceneDepth = LinearDepth(texelFetch(u_SceneDepth, ivec2(gl_FragCoord.xy), 0).r);
        alpha *= clamp((sceneDepth - LinearDepth(gl_FragCoord.z)) / u_SoftDistance, 0.0, 1.0);
    }

    vec3 color = tex.rgb * v_Color.rgb * u_Emissive;
    float fog = exp(-pow(v_Distance * u_FogParams.x, 2.0));
    float fade = 1.0;
    if (u_FogParams.z > 0.0)
        fade = u_FogParams.y < u_FogParams.z ? 1.0 - smoothstep(u_FogParams.y, u_FogParams.z, v_Distance)
                                             : step(v_Distance, u_FogParams.z);
    // Additive light dims into fog; blended particles take on its colour. Both vanish past the fade.
    if (u_Additive == 1)
        color *= fog;
    else
        color = mix(u_FogColor, color, fog);
    FragColor = vec4(color, alpha * fade);
}
