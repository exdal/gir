#version 450

layout(location = 0) out vec4 out_color;

layout(push_constant) uniform Push {
    vec4 color;
    vec4 offset;
} push;

void main() {
    out_color = push.color;
}
