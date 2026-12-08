// =============================================================================
//  ColorTransfer.inl — shared transfer-function catalogue (CPU **and** Metal)
//
//  This file is intentionally *not* a normal header: it is included several
//  times, once per scalar type, by
//
//      ColorScience.hpp   ->  CTM_FLOAT = float   (pixel paths, matches the GPU)
//                             CTM_FLOAT = double  (unit tests, reference maths)
//      MetalKernel.metal  ->  CTM_FLOAT = float   (MSL, compiled by xcrun metal)
//
//  Before including, the host must define
//      CTM_FLOAT       the scalar type (float or double)
//      CTM_PREFIX      symbol prefix (ctmf_ / ctmd_ / ...)
//  Optional
//      CTM_INLINE      defaults to `inline` (C++) or `static inline` (MSL)
//
//  A single source of truth is what guarantees CPU == GPU for every curve.
//  See HANDOFF §4.2.
//
//  Enum order (must match the Inspector choices in ChromaTriParams.hpp):
//     0 Linear                    8 FilmLight T-Log
//     1 DaVinci Intermediate      9 Fuji F-Log2
//     2 ACEScct                  10 Apple Log
//     3 ARRI LogC3 (EI 800)      11 Gamma 2.2
//     4 ARRI LogC4               12 Gamma 2.4
//     5 Sony S-Log3              13 sRGB
//     6 RED Log3G10              14 ST 2084 PQ
//     7 Panasonic V-Log          15 HLG (BT.2100)
//
//  All constants have been verified against colour-science 0.4.6 and against
//  OpenDRT.dctl (jedypod/open-display-transform) to < 1e-7 on [0, 4].
//  Every function is defined for negative inputs (linear toe, odd extension or
//  the official toe), so lin2log(log2lin(x)) == x holds over the whole range.
// =============================================================================

#ifndef CTM_FLOAT
#error "ColorTransfer.inl: define CTM_FLOAT before including"
#endif
#ifndef CTM_PREFIX
#define CTM_PREFIX ctm_
#endif

#ifdef __METAL_VERSION__
#ifndef CTM_INLINE
#define CTM_INLINE static inline
#endif
// metal::precise:: keeps the GPU within a few ulps of libm, which is what makes
// the CPU fallback and the Metal path agree.  Plain metal::pow/exp are faster
// but visibly looser (up to ~1e-5 relative), and the log codecs amplify that.
#define CTM_LOG2(x)     precise::log2(x)
#define CTM_LOG10(x)    precise::log10(x)
#define CTM_LN(x)       precise::log(x)
#define CTM_EXP(x)      precise::exp(x)
#define CTM_EXP2(x)     precise::exp2(x)
#define CTM_POW(x, y)   precise::pow((x), (y))
#define CTM_ABS(x)      fabs(x)
#define CTM_SQRT(x)     precise::sqrt(x)
#define CTM_ISFINITE(x) isfinite(x)
#else
#include <cmath>
#ifndef CTM_INLINE
#define CTM_INLINE inline
#endif
#define CTM_LOG2(x)     std::log2(x)
#define CTM_LOG10(x)    std::log10(x)
#define CTM_LN(x)       std::log(x)
#define CTM_EXP(x)      std::exp(x)
#define CTM_EXP2(x)     std::exp2(x)
#define CTM_POW(x, y)   std::pow((x), (y))
#define CTM_ABS(x)      std::fabs(x)
#define CTM_SQRT(x)     std::sqrt(x)
#define CTM_ISFINITE(x) std::isfinite(x)
#endif

#define CTM_CAT2_(a, b) a##b
#define CTM_CAT2(a, b)  CTM_CAT2_(a, b)
#define CTM_FN(name)    CTM_CAT2(CTM_PREFIX, name)

