#version 330 core

layout(location = 0) in vec2 a_Position;
layout(location = 1) in vec2 a_UV;

uniform mat4 projection;

out vec2 v_UV;

void main() {
    v_UV = a_UV;
    gl_Position = projection * vec4(a_Position, 0.0, 1.0);
}
