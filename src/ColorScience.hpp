// =============================================================================
//  ColorScience.hpp — ChromaTri Matrix
//
//  Gamut catalogue (primaries -> RGB<->XYZ D65 matrices, Bradford adapted),
//  transfer function catalogue (shared with Metal through ColorTransfer.inl)
//  and the "compose the single 3x3 matrix that the pixel kernel executes"
//  helper.  See HANDOFF §4.
//
//  Everything in this file is header-only and free of OFX / Metal dependencies
//  so the unit tests can compile it stand-alone with clang++.
// =============================================================================
#ifndef CHROMATRI_COLOR_SCIENCE_HPP
#define CHROMATRI_COLOR_SCIENCE_HPP

#include <array>
#include <cmath>
#include <cstring>

#include "MatrixMath.hpp"

// --- transfer functions, compiled twice --------------------------------------
// float  : pixel paths (CPU render == Metal kernel, bit for bit)
// double : unit tests / reference maths
#define CTM_FLOAT float
#define CTM_PREFIX ctmf_
#include "ColorTransfer.inl"
#undef CTM_FLOAT
#undef CTM_PREFIX

#define CTM_FLOAT double
#define CTM_PREFIX ctmd_
#include "ColorTransfer.inl"
#undef CTM_FLOAT
#undef CTM_PREFIX