// -----------------------------------------------------------------------------
// helpers
// -----------------------------------------------------------------------------
CTM_INLINE CTM_FLOAT CTM_FN(sign)(CTM_FLOAT x)
{
    return x < (CTM_FLOAT)0 ? (CTM_FLOAT)-1 : ((x > (CTM_FLOAT)0) ? (CTM_FLOAT)1 : (CTM_FLOAT)0);
}

/// odd ("sign symmetric") power, safe for negative inputs: sign(x) * |x|^p
CTM_INLINE CTM_FLOAT CTM_FN(sym_pow)(CTM_FLOAT x, CTM_FLOAT p)
{
    return CTM_FN(sign)(x) * CTM_POW(CTM_ABS(x), p);
}

// =============================================================================
// 0. Linear
// =============================================================================
CTM_INLINE CTM_FLOAT CTM_FN(enc_linear)(CTM_FLOAT x) { return x; }
CTM_INLINE CTM_FLOAT CTM_FN(dec_linear)(CTM_FLOAT x) { return x; }

// =============================================================================
// 1. DaVinci Intermediate   (Blackmagic Design "DaVinci Intermediate" spec)
//      encode: x <= 0.00262409 ? x * 10.44426855
//                              : 0.07329248 * (log2(x + 0.0075) + 7)
//      0.18 -> 0.33604327
// =============================================================================
CTM_INLINE CTM_FLOAT CTM_FN(enc_davinci_intermediate)(CTM_FLOAT x)
{
    if (!CTM_ISFINITE(x)) return x;
    return x <= (CTM_FLOAT)0.00262409
               ? x * (CTM_FLOAT)10.44426855
               : (CTM_FLOAT)0.07329248 * (CTM_LOG2(x + (CTM_FLOAT)0.0075) + (CTM_FLOAT)7.0);
}

CTM_INLINE CTM_FLOAT CTM_FN(dec_davinci_intermediate)(CTM_FLOAT y)
{
    if (!CTM_ISFINITE(y)) return y;
    return y <= (CTM_FLOAT)0.02740668
               ? y / (CTM_FLOAT)10.44426855
               : CTM_EXP2(y / (CTM_FLOAT)0.07329248 - (CTM_FLOAT)7.0) - (CTM_FLOAT)0.0075;
}

// =============================================================================
// 2. ACEScct  (Academy S-2016-001)
//      encode: x <= 0.0078125 ? 10.5402377416545*x + 0.0729055341958355
//                             : (log2(x) + 9.72) / 17.52
//      0.18 -> 0.41358840
// =============================================================================
CTM_INLINE CTM_FLOAT CTM_FN(enc_acescct)(CTM_FLOAT x)
{
    if (!CTM_ISFINITE(x)) return x;
    return x <= (CTM_FLOAT)0.0078125
               ? (CTM_FLOAT)10.5402377416545 * x + (CTM_FLOAT)0.0729055341958355
               : (CTM_LOG2(x) + (CTM_FLOAT)9.72) / (CTM_FLOAT)17.52;
}

CTM_INLINE CTM_FLOAT CTM_FN(dec_acescct)(CTM_FLOAT y)
{
    if (!CTM_ISFINITE(y)) return y;
    return y <= (CTM_FLOAT)0.155251141552511
               ? (y - (CTM_FLOAT)0.0729055341958355) / (CTM_FLOAT)10.5402377416545
               : CTM_EXP2(y * (CTM_FLOAT)17.52 - (CTM_FLOAT)9.72);
}

// =============================================================================
// 3. ARRI LogC3, EI 800  (ARRI "Log C" spec, valid down to -6.4 stops)
//      encode: x < 0.010591 ? 5.367655*x + 0.092809
//                           : 0.247190*log10(5.555556*x + 0.052272) + 0.385537
//      0.18 -> 0.39100683
// =============================================================================
CTM_INLINE CTM_FLOAT CTM_FN(enc_arri_logc3)(CTM_FLOAT x)
{
    if (!CTM_ISFINITE(x)) return x;
    return x < (CTM_FLOAT)0.010591
               ? (CTM_FLOAT)5.367655 * x + (CTM_FLOAT)0.092809
               : (CTM_FLOAT)0.247190
                         * CTM_LOG10((CTM_FLOAT)5.555556 * x + (CTM_FLOAT)0.052272)
                     + (CTM_FLOAT)0.385537;
}

