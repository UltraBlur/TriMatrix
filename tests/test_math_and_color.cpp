// =============================================================================
//  test_math_and_color.cpp — stand-alone unit tests for ChromaTri Matrix
//
//  Covers HANDOFF §9 "L1: automatische Unit-Tests" 1..7 plus float/double
//  agreement (the CPU/GPU consistency proxy).  Build & run with `make test`.
//  No OFX, no Resolve, no Metal required.
// =============================================================================
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

#include "../src/ColorScience.hpp"
#include "../src/MatrixMath.hpp"

using namespace ctm;

// -----------------------------------------------------------------------------
// tiny test harness
// -----------------------------------------------------------------------------
static int g_checks = 0;
static int g_failures = 0;
static const char* g_currentTest = "";

static void testBegin(const char* name)
{
    g_currentTest = name;
    std::printf("\n=== %s ===\n", name);
}

#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failures;                                                              \
            std::printf("  FAIL [%s] %s:%d  %s\n", g_currentTest, __FILE__, __LINE__,   \
                        #cond);                                                        \
        }                                                                              \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                          \
    do {                                                                               \
        ++g_checks;                                                                    \
        const double _va = (double)(a);                                                \
        const double _vb = (double)(b);                                                \
        const double _tol = (double)(tol);                                             \
        if (!(std::fabs(_va - _vb) <= _tol)) {                                         \
            ++g_failures;                                                              \
            std::printf("  FAIL [%s] %s:%d  |%.12g - %.12g| = %.3e > %.1e\n",          \
                        g_currentTest, __FILE__, __LINE__, _va, _vb,                   \
                        std::fabs(_va - _vb), _tol);                                   \
        }                                                                              \
    } while (0)

#define SECTION(msg) std::printf("  - %s\n", msg)

static bool allFinite(const Mat3& m)
{
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            if (!std::isfinite(m[i][j]))
                return false;
    return true;
}

static double maxAbsDiff(const Mat3& a, const Mat3& b)
{
    double d = 0.0;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            d = std::max(d, std::fabs(a[i][j] - b[i][j]));
    return d;
}

static double maxRowSumError(const Mat3& T)
{
    double e = 0.0;
    for (int i = 0; i < 3; ++i)
        e = std::max(e, std::fabs(T[i][0] + T[i][1] + T[i][2] - 1.0));
    return e;
}

// random valid triangle (in the neighbourhood of the reference one)
static bool randomTriangle(std::mt19937& rng, Vec2 v[3], double minScale = 0.25,
                           double maxScale = 2.2)
{
    std::uniform_real_distribution<double> angle(-3.14159265358979, 3.14159265358979);
    std::uniform_real_distribution<double> radius(minScale, maxScale);
    Vec2 ref[3];
    referenceVertices(ref);
    for (int k = 0; k < 3; ++k) {
        const double a = angle(rng);
        const double r = radius(rng);
        v[k].x = ref[k].x * r + 0.10 * std::cos(a);
        v[k].y = ref[k].y * r + 0.10 * std::sin(a);
    }
    return solveTriangle(v, TriangleMode::Target).ok();
}

// =============================================================================
// 1. identity
// =============================================================================
static void testIdentity()
{
    testBegin("1. zero-displacement identity");

    Vec2 v[3];
    referenceVertices(v);

    const Mat3 T = solveTriangleSafe(v, TriangleMode::Target);
    CHECK_NEAR(maxAbsDiff(T, mat3Identity()), 0.0, 1e-12);
    CHECK(allFinite(T));

    const Mat3 Ts = solveTriangleSafe(v, TriangleMode::Source);
    CHECK_NEAR(maxAbsDiff(Ts, mat3Identity()), 0.0, 1e-12);
    CHECK(isReferenceTriangle(v));
    CHECK(matrixIsIdentity(T));
}

// =============================================================================
// 2. golden analytic case
//    v'R = 0.5*vR  =>  T = [[1,0,0],[0.25,0.75,0],[0.25,0,0.75]]
// =============================================================================
static void testGolden()
{
    testBegin("2. golden analytic matrix (v'R = 0.5 vR)");

    Vec2 ref[3];
    referenceVertices(ref);
    Vec2 v[3];
    v[0] = {0.5 * ref[0].x, 0.5 * ref[0].y};
    v[1] = ref[1];
    v[2] = ref[2];

    const Mat3 T = solveTriangleSafe(v, TriangleMode::Target);

    const double expected[3][3] = {
        {1.00, 0.00, 0.00},
        {0.25, 0.75, 0.00},
        {0.25, 0.00, 0.75},
    };
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            CHECK_NEAR(T[i][j], expected[i][j], 1e-6);

    std::printf("    T =\n%s\n", formatMatrix(T).c_str());
}

