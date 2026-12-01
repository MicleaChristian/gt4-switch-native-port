#version 460

// WritebackDk, NX-2026-12-01-FT: a triangle strip of the game's VU1 strip programs, transformed here instead of on
// the CPU. The arithmetic is the program's (native/hw_gs/frontend/hw_strip3d.hpp, transform):
//     p   = M0 * v.x + M1 * v.y + M2 * v.z + M3
//     Q   = 1 / p.w
//     s   = min(p, limit) * Q
//     XYZ = trunc((s * scale + offset) * 16)     x, y in 1/16 pixel, z and w: the depth value and the fog value
//     STQ = (st.x * Q, st.y * Q, Q)
// and then what the CPU path does with a GS vertex (make_vert in writeback_dk.cpp): XYOFFSET, the half pixel,
// window coordinates to NDC, Z to [0, 1].
//
// NX-2026-12-01-GB, strips of the program with clipping (entry 0x27a8): the position goes out in homogeneous form
// with w = p.w, and the GPU clips, where the program ran its own clipper. A vertex in front of the viewer gets the
// same window position and depth as above (times w); one behind gets the same mapping without the rounding. The
// texture coordinate goes out undivided (the GPU's perspective division gives st * Q / Q); colour and fog are
// interpolated without perspective by the fragment shader, as the GS does.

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
    vec4 misc;     // x: 1 = XYZF2 vertices (Z is z / 16, fog is bits 4 to 11 of w), 0 = XYZ2; y: 1 = the GPU clips
};

void main() {
    vec4 p = matrix * vec4(inPos.xyz, 1.0);
    bool xyzf = misc.x > 0.5;
    bool clips = misc.y > 0.5;
    bool behind = clips && !(p.w > 0.0);
    float q = behind ? 1.0 : 1.0 / p.w;
    vec4 lim = min(p, limit);
    vec4 s = lim * q;
    vec4 xyz = (s * scale + offset) * 16.0;
    if (!behind) xyz = trunc(xyz);
    float z = xyzf ? (behind ? xyz.z / 16.0 : floor(xyz.z / 16.0)) : xyz.z;
    float fog = xyzf ? mod(floor(xyz.w / 16.0), 256.0) : 0.0;
    vec2 pixel = (xyz.xy - window.xy) / 16.0 + 0.5;
    vec2 ndc = pixel * window.z - 1.0;
    float d = min(z, depth.x) * depth.y;
    vColor = vec4(inColour & 0xFFu) / 255.0;
    if (!clips) {
        gl_Position = vec4(ndc.x, window.w * ndc.y, d, 1.0);
        vStq = vec3(inSt.xy * q * depth.zw, q);
        vFog = fog / 255.0;
        return;
    }
    if (behind) {
        // The same mapping, linear in p: window = p * scale + offset * p.w, all times w already.
        vec4 lin = (lim * scale + offset * p.w) * 16.0;
        vec2 pixel_w = (lin.xy - window.xy * p.w) / 16.0 + 0.5 * p.w;
        vec2 ndc_w = pixel_w * window.z - p.w;
        float z_w = xyzf ? lin.z / 16.0 : lin.z;
        gl_Position = vec4(ndc_w.x, window.w * ndc_w.y, z_w * depth.y, p.w);
        // Fog of a vertex behind the viewer: min(p.w, limit.w) is p.w there, so s.w is 1.
        float fog_behind = xyzf ? mod(floor((scale.w + offset.w)), 256.0) : 0.0;
        vFog = fog_behind / 255.0;
    } else {
        gl_Position = vec4(ndc.x * p.w, window.w * ndc.y * p.w, d * p.w, p.w);
        vFog = fog / 255.0;
    }
    vStq = vec3(inSt.xy * depth.zw, 1.0);
}
