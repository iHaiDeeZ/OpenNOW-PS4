// SPDX-License-Identifier: GPL-3.0-or-later
// The CPU-drawn interface, one canvas texel per screen pixel (bytes R,G,B,A; over the video the
// colours are premultiplied by alpha and the pipeline blends ONE, ONE_MINUS_SRC_ALPHA).
#version 450
layout(set = 0, binding = 2) uniform samplerBuffer pixels;  // R8G8B8A8 view of the memory pool
layout(push_constant) uniform Push {
    int base;   // R8G8B8A8 index of the canvas
} p;
layout(location = 0) out vec4 color;

void main()
{
    ivec2 at = ivec2(gl_FragCoord.xy);
    color = texelFetch(pixels, p.base + at.y * 1920 + at.x);
}