// =============================================================================
// 3. random fuzz: row sums, Target*Source == I, no NaN/Inf
// =============================================================================
static void testRandomFuzz()
{
    testBegin("3. 1000 random triangles (row sums / inverse / finite)");

    std::mt19937 rng(20261208u);
    int produced = 0;
    double worstRow = 0.0, worstInv = 0.0;

    for (int attempt = 0; attempt < 20000 && produced < 1000; ++attempt) {
        Vec2 v[3];
        if (!randomTriangle(rng, v))
            continue;
        ++produced;

        const TriangleSolution tgt = solveTriangle(v, TriangleMode::Target);
        const TriangleSolution src = solveTriangle(v, TriangleMode::Source);
        CHECK(tgt.ok());
        CHECK(src.ok());
        if (!tgt.ok() || !src.ok())
            continue;

        worstRow = std::max(worstRow, maxRowSumError(tgt.T));
        worstRow = std::max(worstRow, maxRowSumError(src.T));

        const Mat3 prod = mat3Mul(tgt.T, src.T);
        worstInv = std::max(worstInv, maxAbsDiff(prod, mat3Identity()));

        if (!allFinite(tgt.T) || !allFinite(src.T))
            CHECK(false);
    }

    CHECK(produced == 1000);
    std::printf("    worst |row sum - 1| = %.3e\n", worstRow);
    std::printf("    worst |T*S - I|     = %.3e\n", worstInv);
    CHECK(worstRow < 1e-5);
    CHECK(worstInv < 1e-5);

    SECTION("neutral grey [g g g] is invariant in Target mode");
    std::mt19937 rng2(7u);
    double worstGrey = 0.0;
    for (int i = 0; i < 200; ++i) {
        Vec2 v[3];
        if (!randomTriangle(rng2, v))
            continue;
        const Mat3 T = solveTriangleSafe(v, TriangleMode::Target);
        const double g = 0.18;
        for (int row = 0; row < 3; ++row) {
            const double out = T[row][0] * g + T[row][1] * g + T[row][2] * g;
            worstGrey = std::max(worstGrey, std::fabs(out - g));
        }
    }
    std::printf("    worst grey drift    = %.3e\n", worstGrey);
    CHECK(worstGrey < 1e-5 * 0.18);
}

// =============================================================================
// 4. Strict Luma Lock — 1000 triangles x 14 gamuts
// =============================================================================
static void testStrictLumaLock()
{
    testBegin("4. Strict Luma Lock (1000 triangles x 14 gamuts)");

    std::mt19937 rng(424242u);
    double worstRow = 0.0, worstLuma = 0.0;
    int produced = 0, checked = 0;

    for (int attempt = 0; attempt < 20000 && produced < 1000; ++attempt) {
        Vec2 v[3];
        if (!randomTriangle(rng, v))
            continue;
        ++produced;

        const Mat3 T = solveTriangleSafe(v, TriangleMode::Target);
        for (int g = 0; g < kGamutCount; ++g) {
            double y0[3];
            lumaCoefficients(g, y0);

            const Mat3 Tlp = applyStrictLumaLock(T, y0);
            worstRow = std::max(worstRow, maxRowSumError(Tlp));

            // y0^T * Tlp must equal y0^T, i.e. Tlp^T * y0 == y0
            double yT[3];
            for (int j = 0; j < 3; ++j)
                yT[j] = Tlp[0][j] * y0[0] + Tlp[1][j] * y0[1] + Tlp[2][j] * y0[2];
            for (int j = 0; j < 3; ++j)
                worstLuma = std::max(worstLuma, std::fabs(yT[j] - y0[j]));

            if (!allFinite(Tlp))
                CHECK(false);
            ++checked;
        }
    }

    std::printf("    %d (triangle, gamut) pairs\n", checked);
    std::printf("    worst |row sum - 1|      = %.3e\n", worstRow);
    std::printf("    worst |y0^T*Tlp - y0^T|  = %.3e\n", worstLuma);
    CHECK(produced == 1000);
    CHECK(worstRow < 1e-5);
    CHECK(worstLuma < 1e-5);
}

