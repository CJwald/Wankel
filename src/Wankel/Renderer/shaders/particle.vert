#version 330 core

// Static unit quad - corner.x is the long axis for the velocity-aligned modes
layout(location = 0) in vec2 aCorner; // [-0.5, 0.5]
layout(location = 1) in vec2 aUV;

// Per instance (glVertexAttribDivisor 1)
layout(location = 2) in vec3 aCenter;
layout(location = 3) in float aSize; // quad width, world units
layout(location = 4) in vec3 aVelocity;
layout(location = 5) in float aRotation; // billboard roll, radians
layout(location = 6) in vec4 aColor;
layout(location = 7) in vec4 aUVRect; // u0, v0, du, dv
layout(location = 8) in vec2 aExtra;  // erosion threshold, noise seed
layout(location = 9) in vec3 aAxis;   // unit long axis (aligned modes) or quad normal (facing modes)
layout(location = 10) in vec4 aUVRect2; // next flipbook frame (frame blending)
layout(location = 11) in vec4 aExtra2;  // frame blend, volume slice depth, alpha-map threshold, -

uniform mat4 u_ViewProjection;
uniform vec3 u_CameraRight;
uniform vec3 u_CameraUp;
uniform vec3 u_CameraPos;

// Per batch (one layer) - see Wankel::ParticleOrientation
// 0 Billboard, 1 VelocityAligned, 2 VelocityStretched, 3 EmitterAligned, 4 AxisAligned, 5 FacingEmitter, 6 FacingAxis
uniform int u_Orientation;
uniform float u_Aspect;
uniform float u_StretchFactor;
uniform vec3 u_TextureTransform; // offset.xy (quad UV), rotation (radians)
uniform vec3 u_TextureScale;     // xy: texture size relative to the quad

out vec2 v_CellUV;  // 0..1 inside the texture cell after offset/rotation/scale (outside = no texture)
out vec2 v_QuadUV;  // 0..1 across the quad, for noise and alpha-map lookups
flat out vec4 v_UVRect;
flat out vec4 v_UVRect2;
flat out vec2 v_Extra;
flat out vec4 v_Extra2;
out vec4 v_Color;
out float v_Distance; // to the camera, for fog

void main() {
    vec3 world;
    if (u_Orientation == 0) {
        float s = sin(aRotation);
        float c = cos(aRotation);
        vec2 corner = vec2(aCorner.x * c - aCorner.y * s, aCorner.x * s + aCorner.y * c);
        world = aCenter + (u_CameraRight * corner.x + u_CameraUp * corner.y) * aSize;
    } else if (u_Orientation >= 5) {
        // Flat quad in the plane perpendicular to aAxis, rolled by aRotation.
        vec3 helper = abs(aAxis.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        vec3 tangent = normalize(cross(helper, aAxis));
        vec3 bitangent = cross(aAxis, tangent);
        float s = sin(aRotation);
        float c = cos(aRotation);
        vec2 corner = vec2(aCorner.x * c - aCorner.y * s, aCorner.x * s + aCorner.y * c);
        world = aCenter + (tangent * corner.x + bitangent * corner.y) * aSize;
    } else {
        // Long axis along aAxis, short axis perpendicular to it and to the view ray, so the quad
        // stays as face-on as possible while pointing where the particle is going.
        vec3 axis = aAxis;
        vec3 side = cross(normalize(u_CameraPos - aCenter), axis); // keeps the quad front-facing
        float sideLength = length(side);
        side = sideLength > 1e-5 ? side / sideLength : u_CameraRight;

        float len = aSize * u_Aspect + (u_Orientation == 2 ? length(aVelocity) * u_StretchFactor : 0.0);
        world = aCenter + axis * (aCorner.x * len) + side * (aCorner.y * aSize);
    }

    gl_Position = u_ViewProjection * vec4(world, 1.0);
    v_Distance = length(world - u_CameraPos);
    // Texture transform: move, then turn and scale about the quad centre.
    vec2 p = aUV - 0.5 - u_TextureTransform.xy;
    float ts = sin(-u_TextureTransform.z);
    float tc = cos(-u_TextureTransform.z);
    p = vec2(p.x * tc - p.y * ts, p.x * ts + p.y * tc) / max(u_TextureScale.xy, vec2(1e-3));
    v_CellUV = p + 0.5;
    v_QuadUV = aUV;
    v_UVRect = aUVRect;
    v_UVRect2 = aUVRect2;
    v_Extra = aExtra;
    v_Extra2 = aExtra2;
    v_Color = aColor;
}