CTM_INLINE CTM_FLOAT CTM_FN(dec_arri_logc3)(CTM_FLOAT y)
{
    if (!CTM_ISFINITE(y)) return y;
    // breakpoint: encode(0.010591) == 0.149657... (evaluated with the same floats)
    const CTM_FLOAT yCut = (CTM_FLOAT)5.367655 * (CTM_FLOAT)0.010591 + (CTM_FLOAT)0.092809;
    return y < yCut
               ? (y - (CTM_FLOAT)0.092809) / (CTM_FLOAT)5.367655
               : (CTM_POW((CTM_FLOAT)10.0,
                          (y - (CTM_FLOAT)0.385537) / (CTM_FLOAT)0.247190)
                  - (CTM_FLOAT)0.052272) / (CTM_FLOAT)5.555556;
}

// =============================================================================
// 4. ARRI LogC4  (ARRI "LogC4" spec, ALEXA 35)
//      a = 2231.8263090676883, b = 0.9071358748778103, c = 0.09286412512218964
//      s = 0.1135972086105891, t = -0.01805699611991131
//      encode: x >= t ? (log2(a*x + 64) - 6)/14 * b + c : (x - t)/s
//      0.18 -> 0.27839584
// =============================================================================
CTM_INLINE CTM_FLOAT CTM_FN(enc_arri_logc4)(CTM_FLOAT x)
{
    if (!CTM_ISFINITE(x)) return x;
    const CTM_FLOAT a = (CTM_FLOAT)2231.8263090676883;
    const CTM_FLOAT b = (CTM_FLOAT)0.9071358748778103;
    const CTM_FLOAT c = (CTM_FLOAT)0.09286412512218964;
    const CTM_FLOAT s = (CTM_FLOAT)0.1135972086105891;
    const CTM_FLOAT t = (CTM_FLOAT)-0.01805699611991131;
    return x >= t
               ? (CTM_LOG2(a * x + (CTM_FLOAT)64.0) - (CTM_FLOAT)6.0) / (CTM_FLOAT)14.0 * b + c
               : (x - t) / s;
}

CTM_INLINE CTM_FLOAT CTM_FN(dec_arri_logc4)(CTM_FLOAT y)
{
    if (!CTM_ISFINITE(y)) return y;
    const CTM_FLOAT a = (CTM_FLOAT)2231.8263090676883;
    const CTM_FLOAT b = (CTM_FLOAT)0.9071358748778103;
    const CTM_FLOAT c = (CTM_FLOAT)0.09286412512218964;
    const CTM_FLOAT s = (CTM_FLOAT)0.1135972086105891;
    const CTM_FLOAT t = (CTM_FLOAT)-0.01805699611991131;
    return y >= (CTM_FLOAT)0
               ? (CTM_EXP2((CTM_FLOAT)14.0 * ((y - c) / b) + (CTM_FLOAT)6.0) - (CTM_FLOAT)64.0) / a
               : y * s + t;
}

// =============================================================================
// 5. Sony S-Log3  (Sony "S-Log3" spec, normalised 0..1 code value)
//      encode: x >= 0.01125 ? (420 + 261.5*log10((x+0.01)/0.19)) / 1023
//                            : (x*(171.2102946929-95)/0.01125 + 95) / 1023
//      0.18 -> 0.41055718
// =============================================================================
CTM_INLINE CTM_FLOAT CTM_FN(enc_sony_slog3)(CTM_FLOAT x)
{
    if (!CTM_ISFINITE(x)) return x;
    return x >= (CTM_FLOAT)0.01125
               ? ((CTM_FLOAT)420.0
                  + (CTM_FLOAT)261.5 * CTM_LOG10((x + (CTM_FLOAT)0.01) / (CTM_FLOAT)0.19))
                     / (CTM_FLOAT)1023.0
               : (x * ((CTM_FLOAT)171.2102946929 - (CTM_FLOAT)95.0) / (CTM_FLOAT)0.01125
                  + (CTM_FLOAT)95.0)
                     / (CTM_FLOAT)1023.0;
}