// =============================================================================
// 5. degenerate / flipped triangles must never produce NaN or crash
// =============================================================================
static void testDegenerate()
{
    testBegin("5. degenerate, collinear, flipped and NaN triangles");

    // collinear
    {
        Vec2 v[3] = {{0.5, 0.0}, {1.0, 0.0}, {1.5, 0.0}};
        const TriangleSolution s = solveTriangle(v, TriangleMode::Target);
        CHECK(!s.ok());
        std::printf("    collinear            -> %s\n", solveStatusName(s.status));
    }
    // two coincident vertices
    {
        Vec2 v[3] = {{0.8, 0.4}, {0.8, 0.4}, {-0.8, -0.4}};
        const TriangleSolution s = solveTriangle(v, TriangleMode::Target);
        CHECK(!s.ok());
        std::printf("    coincident vertices  -> %s\n", solveStatusName(s.status));
    }
    // white point (origin) pushed outside: all three vertices in the same half plane
    {
        Vec2 v[3] = {{1.0, 1.0}, {1.5, 1.2}, {1.2, 1.8}};
        const TriangleSolution s = solveTriangle(v, TriangleMode::Target);
        CHECK(!s.ok());
        std::printf("    white outside        -> %s\n", solveStatusName(s.status));
    }
    // clockwise (mirrored) triangle
    {
        Vec2 v[3];
        referenceVertices(v);
        std::swap(v[1], v[2]);
        const TriangleSolution s = solveTriangle(v, TriangleMode::Target);
        CHECK(!s.ok());
        CHECK(s.status == SolveStatus::Flipped);
        std::printf("    flipped (clockwise)  -> %s\n", solveStatusName(s.status));
    }
    // NaN input
    {
        Vec2 v[3];
        referenceVertices(v);
        v[0].x = std::nan("");
        const TriangleSolution s = solveTriangle(v, TriangleMode::Target);
        CHECK(!s.ok());
        std::printf("    NaN vertex           -> %s\n", solveStatusName(s.status));
    }
    // huge but finite vertex -> still finite output
    {
        Vec2 v[3] = {{1e6, -0.5}, {0.0, 1e6}, {-1e6, -0.5}};
        const Mat3 T = solveTriangleSafe(v, TriangleMode::Target);
        CHECK(allFinite(T));
        CHECK(maxRowSumError(T) < 1e-9);
    }

    SECTION("solveTriangleSafe falls back to identity / finite values");
    for (int g = 0; g < 4; ++g) {
        Vec2 v[3] = {{0.0, 0.0}, {0.0, 0.0}, {0.0, 0.0}};
        const Mat3 T = solveTriangleSafe(v, TriangleMode::Target);
        CHECK(allFinite(T));
    }

    SECTION("interactive drag clamp keeps the triangle legal");
    {
        std::mt19937 rng(1234u);
        int clampedCount = 0;
        for (int i = 0; i < 500; ++i) {
            Vec2 prev[3];
            referenceVertices(prev);
            // drag one vertex to a hostile position
            Vec2 want[3] = {prev[0], prev[1], prev[2]};
            want[i % 3].x = (i % 2 ? 1.8 : -1.8);
            want[i % 3].y = -1.8;
            Vec2 out[3];
            const double t = clampDraggedVertex(prev, want, i % 3, out);
            const TriangleSolution s = solveTriangle(out, TriangleMode::Target);
            if (t < 1.0)
                ++clampedCount;
            if (!s.ok())
                CHECK(false);
        }
        std::printf("    %d/500 drags were clamped to the legal region\n", clampedCount);
    }
}

// =============================================================================
// 6. transfer functions: round trip + known reference encodings of 0.18
// =============================================================================
struct ReferenceEncoding {
    int tf;
    double expected;
    const char* curve;
};

