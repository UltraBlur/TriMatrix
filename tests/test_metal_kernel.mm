// =============================================================================
//  test_metal_kernel.mm — Metal vs CPU numerical comparison
//
//  Loads the *embedded* metallib through exactly the same code path the plugin
//  uses (RunChromaTriMetalKernel), runs it on synthetic pixel buffers, and
//  compares every pixel against the CPU implementation in ColorTransfer.inl +
//  MatrixMath.hpp.
//
//  This is the "Metal == CPU" gate from HANDOFF §8 Phase 2 / §9 L1-8.
// =============================================================================
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

#include "../src/ColorScience.hpp"

extern "C" bool RunChromaTriMetalKernel(void* p_CmdQ, int p_Width, int p_Height,
                                        const float p_Matrix[9], int p_InTF, int p_OutTF,
                                        int p_Convert, int p_ClampNeg,
                                        const float* p_Input, float* p_Output);

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char* what)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("  FAIL %s\n", what);
    }
}

/// CPU reference: the same maths the plugin uses when Metal is unavailable.
void cpuReference(const std::vector<float>& in, std::vector<float>& out, int width,
                  int height, const float m[9], int inTF, int outTF, int convert,
                  int clampNeg)
{
    out.resize(in.size());
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const size_t i = ((size_t)y * width + x) * 4;
            float r = in[i + 0], g = in[i + 1], b = in[i + 2];
            if (convert) {
                r = ctm::log2linF(inTF, r);
                g = ctm::log2linF(inTF, g);
                b = ctm::log2linF(inTF, b);
            }
            float R = m[0] * r + m[1] * g + m[2] * b;
            float G = m[3] * r + m[4] * g + m[5] * b;
            float B = m[6] * r + m[7] * g + m[8] * b;
            if (clampNeg) {
                R = std::max(R, 0.0f);
                G = std::max(G, 0.0f);
                B = std::max(B, 0.0f);
            }
            if (convert) {
                R = ctm::lin2logF(outTF, R);
                G = ctm::lin2logF(outTF, G);
                B = ctm::lin2logF(outTF, B);
            }
            out[i + 0] = R;
            out[i + 1] = G;
            out[i + 2] = B;
            out[i + 3] = in[i + 3];
        }
    }
}

struct Case {
    int inTF;
    int outTF;
    int convert;
    int clampNeg;
};

/// Budget per case, expressed as a relative difference in linear light.
///
/// 1e-5 is far below the smallest visible step and below a 16-bit quantisation
/// level, so anything larger would be a genuine bug.  PQ gets its own, looser
/// budget: its inverse EOTF raises to the power 1/m1 = 6.28 and subtracts
/// `c2 - c3*np`, so a few ulps of pow() noise in single precision become ~2e-4
/// relative near 10 000 nits - which is still 2e-5 of PQ code, i.e. invisible.
double toleranceFor(const Case& c)
{
    const bool pq = (c.inTF == ctm::kTFPQ || c.outTF == ctm::kTFPQ);
    return pq ? 1e-3 : 1e-5;
}