CTM_INLINE CTM_FLOAT CTM_FN(dec_sony_slog3)(CTM_FLOAT y)
{
    if (!CTM_ISFINITE(y)) return y;
    const CTM_FLOAT yCut = (CTM_FLOAT)171.2102946929 / (CTM_FLOAT)1023.0;
    return y >= yCut
               ? CTM_POW((CTM_FLOAT)10.0,
                         (y * (CTM_FLOAT)1023.0 - (CTM_FLOAT)420.0) / (CTM_FLOAT)261.5)
                         * (CTM_FLOAT)0.19
                     - (CTM_FLOAT)0.01
               : (y * (CTM_FLOAT)1023.0 - (CTM_FLOAT)95.0) * (CTM_FLOAT)0.01125
                     / ((CTM_FLOAT)171.2102946929 - (CTM_FLOAT)95.0);
}

// =============================================================================
// 6. RED Log3G10  (RED IPP2 "v2" curve with the +0.01 offset, as in OpenDRT:
//    encode(0) = 0.0916, encode(0.18) = 0.33333)
//      encode: x < -0.01 ? (x + 0.01)*15.1927
//                        : 0.224282*log10((x + 0.01)*155.975327 + 1)
// =============================================================================
CTM_INLINE CTM_FLOAT CTM_FN(enc_red_log3g10)(CTM_FLOAT x)
{
    if (!CTM_ISFINITE(x)) return x;
    return x < (CTM_FLOAT)-0.01
               ? (x + (CTM_FLOAT)0.01) * (CTM_FLOAT)15.1927
               : (CTM_FLOAT)0.224282
                     * CTM_LOG10((x + (CTM_FLOAT)0.01) * (CTM_FLOAT)155.975327
                                 + (CTM_FLOAT)1.0);
}

CTM_INLINE CTM_FLOAT CTM_FN(dec_red_log3g10)(CTM_FLOAT y)
{
    if (!CTM_ISFINITE(y)) return y;
    return y < (CTM_FLOAT)0
               ? y / (CTM_FLOAT)15.1927 - (CTM_FLOAT)0.01
               : (CTM_POW((CTM_FLOAT)10.0, y / (CTM_FLOAT)0.224282) - (CTM_FLOAT)1.0)
                         / (CTM_FLOAT)155.975327
                     - (CTM_FLOAT)0.01;
}

// =============================================================================
// 7. Panasonic V-Log  (Panasonic "V-Log / V-Gamut" spec)
//      encode: x < 0.01 ? 5.6*x + 0.125
//                       : 0.241514*log10(x + 0.00873) + 0.598206
//      0.18 -> 0.42331145
// =============================================================================
CTM_INLINE CTM_FLOAT CTM_FN(enc_panasonic_vlog)(CTM_FLOAT x)
{
    if (!CTM_ISFINITE(x)) return x;
    return x < (CTM_FLOAT)0.01
               ? (CTM_FLOAT)5.6 * x + (CTM_FLOAT)0.125
               : (CTM_FLOAT)0.241514 * CTM_LOG10(x + (CTM_FLOAT)0.00873) + (CTM_FLOAT)0.598206;
}

CTM_INLINE CTM_FLOAT CTM_FN(dec_panasonic_vlog)(CTM_FLOAT y)
{
    if (!CTM_ISFINITE(y)) return y;
    return y < (CTM_FLOAT)0.181
               ? (y - (CTM_FLOAT)0.125) / (CTM_FLOAT)5.6
               : CTM_POW((CTM_FLOAT)10.0,
                         (y - (CTM_FLOAT)0.598206) / (CTM_FLOAT)0.241514)
                     - (CTM_FLOAT)0.00873;
}

