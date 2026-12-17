// Based on CMAA2 by Intel Corporation and the ReShade port by Pascal Gilcher.
// CMAA2 is licensed under Apache-2.0; see THIRD-PARTY-NOTICES.md.
// Modified for Xendroid+ Vulkan compute post-processing (compute variant of the
// Lichii GLSL presentation pass, writing the guest output storage image).

#version 450

layout(local_size_x = 16, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, rgb10_a2) writeonly uniform image2D xe_cmaa2_dest;
layout(set = 1, binding = 0) uniform sampler2D xe_cmaa2_items0;
layout(set = 1, binding = 1) uniform sampler2D xe_cmaa2_items1;
layout(set = 1, binding = 2) uniform sampler2D xe_cmaa2_items2;
layout(set = 1, binding = 3) uniform sampler2D xe_cmaa2_items3;

void main() {
    ivec2 pixelPos = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(pixelPos, imageSize(xe_cmaa2_dest)))) {
        return;
    }

    vec4 items[4] = vec4[4](
        texelFetch(xe_cmaa2_items0, pixelPos, 0),
        texelFetch(xe_cmaa2_items1, pixelPos, 0),
        texelFetch(xe_cmaa2_items2, pixelPos, 0),
        texelFetch(xe_cmaa2_items3, pixelPos, 0));
    vec4 simpleShapes = vec4(0.0);
    vec4 complexShapes = vec4(0.0);
    for (int i = 0; i < 4; ++i) {
        simpleShapes += items[i].a < 0.5 ? vec4(items[i].rgb, 1.0) : vec4(0.0);
        complexShapes += items[i].a > 0.5 ? vec4(items[i].rgb, 1.0) : vec4(0.0);
    }

    if (simpleShapes.a > 0.5) {
        simpleShapes /= simpleShapes.a;
    }
    simpleShapes = simpleShapes * 0.8 + 1.8 * complexShapes;
    imageStore(xe_cmaa2_dest, pixelPos,
               vec4(simpleShapes.rgb / simpleShapes.a, 1.0));
}
