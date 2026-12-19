#version 450

layout(location = 0) in vec3 position;

// the same buffer uniform.frag reads its color from
layout(set = 0, binding = 0) uniform Shared {
    vec4 color;
    vec4 offset;
} u;

void main() {
    gl_Position = vec4(position.xy + u.offset.xy, position.z, 1.0);
}