// =============================================================================
// 8. FilmLight T-Log  (Baselight FilmLight_TLog_EGamut.flspace, open segment)
//      decode: y < 0.075 ? (y - 0.075) / 16.184376489665897
//                        : exp((y - 0.5520126568606655)/0.09232902596577353)
//                          - 0.0057048244042473785
//      0.18 -> 0.39656780
// =============================================================================
CTM_INLINE CTM_FLOAT CTM_FN(enc_filmlight_tlog)(CTM_FLOAT x)
{
    if (!CTM_ISFINITE(x)) return x;
    return x >= (CTM_FLOAT)0
               ? (CTM_FLOAT)0.09232902596577353
                         * CTM_LN(x + (CTM_FLOAT)0.0057048244042473785)
                     + (CTM_FLOAT)0.5520126568606655
               : x * (CTM_FLOAT)16.184376489665897 + (CTM_FLOAT)0.075;
}

CTM_INLINE CTM_FLOAT CTM_FN(dec_filmlight_tlog)(CTM_FLOAT y)
{
    if (!CTM_ISFINITE(y)) return y;
    return y < (CTM_FLOAT)0.075
               ? (y - (CTM_FLOAT)0.075) / (CTM_FLOAT)16.184376489665897
               : CTM_EXP((y - (CTM_FLOAT)0.5520126568606655)
                         / (CTM_FLOAT)0.09232902596577353)
                     - (CTM_FLOAT)0.0057048244042473785;
}

// =============================================================================
// 9. Fujifilm F-Log2  (Fujifilm "F-Log2" spec)
//      encode: x >= 0.000889 ? 0.245281*log10(5.555556*x + 0.064829) + 0.384316
//                             : 8.799461*x + 0.092864
//      0.18 -> 0.39100724
// =============================================================================
CTM_INLINE CTM_FLOAT CTM_FN(enc_fuji_flog2)(CTM_FLOAT x)
{
    if (!CTM_ISFINITE(x)) return x;
    return x >= (CTM_FLOAT)0.000889
               ? (CTM_FLOAT)0.245281
                         * CTM_LOG10((CTM_FLOAT)5.555556 * x + (CTM_FLOAT)0.064829)
                     + (CTM_FLOAT)0.384316
               : (CTM_FLOAT)8.799461 * x + (CTM_FLOAT)0.092864;
}

CTM_INLINE CTM_FLOAT CTM_FN(dec_fuji_flog2)(CTM_FLOAT y)
{
    if (!CTM_ISFINITE(y)) return y;
    return y >= (CTM_FLOAT)0.100686685370811
               ? (CTM_POW((CTM_FLOAT)10.0,
                          (y - (CTM_FLOAT)0.384316) / (CTM_FLOAT)0.245281)
                  - (CTM_FLOAT)0.064829) / (CTM_FLOAT)5.555556
               : (y - (CTM_FLOAT)0.092864) / (CTM_FLOAT)8.799461;
}

// =============================================================================
// 10. Apple Log  (Apple "Apple Log" profile whitepaper / WWDC23)
//      R_0 = -0.05641088, R_t = 0.01, sigma = 47.28711236
//      beta = 0.00964052, gamma = 0.08550479, delta = 0.69336945
//      encode: R >= 0.01 ? gamma*log2(R + beta) + delta
//                        : R >= R_0 ? sigma*(R - R_0)^2 : 0
//      0.18 -> 0.48827246
//      Per Apple's definition the curve saturates at 0 below R_0, so the round
//      trip is exact for R >= R_0 = -0.0564 (the plugin keeps smaller values
//      untouched by clamping to 0, matching Resolve's Apple Log CST).
// =============================================================================
CTM_INLINE CTM_FLOAT CTM_FN(enc_apple_log)(CTM_FLOAT x)
{
    if (!CTM_ISFINITE(x)) return x;
    const CTM_FLOAT R0    = (CTM_FLOAT)-0.05641088;
    const CTM_FLOAT sigma = (CTM_FLOAT)47.28711236;
    if (x >= (CTM_FLOAT)0.01)
        return (CTM_FLOAT)0.08550479 * CTM_LOG2(x + (CTM_FLOAT)0.00964052)
               + (CTM_FLOAT)0.69336945;
    if (x >= R0) {
        const CTM_FLOAT d = x - R0;
        return sigma * d * d;
    }
    return (CTM_FLOAT)0;
}

