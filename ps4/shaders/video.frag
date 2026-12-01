// SPDX-License-Identifier: GPL-3.0-or-later
// A YUV 4:2:0 picture (NV12 from Videodec2, or I420 from FFmpeg) read where it lies in GPU-visible
// memory, scaled bilinearly into the viewport (the letterboxed picture rectangle) and converted to
// gamma-encoded RGB, as swscale did on the CPU before.
#version 450
layout(set = 0, binding = 0) uniform samplerBuffer bytes;  // R8 view of the memory pool
layout(set = 0, binding = 1) uniform samplerBuffer pairs;  // R8G8 view of the same memory
layout(push_constant) uniform Push {
    vec2 origin;       // the picture's top-left corner on screen, in pixels
    vec2 step;         // picture pixels per screen pixel
    ivec2 size;        // the picture's visible size (luma samples)
    int luma;          // R8 index of the luma plane
    int lumaPitch;     // bytes
    int chroma;        // NV12: R8G8 index of the CbCr plane; I420: R8 index of the Cb plane
    int chromaPitch;   // NV12: CbCr pairs; I420: bytes
    int chromaV;       // I420: R8 index of the Cr plane
    int format;        // 0 NV12, 1 I420
    int fullRange;
    int bt601;
} p;
layout(location = 0) out vec4 color;

float lumaAt(ivec2 at)
{
    at = clamp(at, ivec2(0), p.size - 1);
    return texelFetch(bytes, p.luma + at.y * p.lumaPitch + at.x).r;
}

vec2 chromaAt(ivec2 at)
{
    at = clamp(at, ivec2(0), (p.size + 1) / 2 - 1);
    if (p.format == 0)
        return texelFetch(pairs, p.chroma + at.y * p.chromaPitch + at.x).rg;
    int offset = at.y * p.chromaPitch + at.x;
    return vec2(texelFetch(bytes, p.chroma + offset).r, texelFetch(bytes, p.chromaV + offset).r);
}

void main()
{
    // Continuous picture position of this pixel's centre (luma sample i spans [i, i+1)).
    vec2 at = (gl_FragCoord.xy - p.origin) * p.step;
    vec2 l = at - 0.5;
    ivec2 li = ivec2(floor(l));
    vec2 lf = l - vec2(li);
    float y = mix(mix(lumaAt(li), lumaAt(li + ivec2(1, 0)), lf.x),
                        mix(lumaAt(li + ivec2(0, 1)), lumaAt(li + ivec2(1, 1)), lf.x), lf.y);
    // H.264's default chroma siting (type 0): with the even luma columns, between two luma rows.
    vec2 c = vec2((at.x - 0.5) * 0.5, (at.y - 1.0) * 0.5);
    ivec2 ci = ivec2(floor(c));
    vec2 cf = c - vec2(ci);
    vec2 uv = mix(mix(chromaAt(ci), chromaAt(ci + ivec2(1, 0)), cf.x),
                        mix(chromaAt(ci + ivec2(0, 1)), chromaAt(ci + ivec2(1, 1)), cf.x), cf.y);
    float yy;
    vec2 cc;
    if (p.fullRange != 0) {
        yy = y;
        cc = uv - 128.0 / 255.0;
    } else {
        yy = (y * 255.0 - 16.0) / 219.0;
        cc = (uv * 255.0 - 128.0) / 224.0;
    }
    vec3 rgb;
    if (p.bt601 != 0)
        rgb = vec3(yy + 1.402 * cc.y, yy - 0.344136 * cc.x - 0.714136 * cc.y, yy + 1.772 * cc.x);
    else
        rgb = vec3(yy + 1.5748 * cc.y, yy - 0.187324 * cc.x - 0.468124 * cc.y, yy + 1.8556 * cc.x);
    color = vec4(clamp(rgb, 0.0, 1.0), 1.0);
}
