#version 450

layout(location = 0) in vec3 position;

layout(push_constant) uniform Push {
    vec4 color;
    vec4 offset;
} push;

void main() {
    gl_Position = vec4(position.xy + push.offset.xy, position.z, 1.0);
}