double runCase(id<MTLCommandQueue> queue, int width, int height, const float m[9],
               const Case& c, double* worstOut)
{
    std::vector<float> in((size_t)width * height * 4);
    std::mt19937 rng(0xC0FFEEu + (unsigned)c.inTF * 131u + (unsigned)c.outTF);
    std::uniform_real_distribution<float> dist(-0.05f, 4.0f);
    for (size_t i = 0; i < in.size(); i += 4) {
        // Generate *valid* code values for the input curve: anything outside the
        // curve's own domain would be an undefined input for both paths.
        for (int k = 0; k < 3; ++k) {
            const float lin = dist(rng);
            in[i + k] = (c.inTF == ctm::kTFLinear) ? lin : ctm::lin2logF(c.inTF, lin);
        }
        in[i + 3] = 1.0f;
    }

    id<MTLBuffer> src = [queue.device newBufferWithBytes:in.data()
                                                  length:in.size() * sizeof(float)
                                                 options:MTLResourceStorageModeShared];
    id<MTLBuffer> dst = [queue.device newBufferWithLength:in.size() * sizeof(float)
                                                  options:MTLResourceStorageModeShared];
    if (src == nil || dst == nil) {
        check(false, "buffer allocation");
        return 0.0;
    }

    // Resolve's Metal path hands the plugin the *MTLBuffer object* as the image
    // data pointer (`getPixelData()`), which is why the kernel wrapper simply
    // re-interprets it (exactly like Resolve's own GainPlugin sample).  The test
    // therefore passes the buffer handles, not their contents pointer.
    const bool launched = RunChromaTriMetalKernel((void*)queue, width, height, m, c.inTF,
                                                  c.outTF, c.convert, c.clampNeg,
                                                  (const float*)src, (float*)dst);
    check(launched, "RunChromaTriMetalKernel returned true");

    // the plugin does not block; the host flushes the queue, here we wait
    // RunChromaTriMetalKernel committed its buffer to `queue`; nothing else is
    // pending, so waiting on the queue's last command buffer is enough: we just
    // re-read the memory after the GPU finished.  Use a fence command buffer.
    id<MTLCommandBuffer> fence = [queue commandBuffer];
    [fence commit];
    [fence waitUntilCompleted];

    std::vector<float> ref;
    cpuReference(in, ref, width, height, m, c.inTF, c.outTF, c.convert, c.clampNeg);

    const float* got = (const float*)dst.contents;

    // Compare in *linear light*, not in code value: every log/display encoding has
    // an infinite slope at 0, so a 1e-7 linear difference at a near-black pixel
    // whose value comes from cancellation between large matrix terms becomes a
    // 1e-5 code difference.  What matters for a grading node is the linear-light
    // difference relative to full scale (1.0 = diffuse white).
    double worstLinear = 0.0, worstCode = 0.0;
    size_t worstIdx = 0;
    for (size_t i = 0; i < ref.size(); ++i) {
        if (std::isnan(got[i]) || std::isnan(ref[i])) {
            std::printf("  FAIL NaN at %zu\n", i);
            ++g_failures;
            break;
        }
        const double codeDiff = std::fabs((double)got[i] - (double)ref[i]);
        const bool isColour = (i % 4) != 3;
        if (!isColour) {
            worstCode = std::max(worstCode, codeDiff);
            continue;
        }
        const double linGpu = (c.outTF == ctm::kTFLinear) ? (double)got[i]
                                                          : (double)ctm::log2linF(c.outTF, got[i]);
        const double linCpu = (c.outTF == ctm::kTFLinear) ? (double)ref[i]
                                                          : (double)ctm::log2linF(c.outTF, ref[i]);
        const double scale = std::max(1.0, std::fabs(linCpu));
        const double rel   = std::fabs(linGpu - linCpu) / scale;
        if (rel > worstLinear) {
            worstLinear = rel;
            worstCode   = codeDiff;
            worstIdx    = i;
        }
    }

    if (worstLinear > *worstOut) {
        *worstOut = worstLinear;
        std::printf("    new worst %.3e (code %.3e) at %zu (TF %d->%d, convert %d, clamp %d)\n",
                    worstLinear, worstCode, worstIdx, c.inTF, c.outTF, c.convert, c.clampNeg);
    }

    ++g_checks;
    if (!(worstLinear <= toleranceFor(c))) {
        ++g_failures;
        std::printf("  FAIL TF %d->%d linear diff %.3e > %.1e (code %.3e)\n", c.inTF,
                    c.outTF, worstLinear, toleranceFor(c), worstCode);
    }
    return worstLinear;
}

} // namespace

int main()
{
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (device == nil) {
            std::printf("RESULT: SKIP (no Metal device)\n");
            return 0;
        }
        std::printf("Metal device: %s\n", device.name.UTF8String);

        id<MTLCommandQueue> queue = [device newCommandQueue];
        if (queue == nil) {
            std::printf("RESULT: FAIL (no command queue)\n");
            return 1;
        }

        const int width = 197; // deliberately not a multiple of the thread width
        const int height = 43;

        const float identity[9] = {1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f};

        double worst = 0.0;
        std::printf("--- identity matrix, every transfer function ---\n");
        for (int tf = 0; tf < ctm::kTFCount; ++tf) {
            Case c{tf, tf, tf != ctm::kTFLinear ? 1 : 0, 0};
            runCase(queue, width, height, identity, c, &worst);
        }

        std::printf("--- real matrices from the triangle solver ---\n");
        std::mt19937 rng(4242u);
        for (int t = 0; t < 24; ++t) {
            ctm::Vec2 v[3];
            do {
                ctm::referenceVertices(v);
                std::uniform_real_distribution<double> scale(0.4, 1.6);
                for (int k = 0; k < 3; ++k) {
                    v[k].x *= scale(rng);
                    v[k].y *= scale(rng);
                }
            } while (!ctm::solveTriangle(v, ctm::TriangleMode::Target).ok());

            const ctm::Mat3 T = ctm::solveTriangleSafe(v, ctm::TriangleMode::Target);
            float m[9];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    m[i * 3 + j] = (float)T[i][j];

            const int inTF = t % ctm::kTFCount;
            const int outTF = (t * 7 + 3) % ctm::kTFCount;
            Case c{inTF, outTF, (inTF != 0 || outTF != 0) ? 1 : 0, t % 2};
            runCase(queue, width, height, m, c, &worst);
        }

        std::printf("--- gamut-converted matrices ---\n");
        for (int g = 0; g < ctm::kGamutCount; ++g) {
            const ctm::Mat3 M = ctm::buildPixelMatrix(ctm::Mat3{}, ctm::kGamutDaVinciWG, g);
            float m[9];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    m[i * 3 + j] = (float)M[i][j];
            Case c{ctm::kTFDaVinciIntermediate, ctm::kTFDaVinciIntermediate, 1, 0};
            runCase(queue, width, height, m, c, &worst);
        }

        std::printf("\nworst |GPU - CPU| over every case = %.3e\n", worst);
        std::printf("(per-case budget: 1e-5 linear-relative, 1e-3 for PQ - see toleranceFor)\n");

        std::printf("\n--------------------------------------------\n");
        std::printf("checks: %d   failures: %d\n", g_checks, g_failures);
        std::printf("%s\n", g_failures == 0 ? "RESULT: PASS" : "RESULT: FAIL");
        return g_failures == 0 ? 0 : 1;
    }
}
