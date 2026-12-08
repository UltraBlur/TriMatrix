// =============================================================================
//  MetalKernel.metal — ChromaTri Matrix GPU kernel (MSL)
//
//  Compiled at build time by `xcrun -sdk macosx metal` into a .metallib, which
//  is then embedded into the plugin binary (build/MetalLibrary.inc) and loaded
//  with -[MTLDevice newLibraryWithData:error:].  Compiling offline means:
//    * shader errors are build errors, never a black frame at runtime,
//    * no `double` can sneak in (the Metal compiler rejects it),
//    * the exact same ColorTransfer.inl powers CPU and GPU.
//
//  Buffer indices follow the Resolve GainPlugin sample:
//    0 = source pixels, 8 = destination pixels, 11.. = small constants.
// =============================================================================
#include <metal_stdlib>
using namespace metal;

#define CTM_FLOAT float
#define CTM_PREFIX ctm_
#include "ColorTransfer.inl"

struct CTMMatrix {
    float rows[9]; // row major, rows[0..2] = R,G,B output
};

kernel void ChromaTriKernel(constant int&        p_Width    [[buffer(11)]],
                            constant int&        p_Height   [[buffer(12)]],
                            constant CTMMatrix&  p_Matrix   [[buffer(13)]],
                            constant int&        p_InTF     [[buffer(14)]],
                            constant int&        p_OutTF    [[buffer(15)]],
                            constant int&        p_Convert  [[buffer(16)]],
                            constant int&        p_ClampNeg [[buffer(17)]],
                            const device float*  p_Input    [[buffer(0)]],
                            device float*        p_Output   [[buffer(8)]],
                            uint2                id         [[thread_position_in_grid]])
{
    if (id.x >= (uint)p_Width || id.y >= (uint)p_Height)
        return;

    const int index = ((int)id.y * p_Width + (int)id.x) * 4;

    float r = p_Input[index + 0];
    float g = p_Input[index + 1];
    float b = p_Input[index + 2];

    if (p_Convert != 0) {
        r = ctm_log2lin(p_InTF, r);
        g = ctm_log2lin(p_InTF, g);
        b = ctm_log2lin(p_InTF, b);
    }

    const float R = p_Matrix.rows[0] * r + p_Matrix.rows[1] * g + p_Matrix.rows[2] * b;
    const float G = p_Matrix.rows[3] * r + p_Matrix.rows[4] * g + p_Matrix.rows[5] * b;
    const float B = p_Matrix.rows[6] * r + p_Matrix.rows[7] * g + p_Matrix.rows[8] * b;

    float outR = R;
    float outG = G;
    float outB = B;

    if (p_ClampNeg != 0) {
        outR = max(outR, 0.0f);
        outG = max(outG, 0.0f);
        outB = max(outB, 0.0f);
    }

    if (p_Convert != 0) {
        outR = ctm_lin2log(p_OutTF, outR);
        outG = ctm_lin2log(p_OutTF, outG);
        outB = ctm_lin2log(p_OutTF, outB);
    }

    p_Output[index + 0] = outR;
    p_Output[index + 1] = outG;
    p_Output[index + 2] = outB;
    p_Output[index + 3] = p_Input[index + 3]; // alpha passes through untouched
}