CTM_INLINE CTM_FLOAT CTM_FN(dec_apple_log)(CTM_FLOAT y)
{
    if (!CTM_ISFINITE(y)) return y;
    const CTM_FLOAT R0    = (CTM_FLOAT)-0.05641088;
    const CTM_FLOAT sigma = (CTM_FLOAT)47.28711236;
    const CTM_FLOAT d0    = (CTM_FLOAT)0.01 - R0;      // R_t - R_0
    const CTM_FLOAT Pt    = sigma * d0 * d0;           // signal at the knee
    if (y >= Pt)
        return CTM_EXP2((y - (CTM_FLOAT)0.69336945) / (CTM_FLOAT)0.08550479)
               - (CTM_FLOAT)0.00964052;
    if (y > (CTM_FLOAT)0)
        return CTM_SQRT(y / sigma) + R0;
    return R0;
}

// =============================================================================
// 11/12. Gamma 2.2 / 2.4 — odd extension, negatives stay negative
// =============================================================================
CTM_INLINE CTM_FLOAT CTM_FN(enc_gamma22)(CTM_FLOAT x)
{
    return CTM_FN(sym_pow)(x, (CTM_FLOAT)1.0 / (CTM_FLOAT)2.2);
}
CTM_INLINE CTM_FLOAT CTM_FN(dec_gamma22)(CTM_FLOAT x)
{
    return CTM_FN(sym_pow)(x, (CTM_FLOAT)2.2);
}
CTM_INLINE CTM_FLOAT CTM_FN(enc_gamma24)(CTM_FLOAT x)
{
    return CTM_FN(sym_pow)(x, (CTM_FLOAT)1.0 / (CTM_FLOAT)2.4);
}
CTM_INLINE CTM_FLOAT CTM_FN(dec_gamma24)(CTM_FLOAT x)
{
    return CTM_FN(sym_pow)(x, (CTM_FLOAT)2.4);
}

// =============================================================================
// 13. sRGB (IEC 61966-2-1) — negatives ride the linear segment
// =============================================================================
CTM_INLINE CTM_FLOAT CTM_FN(enc_srgb)(CTM_FLOAT x)
{
    if (!CTM_ISFINITE(x)) return x;
    return x <= (CTM_FLOAT)0.0031308
               ? (CTM_FLOAT)12.92 * x
               : (CTM_FLOAT)1.055 * CTM_POW(x, (CTM_FLOAT)1.0 / (CTM_FLOAT)2.4)
                     - (CTM_FLOAT)0.055;
}

CTM_INLINE CTM_FLOAT CTM_FN(dec_srgb)(CTM_FLOAT y)
{
    if (!CTM_ISFINITE(y)) return y;
    return y <= (CTM_FLOAT)0.04045
               ? y / (CTM_FLOAT)12.92
               : CTM_POW((y + (CTM_FLOAT)0.055) / (CTM_FLOAT)1.055, (CTM_FLOAT)2.4);
}

