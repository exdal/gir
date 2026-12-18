#version 460
#extension GL_EXT_ray_tracing : require

layout(location = 0) rayPayloadInEXT uint payload;
layout(location = 0) callableDataEXT uint data;

// the callable shader adds 100
void main() {
    data = 21;
    executeCallableEXT(0, 0);
    payload = data;
}
