// =============================================================================
//  MetalKernel.mm — ChromaTri Matrix GPU dispatch (host side)
//
//  Mirrors DaVinci Resolve's GainPlugin/MetalKernel.mm:
//    * one MTLComputePipelineState per MTLCommandQueue (Resolve re-uses queues),
//    * source/destination pixel buffers are the MTLBuffers Resolve already
//      wrapped around the CPU-visible pixel memory, so no copy is needed,
//    * the small constants go through -setBytes:length:atIndex:.
//
//  The MSL is compiled at build time (xcrun metal -> metallib) and embedded as
//  bytes, so nothing is compiled or read from disk at plugin load time.
// =============================================================================
#import <Metal/Metal.h>
#import <Foundation/Foundation.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include "MetalLibrary.inc" // unsigned char CTM_METALLIB[]; unsigned int CTM_METALLIB_len

namespace {

const char* kKernelName = "ChromaTriKernel";

struct CTMMatrix {
    float rows[9];
};

std::mutex g_mutex;
id<MTLLibrary> g_library = nil;
id<MTLDevice> g_libraryDevice = nil;
std::unordered_map<id<MTLCommandQueue>, id<MTLComputePipelineState>> g_pipelines;

/// Load the embedded metallib for this device (cached, one device at a time).
bool ensureLibrary(id<MTLDevice> device)
{
    if (g_library != nil && g_libraryDevice == device)
        return true;

    // DISPATCH_DATA_DESTRUCTOR_DEFAULT lets dispatch free() the buffer, so the
    // embedded (static, non-malloc) bytes have to be copied first.
    void* bytes = std::malloc((size_t)CTM_METALLIB_len);
    if (bytes == nullptr)
        return false;
    std::memcpy(bytes, CTM_METALLIB, (size_t)CTM_METALLIB_len);
    dispatch_data_t data = dispatch_data_create(
        bytes, (size_t)CTM_METALLIB_len, dispatch_get_main_queue(),
        DISPATCH_DATA_DESTRUCTOR_DEFAULT);

    NSError* err = nil;
    id<MTLLibrary> library = [device newLibraryWithData:data error:&err];
    dispatch_release(data);
    if (library == nil) {
        std::fprintf(stderr, "[ChromaTri] Metal library load failed: %s\n",
                     err != nil ? err.localizedDescription.UTF8String : "unknown error");
        return false;
    }

    g_library = library;
    g_libraryDevice = device;
    g_pipelines.clear();
    return true;
}

bool ensurePipeline(id<MTLCommandQueue> queue, id<MTLComputePipelineState>& out)
{
    auto it = g_pipelines.find(queue);
    if (it != g_pipelines.end()) {
        out = it->second;
        return true;
    }

    id<MTLDevice> device = queue.device;
    if (!ensureLibrary(device))
        return false;

    NSError* err = nil;
    id<MTLFunction> fn = [g_library newFunctionWithName:@(kKernelName)];
    if (fn == nil) {
        std::fprintf(stderr, "[ChromaTri] kernel function '%s' not found\n", kKernelName);
        return false;
    }

    id<MTLComputePipelineState> pipeline =
        [device newComputePipelineStateWithFunction:fn error:&err];
    if (pipeline == nil) {
        std::fprintf(stderr, "[ChromaTri] pipeline creation failed: %s\n",
                     err != nil ? err.localizedDescription.UTF8String : "unknown error");
        return false;
    }

    g_pipelines[queue] = pipeline;
    out = pipeline;
    return true;
}

} // namespace

/// Entry point used by ChromaTriPlugin.cpp (and by tests/test_metal_kernel.mm).
/// Returns false when the GPU path is unavailable; the caller then falls back to
/// the CPU implementation so the render is never lost.
extern "C" bool RunChromaTriMetalKernel(void* p_CmdQ, int p_Width, int p_Height,
                                        const float p_Matrix[9], int p_InTF, int p_OutTF,
                                        int p_Convert, int p_ClampNeg,
                                        const float* p_Input, float* p_Output)
{
    if (p_CmdQ == nullptr || p_Input == nullptr || p_Output == nullptr)
        return false;
    if (p_Width <= 0 || p_Height <= 0)
        return true; // nothing to do

    id<MTLCommandQueue> queue = (id<MTLCommandQueue>)p_CmdQ;

    id<MTLComputePipelineState> pipeline = nil;
    {
        std::unique_lock<std::mutex> lock(g_mutex);
        if (!ensurePipeline(queue, pipeline))
            return false;
    }

    static const float kIdentity[9] = {1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f};
    CTMMatrix matrix;
    for (int i = 0; i < 9; ++i)
        matrix.rows[i] = (p_Matrix != nullptr) ? p_Matrix[i] : kIdentity[i];

    // Resolve hands us the pixel memory already backed by MTLBuffers, exactly as
    // in the GainPlugin sample: just re-use them, no copy.
    id<MTLBuffer> srcBuffer = (id<MTLBuffer>)(void*)p_Input;
    id<MTLBuffer> dstBuffer = (id<MTLBuffer>)(void*)p_Output;

    id<MTLCommandBuffer> commandBuffer = [queue commandBuffer];
    commandBuffer.label = @"ChromaTriKernel";

    id<MTLComputeCommandEncoder> encoder = [commandBuffer computeCommandEncoder];
    [encoder setComputePipelineState:pipeline];
    [encoder setBuffer:srcBuffer offset:0 atIndex:0];
    [encoder setBuffer:dstBuffer offset:0 atIndex:8];
    [encoder setBytes:&p_Width   length:sizeof(int)      atIndex:11];
    [encoder setBytes:&p_Height  length:sizeof(int)      atIndex:12];
    [encoder setBytes:&matrix    length:sizeof(CTMMatrix) atIndex:13];
    [encoder setBytes:&p_InTF    length:sizeof(int)      atIndex:14];
    [encoder setBytes:&p_OutTF   length:sizeof(int)      atIndex:15];
    [encoder setBytes:&p_Convert length:sizeof(int)      atIndex:16];
    [encoder setBytes:&p_ClampNeg length:sizeof(int)     atIndex:17];

    const NSUInteger exeWidth = [pipeline threadExecutionWidth];
    const MTLSize threadsPerGroup = MTLSizeMake(exeWidth, 1, 1);
    const MTLSize groups = MTLSizeMake(((NSUInteger)p_Width + exeWidth - 1) / exeWidth,
                                       (NSUInteger)p_Height, 1);
    [encoder dispatchThreadgroups:groups threadsPerThreadgroup:threadsPerGroup];
    [encoder endEncoding];
    [commandBuffer commit];

    return true;
}
