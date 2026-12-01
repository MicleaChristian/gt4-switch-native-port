#version 460

// WritebackDk, NX-2026-12-01-FT: a triangle strip of the game's VU1 strip program (entry 0x2058), transformed
// here instead of on the CPU. The arithmetic is the program's (native/hw_gs/frontend/hw_strip3d.hpp, transform):
//     p   = M0 * v.x + M1 * v.y + M2 * v.z + M3
//     Q   = 1 / p.w
//     s   = min(p, limit) * Q
//     XYZ = trunc((s * scale + offset) * 16)     x, y in 1/16 pixel, z the depth value
//     STQ = (st.x * Q, st.y * Q, Q)
// and then what the CPU path does with a GS vertex (make_vert in writeback_dk.cpp): XYOFFSET, the half pixel,
// window coordinates to NDC, Z to [0, 1].

layout(location = 0) in vec4 inPos;      // object-space x, y, z
layout(location = 1) in vec4 inSt;       // s, t
layout(location = 2) in uvec4 inColour;  // R, G, B, A in the low byte of each

layout(location = 0) out vec4 vColor;
layout(location = 1) out vec3 vStq;
layout(location = 2) out float vFog;

layout(std140, binding = 0) uniform Strip {
    mat4 matrix;   // columns M0, M1, M2, M3
    vec4 limit;
    vec4 scale;
    vec4 offset;
    vec4 window;   // XYOFFSET x, XYOFFSET y (1/16 pixel), 2 / surface size, sign of NDC y
    vec4 depth;    // largest Z of the depth format, Z scale, texture coordinate scale s, t
    vec4 misc;     // 1 = XYZF2 vertices (Z is z / 16, fog is bits 4 to 11 of w), 0 = XYZ2
};

void main() {
    vec4 p = matrix * vec4(inPos.xyz, 1.0);
    float q = 1.0 / p.w;
    vec4 s = min(p, limit) * q;
    vec4 xyz = trunc((s * scale + offset) * 16.0);
    float z = misc.x > 0.5 ? floor(xyz.z / 16.0) : xyz.z;
    float fog = misc.x > 0.5 ? mod(floor(xyz.w / 16.0), 256.0) : 0.0;
    vec2 pixel = (xyz.xy - window.xy) / 16.0 + 0.5;
    vec2 ndc = pixel * window.z - 1.0;
    gl_Position = vec4(ndc.x, window.w * ndc.y, min(z, depth.x) * depth.y, 1.0);
    vColor = vec4(inColour & 0xFFu) / 255.0;
    vStq = vec3(inSt.xy * q * depth.zw, q);
    vFog = fog / 255.0;
}
