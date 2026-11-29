#version 330 core

in vec2 v_UV;

uniform sampler2D u_Texture;
uniform vec3 u_Tint;
uniform float u_Alpha;

out vec4 FragColor;

void main() {
    FragColor = texture(u_Texture, v_UV) * vec4(u_Tint, u_Alpha);
}
