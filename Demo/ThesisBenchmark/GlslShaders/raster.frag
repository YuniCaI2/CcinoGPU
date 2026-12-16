#version 460
#extension GL_EXT_scalar_block_layout : require

layout(set = 0, binding = 1, scalar) uniform Uniforms {
    mat4 mvp;
    vec4 lightDir;
    vec4 viewPos;
    vec4 ambientColor;
    vec4 lightColor;
} ubo;

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec4 vColor;

layout(location = 0) out vec4 outColor;

vec3 fresnelSchlick(float cosTheta, vec3 f0) {
    float x = clamp(1.0 - cosTheta, 0.0, 1.0);
    float x2 = x * x;
    float x5 = x2 * x2 * x;
    return f0 + (vec3(1.0) - f0) * x5;
}

vec3 toneMapACES(vec3 hdr) {
    vec3 num = hdr * (hdr * 2.51 + vec3(0.03));
    vec3 den = hdr * (hdr * 2.43 + vec3(0.59)) + vec3(0.14);
    return clamp(num / den, vec3(0.0), vec3(1.0));
}

void main() {
    vec3 N = normalize(vNormal);
    vec3 V = normalize(ubo.viewPos.xyz - vWorldPos);
    vec3 L = normalize(ubo.lightDir.xyz);
    float ndotl = max(dot(N, L), 0.0);
    vec3 H = normalize(V + L);
    float ndoth = max(dot(N, H), 0.0);
    float shininess = mix(64.0, 4.0, clamp(vColor.w, 0.0, 1.0));
    float spec = pow(ndoth, shininess) * (ndotl > 0.0 ? 0.35 : 0.0);
    vec3 f = fresnelSchlick(max(dot(N, V), 0.0), vec3(0.04));
    vec3 lit = ubo.ambientColor.xyz * vColor.xyz + (vColor.xyz * ndotl + f * spec) * ubo.lightColor.xyz;
    vec3 mapped = toneMapACES(lit);
    outColor = vec4(mapped, 1.0);
}