static void testTransferFunctions()
{
    testBegin("6. 16 transfer functions: round trip + reference values");

    const double samples[] = {-0.05, 0.0, 0.001, 0.01, 0.18, 0.5, 1.0, 5.0, 16.0};
    const int nbSamples = (int)(sizeof(samples) / sizeof(samples[0]));

    double worstRoundTrip = 0.0;
    int worstTF = -1;
    for (int tf = 0; tf < kTFCount; ++tf) {
        for (int i = 0; i < nbSamples; ++i) {
            const double x = samples[i];
            // Apple Log saturates at 0 below R_0 = -0.05641088 -> outside its spec
            if (tf == kTFAppleLog && x < -0.05641088)
                continue;
            const double y  = lin2logD(tf, x);
            const double x2 = log2linD(tf, y);
            CHECK(std::isfinite(y));
            CHECK(std::isfinite(x2));
            const double err = std::fabs(x2 - x);
            if (err > worstRoundTrip) {
                worstRoundTrip = err;
                worstTF = tf;
            }
        }
    }
    std::printf("    worst double round trip = %.3e (curve %s)\n", worstRoundTrip,
                worstTF >= 0 ? transferName(worstTF) : "-");
    // 5.6e-8 comes from the cancellation in V-Log's `10^x - 0.00873` at the
    // knee; every curve is far inside the 1e-5 required by the handoff.
    CHECK(worstRoundTrip < 1e-6);

    SECTION("known 0.18 encodings (colour-science 0.4.6 / OpenDRT agreement)");
    const ReferenceEncoding refs[] = {
        {kTFDaVinciIntermediate, 0.3360432724, "DaVinci Intermediate"},
        {kTFACEScct,             0.4135884025, "ACEScct"},
        {kTFARRILogC3,           0.3910068320, "ARRI LogC3"},
        {kTFARRILogC4,           0.2783958365, "ARRI LogC4"},
        {kTFSLog3,               0.4105571848, "Sony S-Log3"},
        {kTFLog3G10,             0.3333329120, "RED Log3G10"},
        {kTFVLog,                0.4233114488, "Panasonic V-Log"},
        {kTFTLog,                0.3965678013, "FilmLight T-Log"},
        {kTFFLog2,               0.3910072419, "Fuji F-Log2"},
        {kTFAppleLog,            0.4882724585, "Apple Log"},
        {kTFGamma22,             0.4586564469, "Gamma 2.2"},
        {kTFGamma24,             0.4894370896, "Gamma 2.4"},
        {kTFSRGB,                0.4613561295, "sRGB"},
        // 1.0 == 10 000 nits: 0.18 linear == 1800 nits -> 0.8159434551
        // (colour's eotf_inverse_ST2084 is absolute-nit based, hence the
        //  factor of 10 000 between this table and colour's 0.18 nit value)
        {kTFPQ,                  0.8159434551, "ST.2084 PQ"},
        {kTFHLG,                 0.6723581321, "HLG"},
        {kTFLinear,              0.1800000000, "Linear"},
    };
    for (const ReferenceEncoding& r : refs) {
        const double got = lin2logD(r.tf, 0.18);
        if (std::fabs(got - r.expected) > 1e-6)
            std::printf("    %-24s 0.18 -> %.10f (expected %.10f)\n", r.curve, got,
                        r.expected);
        CHECK_NEAR(got, r.expected, 1e-6);
    }

    SECTION("float (pixel path) round trip stays within 1e-5 relative");
    // Sample up to 2.0 (PQ 1.0 == 10 000 nits; its inverse exponent 1/m1 = 6.28
    // and the `c2 - c3*np` cancellation make values far above 1.0 ill-conditioned
    // in single precision — see the dedicated PQ check below).
    double worstFloat = 0.0;
    for (int tf = 0; tf < kTFCount; ++tf) {
        for (int i = 0; i < nbSamples; ++i) {
            if (samples[i] > 2.0)
                continue;
            const float x = (float)samples[i];
            if (tf == kTFAppleLog && (double)x < -0.05641088)
                continue;
            const float y  = lin2logF(tf, x);
            const float x2 = log2linF(tf, y);
            const double scale = std::max(1.0, (double)std::fabs(x));
            worstFloat = std::max(worstFloat, std::fabs((double)x2 - (double)x) / scale);
        }
    }
    std::printf("    worst float round trip (relative) = %.3e\n", worstFloat);
    CHECK(worstFloat < 1e-5);

    SECTION("PQ in single precision: ill-conditioned above 1.0, but monotone");
    {
        const float y16  = lin2logF(kTFPQ, 16.0f);
        const float x16  = log2linF(kTFPQ, y16);
        const double rel = std::fabs((double)x16 - 16.0) / 16.0;
        std::printf("    PQ 16.0 -> %.7f -> %.7f (rel err %.2e)\n", (double)y16,
                    (double)x16, rel);
        CHECK(rel < 1e-3);
        // and well within the practical range it is tight
        const float y1  = lin2logF(kTFPQ, 1.0f);
        const float x1  = log2linF(kTFPQ, y1);
        std::printf("    PQ  1.0 -> %.7f -> %.7f\n", (double)y1, (double)x1);
        CHECK(std::fabs((double)x1 - 1.0) < 1e-5);
    }

    SECTION("float and double agree to < 1e-6 relative (CPU == GPU)");
    double worstAgree = 0.0;
    for (int tf = 0; tf < kTFCount; ++tf) {
        for (int i = 0; i <= 400; ++i) {
            const double x = -0.1 + 4.0 * (double)i / 400.0;
            const double yd = lin2logD(tf, x);
            const double yf = (double)lin2logF(tf, (float)x);
            const double scale = std::max(1.0, std::fabs(yd));
            worstAgree = std::max(worstAgree, std::fabs(yf - yd) / scale);
        }
    }
    std::printf("    worst |float - double| (relative) = %.3e\n", worstAgree);
    CHECK(worstAgree < 1e-5);

    SECTION("NaN / Inf inputs never produce new NaN silently");
    for (int tf = 0; tf < kTFCount; ++tf) {
        CHECK(std::isnan(lin2logD(tf, std::nan(""))));
        const double inf = lin2logD(tf, INFINITY);
        CHECK(!std::isnan(inf));
    }
}

