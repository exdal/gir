#version 450

layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform Color {
    vec4 color;
} u;

void main() {
    out_color = u.color;
}