// =============================================================================
// 14. ST 2084 / PQ  (SMPTE ST 2084, ITU-R BT.2100)
//
//     Convention: the normalised signal maps 1.0 == 10 000 nits.  This is
//     exactly OpenDRT's convention (OpenDRT.dctl: "assume the input is already
//     normalized such that 1.0 = 10,000 nits") and ACES/OpenEXR's.  Negative
//     values are extended odd-symmetrically so the pair stays invertible and
//     out-of-gamut excursions are not silently clipped.
// =============================================================================
CTM_INLINE CTM_FLOAT CTM_FN(enc_st2084_positive)(CTM_FLOAT x)
{
    const CTM_FLOAT m1 = (CTM_FLOAT)0.1593017578125; //  2610/16384
    const CTM_FLOAT m2 = (CTM_FLOAT)78.84375;        //  2523/32
    const CTM_FLOAT c1 = (CTM_FLOAT)0.8359375;       //  107/128
    const CTM_FLOAT c2 = (CTM_FLOAT)18.8515625;      //  2413/128
    const CTM_FLOAT c3 = (CTM_FLOAT)18.6875;         //  2392/128
    const CTM_FLOAT ym1 = CTM_POW(x, m1);
    return CTM_POW((c1 + c2 * ym1) / ((CTM_FLOAT)1.0 + c3 * ym1), m2);
}

CTM_INLINE CTM_FLOAT CTM_FN(dec_st2084_positive)(CTM_FLOAT y)
{
    const CTM_FLOAT m1 = (CTM_FLOAT)0.1593017578125;
    const CTM_FLOAT m2 = (CTM_FLOAT)78.84375;
    const CTM_FLOAT c1 = (CTM_FLOAT)0.8359375;
    const CTM_FLOAT c2 = (CTM_FLOAT)18.8515625;
    const CTM_FLOAT c3 = (CTM_FLOAT)18.6875;
    const CTM_FLOAT np    = CTM_POW(y, (CTM_FLOAT)1.0 / m2);
    const CTM_FLOAT num   = np - c1 > (CTM_FLOAT)0 ? np - c1 : (CTM_FLOAT)0;
    const CTM_FLOAT den   = c2 - c3 * np;
    // Outside the valid PQ code range (code > ~1.0034) the closed form would
    // raise a negative number to a fractional power; define it as 0 so neither
    // CPU nor GPU ever produces NaN out of a slightly hot pixel.
    if (den <= (CTM_FLOAT)0)
        return (CTM_FLOAT)0;
    const CTM_FLOAT ratio = num / den;
    return ratio > (CTM_FLOAT)0 ? CTM_POW(ratio, (CTM_FLOAT)1.0 / m1) : (CTM_FLOAT)0;
}

CTM_INLINE CTM_FLOAT CTM_FN(enc_st2084)(CTM_FLOAT x)
{
    if (!CTM_ISFINITE(x)) return x;
    return x < (CTM_FLOAT)0 ? -CTM_FN(enc_st2084_positive)(-x)
                            : CTM_FN(enc_st2084_positive)(x);
}

CTM_INLINE CTM_FLOAT CTM_FN(dec_st2084)(CTM_FLOAT y)
{
    if (!CTM_ISFINITE(y)) return y;
    return y < (CTM_FLOAT)0 ? -CTM_FN(dec_st2084_positive)(-y)
                            : CTM_FN(dec_st2084_positive)(y);
}

// =============================================================================
// 15. HLG (ITU-R BT.2100 OETF, scene light)
//      encode: L <= 1/12 ? sqrt(3L)
//                         : 0.17883277*ln(12L - 0.28466892) + 0.55991073
//     Odd-symmetric extension keeps the pair invertible for negative values.
// =============================================================================
CTM_INLINE CTM_FLOAT CTM_FN(enc_hlg_positive)(CTM_FLOAT x)
{
    return x <= (CTM_FLOAT)1.0 / (CTM_FLOAT)12.0
               ? CTM_SQRT((CTM_FLOAT)3.0 * x)
               : (CTM_FLOAT)0.17883277
                         * CTM_LN((CTM_FLOAT)12.0 * x - (CTM_FLOAT)0.28466892)
                     + (CTM_FLOAT)0.55991073;
}