namespace ctm {

// -----------------------------------------------------------------------------
// gamut catalogue
// -----------------------------------------------------------------------------
enum GamutIndex : int {
    kGamutDaVinciWG = 0,
    kGamutACESAP0,
    kGamutACEScg,
    kGamutARRIWG3,
    kGamutARRIWG4,
    kGamutREDWG,
    kGamutSGamut3,
    kGamutSGamut3Cine,
    kGamutVGamut,
    kGamutEGamut,
    kGamutRec2020,
    kGamutP3D65,
    kGamutRec709,
    kGamutXYZ,
    kGamutCount
};

enum TransferIndex : int {
    kTFLinear = 0,
    kTFDaVinciIntermediate,
    kTFACEScct,
    kTFARRILogC3,
    kTFARRILogC4,
    kTFSLog3,
    kTFLog3G10,
    kTFVLog,
    kTFTLog,
    kTFFLog2,
    kTFAppleLog,
    kTFGamma22,
    kTFGamma24,
    kTFSRGB,
    kTFPQ,
    kTFHLG,
    kTFCount
};

inline const char* gamutName(int idx)
{
    static const char* kNames[kGamutCount] = {
        "DaVinci Wide Gamut",
        "ACES 2065-1 (AP0)",
        "ACEScg (AP1)",
        "ARRI Wide Gamut 3",
        "ARRI Wide Gamut 4",
        "REDWideGamutRGB",
        "Sony S-Gamut3",
        "Sony S-Gamut3.Cine",
        "Panasonic V-Gamut",
        "FilmLight E-Gamut",
        "Rec.2020",
        "P3-D65",
        "Rec.709 / sRGB",
        "CIE XYZ (D65)",
    };
    return (idx >= 0 && idx < kGamutCount) ? kNames[idx] : "Unknown";
}

inline const char* transferName(int idx)
{
    static const char* kNames[kTFCount] = {
        "Linear",
        "DaVinci Intermediate",
        "ACEScct",
        "ARRI LogC3 (EI 800)",
        "ARRI LogC4",
        "Sony S-Log3",
        "RED Log3G10",
        "Panasonic V-Log",
        "FilmLight T-Log",
        "Fuji F-Log2",
        "Apple Log",
        "Gamma 2.2",
        "Gamma 2.4",
        "sRGB",
        "ST.2084 PQ",
        "HLG",
    };
    return (idx >= 0 && idx < kTFCount) ? kNames[idx] : "Unknown";
}

// -----------------------------------------------------------------------------
// primaries  (CIE xy, 6 decimals — enough for < 1e-7 matrix agreement)
// -----------------------------------------------------------------------------
struct Primaries {
    double xr, yr;
    double xg, yg;
    double xb, yb;
    double xw, yw;
};

constexpr double kD65X = 0.3127, kD65Y = 0.3290;
constexpr double kD60X = 0.32168, kD60Y = 0.33767;

inline Primaries gamutPrimaries(int idx)
{
    switch (idx) {
    case kGamutDaVinciWG:
        return {0.8000, 0.3130, 0.1682, 0.9877, 0.0790, -0.1155, kD65X, kD65Y};
    case kGamutACESAP0:
        return {0.7347, 0.2653, 0.0000, 1.0000, 0.0001, -0.0770, kD60X, kD60Y};
    case kGamutACEScg:
        return {0.7130, 0.2930, 0.1650, 0.8300, 0.1280, 0.0440, kD60X, kD60Y};
    case kGamutARRIWG3:
        return {0.6840, 0.3130, 0.2210, 0.8480, 0.0861, -0.1020, kD65X, kD65Y};
    case kGamutARRIWG4:
        return {0.7347, 0.2653, 0.1424, 0.8576, 0.0991, -0.0308, kD65X, kD65Y};
    case kGamutREDWG:
        return {0.780308, 0.304253, 0.121595, 1.493994, 0.095612, -0.084589, kD65X, kD65Y};
    case kGamutSGamut3:
        return {0.7300, 0.2800, 0.1400, 0.8550, 0.1000, -0.0500, kD65X, kD65Y};
    case kGamutSGamut3Cine:
        return {0.7660, 0.2750, 0.2250, 0.8000, 0.0890, -0.0870, kD65X, kD65Y};
    case kGamutVGamut:
        return {0.7300, 0.2800, 0.1650, 0.8400, 0.1000, -0.0300, kD65X, kD65Y};
    case kGamutEGamut:
        return {0.8000, 0.3177, 0.1800, 0.9000, 0.0650, -0.0805, kD65X, kD65Y};
    case kGamutRec2020:
        return {0.7080, 0.2920, 0.1700, 0.7970, 0.1310, 0.0460, kD65X, kD65Y};
    case kGamutP3D65:
        return {0.6800, 0.3200, 0.2650, 0.6900, 0.1500, 0.0600, kD65X, kD65Y};
    case kGamutRec709:
        return {0.6400, 0.3300, 0.3000, 0.6000, 0.1500, 0.0600, kD65X, kD65Y};
    case kGamutXYZ:
    default:
        // CIE XYZ "primaries": the RGB->XYZ matrix is the identity.
        return {1.0, 0.0, 0.0, 1.0, 0.0, 0.0, kD65X, kD65Y};
    }
}

// -----------------------------------------------------------------------------
// colourimetry helpers
// -----------------------------------------------------------------------------
/// White point chromaticity -> XYZ with Y = 1.
inline void xyToXYZ(double x, double y, double out[3])
{
    const double safeY = (std::fabs(y) < 1e-9) ? 1e-9 : y;
    out[0] = x / safeY;
    out[1] = 1.0;
    out[2] = (1.0 - x - y) / safeY;
}

/// Bradford chromatic adaptation matrix (src white -> dst white), XYZ scaled.
inline Mat3 bradfordMatrix(const double srcWhiteXYZ[3], const double dstWhiteXYZ[3])
{
    static const Mat3 kB =
        {{ { 0.8951000,  0.2664000, -0.1614000},
           {-0.7502000,  1.7135000,  0.0367000},
           { 0.0389000, -0.0685000,  1.0296000} }};
    Mat3 kBInv;
    mat3Inverse(kB, kBInv);

    double srcCone[3], dstCone[3];
    mat3MulVec(kB, srcWhiteXYZ, srcCone);
    mat3MulVec(kB, dstWhiteXYZ, dstCone);

    Mat3 scale = mat3Identity();
    for (int i = 0; i < 3; ++i)
        scale[i][i] = (std::fabs(srcCone[i]) < 1e-12) ? 1.0 : dstCone[i] / srcCone[i];

    return mat3Mul(kBInv, mat3Mul(scale, kB));
}

/// Derive the RGB->XYZ matrix from primaries (standard "S" scaling method).
inline Mat3 primariesToXYZ(const Primaries& p, bool adaptToD65)
{
    if (p.xr == 1.0 && p.yr == 0.0 && p.xg == 0.0 && p.yg == 1.0)
        return mat3Identity(); // CIE XYZ pseudo-gamut

    auto channel = [](double x, double y, double out[3]) {
        const double safeY = (std::fabs(y) < 1e-9) ? 1e-9 : y;
        out[0] = x / safeY;
        out[1] = 1.0;
        out[2] = (1.0 - x - y) / safeY;
    };

    double r[3], g[3], b[3];
    channel(p.xr, p.yr, r);
    channel(p.xg, p.yg, g);
    channel(p.xb, p.yb, b);

    Mat3 M;
    for (int i = 0; i < 3; ++i) {
        M[i][0] = r[i];
        M[i][1] = g[i];
        M[i][2] = b[i];
    }

    double white[3];
    xyToXYZ(p.xw, p.yw, white);

    Mat3 MInv;
    if (!mat3Inverse(M, MInv))
        return mat3Identity();
    double S[3];
    mat3MulVec(MInv, white, S);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            M[i][j] *= S[j];

    if (adaptToD65 && (std::fabs(p.xw - kD65X) > 1e-9 || std::fabs(p.yw - kD65Y) > 1e-9)) {
        double src[3], dst[3];
        xyToXYZ(p.xw, p.yw, src);
        xyToXYZ(kD65X, kD65Y, dst);
        M = mat3Mul(bradfordMatrix(src, dst), M);
    }
    return M;
}

/// RGB -> XYZ (D65) for the given gamut.  Cached per index.
inline const Mat3& rgbToXYZ(int gamut)
{
    static const std::array<Mat3, kGamutCount> cache = []() {
        std::array<Mat3, kGamutCount> table{};
        for (int i = 0; i < kGamutCount; ++i)
            table[i] = primariesToXYZ(gamutPrimaries(i), true);
        return table;
    }();
    if (gamut < 0 || gamut >= kGamutCount)
        gamut = kGamutDaVinciWG;
    return cache[gamut];
}

/// XYZ (D65) -> RGB for the given gamut.  Cached per index.
inline const Mat3& xyzToRGB(int gamut)
{
    static const std::array<Mat3, kGamutCount> cache = []() {
        std::array<Mat3, kGamutCount> table{};
        for (int i = 0; i < kGamutCount; ++i) {
            Mat3 inv;
            if (!mat3Inverse(rgbToXYZ(i), inv))
                inv = mat3Identity();
            table[i] = inv;
        }
        return table;
    }();
    if (gamut < 0 || gamut >= kGamutCount)
        gamut = kGamutDaVinciWG;
    return cache[gamut];
}

/// CIE Y (luminance) coefficients of the gamut, i.e. row 1 of RGB->XYZ(D65).
inline void lumaCoefficients(int gamut, double out[3])
{
    const Mat3& m = rgbToXYZ(gamut);
    out[0] = m[1][0];
    out[1] = m[1][1];
    out[2] = m[1][2];
}

// -----------------------------------------------------------------------------
// transfer function wrappers
// -----------------------------------------------------------------------------
inline float lin2logF(int tf, float x)   { return ctmf_lin2log(tf, x); }
inline float log2linF(int tf, float x)   { return ctmf_log2lin(tf, x); }
inline double lin2logD(int tf, double x) { return ctmd_lin2log(tf, x); }
inline double log2linD(int tf, double x) { return ctmd_log2lin(tf, x); }

// -----------------------------------------------------------------------------
// the single matrix the pixel kernel executes
//
//   The equilateral triangle matrix T always acts in ACEScg (AP1, D65-adapted)
//   under the hood so that identical vertex edits produce identical physical
//   colour transforms regardless of the timeline's Input Gamut:
//
//         M = M_AP1->Out * T * M_In->AP1
//
//   When T == I and Output == Input, M short-circuits to exact identity.
//   Because M_In->AP1, T, and M_AP1->Out all map D65 [1,1,1]^T -> [1,1,1]^T,
//   the composed matrix M still has row sums strictly equal to 1.0.
//
// `outGamut` < 0 means "Same as Input".
// -----------------------------------------------------------------------------
constexpr int kMatrixWorkingGamut = kGamutACEScg;

inline Mat3 buildPixelMatrix(const Mat3& T, int inGamut, int outGamut)
{
    if (inGamut < 0 || inGamut >= kGamutCount)
        inGamut = kGamutDaVinciWG;
    const int effOut = (outGamut < 0 || outGamut >= kGamutCount) ? inGamut : outGamut;

    if (effOut == inGamut && matrixIsIdentity(T, 1e-12))
        return mat3Identity();

    const Mat3 inToWork  = (inGamut == kMatrixWorkingGamut)
                               ? mat3Identity()
                               : mat3Mul(xyzToRGB(kMatrixWorkingGamut), rgbToXYZ(inGamut));
    const Mat3 workToOut = (effOut == kMatrixWorkingGamut)
                               ? mat3Identity()
                               : mat3Mul(xyzToRGB(effOut), rgbToXYZ(kMatrixWorkingGamut));
    return mat3Mul(workToOut, mat3Mul(T, inToWork));
}

/// True when the plugin is a pure pass-through given these settings.
inline bool isIdentityConfig(int inGamut, int inOETF, int outGamut, int outOETF)
{
    const bool sameGamut = (outGamut < 0 || outGamut == inGamut);
    const bool sameTF    = (outOETF < 0 || outOETF == inOETF);
    const bool gamutIsXYZtoXYZ = (inGamut == kGamutXYZ && (outGamut < 0 || outGamut == kGamutXYZ));
    (void)gamutIsXYZtoXYZ;
    return sameGamut && sameTF;
}

} // namespace ctm

#endif // CHROMATRI_COLOR_SCIENCE_HPP
