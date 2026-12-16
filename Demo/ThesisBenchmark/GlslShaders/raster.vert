#version 460
#extension GL_EXT_scalar_block_layout : require

struct Vertex3D {
    vec4 pos;
    vec4 normal;
    vec4 color;
};

layout(set = 0, binding = 0, scalar) readonly buffer VertBuf {
    Vertex3D verts[];
};

layout(set = 0, binding = 1, scalar) uniform Uniforms {
    mat4 mvp;
    vec4 lightDir;
    vec4 viewPos;
    vec4 ambientColor;
    vec4 lightColor;
} ubo;

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec4 vColor;

void main() {
    Vertex3D v = verts[uint(gl_VertexIndex)];
    gl_Position = ubo.mvp * v.pos;
    vWorldPos = v.pos.xyz;
    vNormal = v.normal.xyz;
    vColor = v.color;
}