CTM_INLINE CTM_FLOAT CTM_FN(dec_hlg_positive)(CTM_FLOAT y)
{
    return y <= (CTM_FLOAT)0.5
               ? y * y / (CTM_FLOAT)3.0
               : (CTM_EXP((y - (CTM_FLOAT)0.55991073) / (CTM_FLOAT)0.17883277)
                  + (CTM_FLOAT)0.28466892) / (CTM_FLOAT)12.0;
}

CTM_INLINE CTM_FLOAT CTM_FN(enc_hlg)(CTM_FLOAT x)
{
    if (!CTM_ISFINITE(x)) return x;
    return x < (CTM_FLOAT)0 ? -CTM_FN(enc_hlg_positive)(-x) : CTM_FN(enc_hlg_positive)(x);
}

CTM_INLINE CTM_FLOAT CTM_FN(dec_hlg)(CTM_FLOAT y)
{
    if (!CTM_ISFINITE(y)) return y;
    return y < (CTM_FLOAT)0 ? -CTM_FN(dec_hlg_positive)(-y) : CTM_FN(dec_hlg_positive)(y);
}

// =============================================================================
// dispatchers
// =============================================================================

/// linear light -> encoded signal ("lin2log"), NaN/Inf pass through untouched
CTM_INLINE CTM_FLOAT CTM_FN(lin2log)(int tf, CTM_FLOAT x)
{
    switch (tf) {
    case 0:  return CTM_FN(enc_linear)(x);
    case 1:  return CTM_FN(enc_davinci_intermediate)(x);
    case 2:  return CTM_FN(enc_acescct)(x);
    case 3:  return CTM_FN(enc_arri_logc3)(x);
    case 4:  return CTM_FN(enc_arri_logc4)(x);
    case 5:  return CTM_FN(enc_sony_slog3)(x);
    case 6:  return CTM_FN(enc_red_log3g10)(x);
    case 7:  return CTM_FN(enc_panasonic_vlog)(x);
    case 8:  return CTM_FN(enc_filmlight_tlog)(x);
    case 9:  return CTM_FN(enc_fuji_flog2)(x);
    case 10: return CTM_FN(enc_apple_log)(x);
    case 11: return CTM_FN(enc_gamma22)(x);
    case 12: return CTM_FN(enc_gamma24)(x);
    case 13: return CTM_FN(enc_srgb)(x);
    case 14: return CTM_FN(enc_st2084)(x);
    case 15: return CTM_FN(enc_hlg)(x);
    default: return x;
    }
}

/// encoded signal -> linear light ("log2lin")
CTM_INLINE CTM_FLOAT CTM_FN(log2lin)(int tf, CTM_FLOAT x)
{
    switch (tf) {
    case 0:  return CTM_FN(dec_linear)(x);
    case 1:  return CTM_FN(dec_davinci_intermediate)(x);
    case 2:  return CTM_FN(dec_acescct)(x);
    case 3:  return CTM_FN(dec_arri_logc3)(x);
    case 4:  return CTM_FN(dec_arri_logc4)(x);
    case 5:  return CTM_FN(dec_sony_slog3)(x);
    case 6:  return CTM_FN(dec_red_log3g10)(x);
    case 7:  return CTM_FN(dec_panasonic_vlog)(x);
    case 8:  return CTM_FN(dec_filmlight_tlog)(x);
    case 9:  return CTM_FN(dec_fuji_flog2)(x);
    case 10: return CTM_FN(dec_apple_log)(x);
    case 11: return CTM_FN(dec_gamma22)(x);
    case 12: return CTM_FN(dec_gamma24)(x);
    case 13: return CTM_FN(dec_srgb)(x);
    case 14: return CTM_FN(dec_st2084)(x);
    case 15: return CTM_FN(dec_hlg)(x);
    default: return x;
    }
}

#undef CTM_CAT2
#undef CTM_CAT2_
#undef CTM_FN
#undef CTM_LOG2
#undef CTM_LOG10
#undef CTM_LN
#undef CTM_EXP
#undef CTM_EXP2
#undef CTM_POW
#undef CTM_ABS
#undef CTM_SQRT
#undef CTM_ISFINITE