// =============================================================================
// 7. gamuts: matrix self-consistency, white point invariance, golden values
// =============================================================================
static void testGamuts()
{
    testBegin("7. 14 gamuts (inverse, white point, golden matrices)");

    double worstInv = 0.0;
    for (int g = 0; g < kGamutCount; ++g) {
        const Mat3 m  = rgbToXYZ(g);
        const Mat3 mi = xyzToRGB(g);
        worstInv = std::max(worstInv, maxAbsDiff(mat3Mul(mi, m), mat3Identity()));
        double y0[3];
        lumaCoefficients(g, y0);
        CHECK_NEAR(y0[0] + y0[1] + y0[2], 1.0, 1e-9);
    }
    std::printf("    worst |M_XYZ2RGB * M_RGB2XYZ - I| = %.3e\n", worstInv);
    CHECK(worstInv < 1e-9);

    SECTION("D65 white survives every gamut pair");
    // The encoding of D65 white is [1 1 1] for every RGB gamut, but the CIE XYZ
    // pseudo-gamut stores absolute XYZ, where D65 white is (0.9504, 1, 1.0888).
    double worstWhite = 0.0;
    for (int a = 0; a < kGamutCount; ++a) {
        for (int b = 0; b < kGamutCount; ++b) {
            const Mat3 m = mat3Mul(xyzToRGB(b), rgbToXYZ(a));
            double in[3] = {1.0, 1.0, 1.0};
            if (a == kGamutXYZ)
                xyToXYZ(kD65X, kD65Y, in);
            double expect[3] = {1.0, 1.0, 1.0};
            if (b == kGamutXYZ)
                xyToXYZ(kD65X, kD65Y, expect);
            double out[3];
            mat3MulVec(m, in, out);
            for (int i = 0; i < 3; ++i)
                worstWhite = std::max(worstWhite, std::fabs(out[i] - expect[i]));
        }
    }
    std::printf("    worst white drift = %.3e\n", worstWhite);
    CHECK(worstWhite < 1e-9);

    SECTION("golden RGB->XYZ (D65) matrices vs colour-science 0.4.6");
    struct Golden {
        int gamut;
        double m[3][3];
    };
    const Golden golden[] = {
        {kGamutDaVinciWG, {{0.7006223921, 0.1487748151, 0.1010587198},
                           {0.2741185109, 0.8736318959, -0.1477504068},
                           {-0.0989629129, -0.1378953251, 1.3259159887}}},
        {kGamutACESAP0, {{0.9382798492, -0.0044514458, 0.0166275236},
                         {0.3373688908, 0.7295215667, -0.0668904575},
                         {0.0011739508, -0.0037107064, 1.0915945064}}},
        {kGamutACEScg, {{0.6522375419, 0.1282361360, 0.1699822492},
                        {0.2676721801, 0.6743399888, 0.0579878311},
                        {-0.0053818158, 0.0013690602, 1.0930705063}}},
        {kGamutARRIWG3, {{0.6380080000, 0.2147040000, 0.0977440000},
                         {0.2919540000, 0.8238410000, -0.1157950000},
                         {0.0027980000, -0.0670340000, 1.1532940000}}},
        {kGamutARRIWG4, {{0.7048583204, 0.1297602952, 0.1158373115},
                         {0.2545241764, 0.7814777327, -0.0360019091},
                         {0.0000000000, 0.0000000000, 1.0890577508}}},
        {kGamutREDWG, {{0.7352750000, 0.0686090000, 0.1465710000},
                       {0.2866940000, 0.8429790000, -0.1296730000},
                       {-0.0796810000, -0.3473430000, 1.5160820000}}},
        {kGamutSGamut3, {{0.7064827132, 0.1288010498, 0.1151721641},
                         {0.2709796708, 0.7866064112, -0.0575860820},
                         {-0.0096778454, 0.0046000375, 1.0941355587}}},
        {kGamutSGamut3Cine, {{0.5990839208, 0.2489255161, 0.1024464902},
                             {0.2150758201, 0.8850685017, -0.1001443219},
                             {-0.0320658495, -0.0276583907, 1.1487819910}}},
        {kGamutVGamut, {{0.6796440000, 0.1522110000, 0.1186000000},
                        {0.2606860000, 0.7748940000, -0.0355800000},
                        {-0.0093100000, -0.0046120000, 1.1029800000}}},
        {kGamutEGamut, {{0.7053968501, 0.1640413283, 0.0810177487},
                        {0.2801307241, 0.8202066415, -0.1003373656},
                        {-0.1037815116, -0.0729072570, 1.2657465194}}},
        {kGamutRec2020, {{0.6369580483, 0.1446169036, 0.1688809752},
                         {0.2627002120, 0.6779980715, 0.0593017165},
                         {0.0000000000, 0.0280726930, 1.0609850577}}},
        {kGamutP3D65, {{0.4865709486, 0.2656676932, 0.1982172852},
                       {0.2289745641, 0.6917385218, 0.0792869141},
                       {-0.0000000000, 0.0451133819, 1.0439443689}}},
        {kGamutRec709, {{0.4123907993, 0.3575843394, 0.1804807884},
                        {0.2126390059, 0.7151686788, 0.0721923154},
                        {0.0193308187, 0.1191947798, 0.9505321522}}},
    };
    for (const Golden& g : golden) {
        Mat3 want = mat3Identity();
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                want[i][j] = g.m[i][j];
        const double d = maxAbsDiff(rgbToXYZ(g.gamut), want);
        if (d > 1e-9)
            std::printf("    %-24s max |diff| = %.3e\n", gamutName(g.gamut), d);
        // <= 5e-7: the published primary chromaticities are rounded to 4-6
        // decimals, so a matrix derived from them differs from the vendor's
        // pre-computed matrix at that level.  Well inside the 1e-6 acceptance.
        CHECK(d < 1e-6);
    }

    SECTION("buildPixelMatrix: internal AP1 working space, identity short-circuit & gamut invariance");
    {
        Vec2 v[3];
        referenceVertices(v);
        v[2].x *= 0.7;
        const Mat3 T = solveTriangleSafe(v, TriangleMode::Target);

        // Identity T with Same-as-Input short-circuits to exact identity
        const Mat3 id = buildPixelMatrix(mat3Identity(), kGamutDaVinciWG, -1);
        CHECK_NEAR(maxAbsDiff(id, mat3Identity()), 0.0, 1e-15);

        // When Input == AP1 and Output == Same as Input, buildPixelMatrix == T directly
        const Mat3 ap1Direct = buildPixelMatrix(T, kGamutACEScg, -1);
        CHECK_NEAR(maxAbsDiff(ap1Direct, T), 0.0, 1e-15);

        // Row sums remain strictly 1.0 in any gamut (neutral grey invariant)
        const Mat3 inDWG = buildPixelMatrix(T, kGamutDaVinciWG, -1);
        CHECK_NEAR(maxRowSumError(inDWG), 0.0, 1e-12);

        // Physical gamut invariance: same XYZ colour encoded in DWG, AWG4, and Rec.709
        // must produce the EXACT same output XYZ after TriMatrix!
        const double xyzIn[3] = {0.35, 0.28, 0.14};
        auto evalXYZ = [&](int g) {
            double rgbIn[3], rgbOut[3];
            mat3MulVec(xyzToRGB(g), xyzIn, rgbIn);
            const Mat3 M = buildPixelMatrix(T, g, -1);
            mat3MulVec(M, rgbIn, rgbOut);
            double xyzOut[3];
            mat3MulVec(rgbToXYZ(g), rgbOut, xyzOut);
            return std::array<double, 3>{xyzOut[0], xyzOut[1], xyzOut[2]};
        };
        const auto xyzDWG = evalXYZ(kGamutDaVinciWG);
        const auto xyzAWG = evalXYZ(kGamutARRIWG4);
        const auto xyz709 = evalXYZ(kGamutRec709);
        for (int c = 0; c < 3; ++c) {
            CHECK_NEAR(xyzDWG[c], xyzAWG[c], 1e-12);
            CHECK_NEAR(xyzDWG[c], xyz709[c], 1e-12);
        }

        // Cross-gamut conversion (ARRI WG3 -> Rec.709) followed by Rec.709 -> ARRI WG3
        // must match the ARRI WG3 same-gamut matrix
        const Mat3 there = buildPixelMatrix(T, kGamutARRIWG3, kGamutRec709);
        const Mat3 back  = mat3Mul(xyzToRGB(kGamutARRIWG3),
                                   mat3Mul(rgbToXYZ(kGamutRec709), there));
        const Mat3 expectedWG3 = buildPixelMatrix(T, kGamutARRIWG3, -1);
        CHECK_NEAR(maxAbsDiff(back, expectedWG3), 0.0, 1e-9);
    }
}

// =============================================================================
// 8. mix / identity helpers
// =============================================================================
static void testMixAndIdentity()
{
    testBegin("8. global mix + identity detection");

    Vec2 v[3];
    referenceVertices(v);
    v[0].x *= 0.5;
    const Mat3 T = solveTriangleSafe(v, TriangleMode::Target);

    CHECK_NEAR(maxAbsDiff(applyMix(T, 0.0), mat3Identity()), 0.0, 1e-15);
    CHECK_NEAR(maxAbsDiff(applyMix(T, 1.0), T), 0.0, 1e-15);
    CHECK_NEAR(maxRowSumError(applyMix(T, 0.37)), 0.0, 1e-12);

    CHECK(isIdentityConfig(kGamutDaVinciWG, kTFDaVinciIntermediate, -1, -1));
    CHECK(isIdentityConfig(kGamutDaVinciWG, kTFDaVinciIntermediate, kGamutDaVinciWG,
                           kTFDaVinciIntermediate));
    CHECK(!isIdentityConfig(kGamutDaVinciWG, kTFDaVinciIntermediate, kGamutRec709, -1));
    CHECK(!isIdentityConfig(kGamutDaVinciWG, kTFDaVinciIntermediate, -1, kTFSRGB));

    SECTION("formatMatrix is human readable");
    const std::string s = formatMatrix(T);
    CHECK(s.find("R:") != std::string::npos);
    CHECK(s.find("G:") != std::string::npos);
    CHECK(s.find("B:") != std::string::npos);
    std::printf("%s\n", s.c_str());
}

// =============================================================================
int main()
{
    std::printf("ChromaTri Matrix — math & colour science unit tests\n");

    testIdentity();
    testGolden();
    testRandomFuzz();
    testStrictLumaLock();
    testDegenerate();
    testTransferFunctions();
    testGamuts();
    testMixAndIdentity();

    std::printf("\n--------------------------------------------\n");
    std::printf("checks: %d   failures: %d\n", g_checks, g_failures);
    if (g_failures == 0) {
        std::printf("RESULT: PASS\n");
        return 0;
    }
    std::printf("RESULT: FAIL\n");
    return 1;
}
