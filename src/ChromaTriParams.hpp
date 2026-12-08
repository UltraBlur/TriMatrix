// =============================================================================
//  ChromaTriParams.hpp — parameter names, choice tables and shared defaults
//
//  Included by the plugin and by the overlay interact so both sides agree on
//  names, defaults and choice ordering.  Deliberately free of OFX headers.
// =============================================================================
#ifndef CHROMATRI_PARAMS_HPP
#define CHROMATRI_PARAMS_HPP

#include "ColorScience.hpp"

namespace ctparam {

// --- parameter identifiers ---------------------------------------------------
constexpr const char* kInGamut        = "in_gamut";
constexpr const char* kInOETF         = "in_oetf";
constexpr const char* kOutGamut       = "out_gamut";
constexpr const char* kOutOETF        = "out_oetf";

constexpr const char* kMatrixMode     = "matrix_mode";
constexpr const char* kStrictLumaLock = "strict_luma_lock";
constexpr const char* kVertexR        = "vertex_r";
constexpr const char* kVertexG        = "vertex_g";
constexpr const char* kVertexB        = "vertex_b";
constexpr const char* kResetTriangle  = "reset_triangle";

constexpr const char* kMix            = "mix";
constexpr const char* kClampNegatives = "clamp_negatives";
constexpr const char* kMatrixReadout  = "matrix_readout";

constexpr const char* kShowOverlay    = "show_overlay";
constexpr const char* kHudPos         = "hud_pos";
constexpr const char* kHudSize        = "hud_size";
constexpr const char* kHudOpacity     = "hud_opacity";

// --- defaults ----------------------------------------------------------------
constexpr int    kDefaultInGamut  = ctm::kGamutDaVinciWG;
constexpr int    kDefaultInOETF   = ctm::kTFDaVinciIntermediate;
// Parked in the dark off-canvas margin to the right of the video frame (x > 1.0)
constexpr double kDefaultHudPosX  = 1.24;
constexpr double kDefaultHudPosY  = 0.50;
constexpr double kDefaultHudSize  = 0.48;
constexpr double kDefaultHudAlpha = 0.92;

// --- choice tables -----------------------------------------------------------
// out_gamut / out_oetf prepend "Same as Input" at index 0, so the *value* is
// (selection - 1) and -1 means "same as input".
inline const char* outputGamutLabel(int index)
{
    return index == 0 ? "Same as Input" : ctm::gamutName(index - 1);
}
inline const char* outputOETFLabel(int index)
{
    return index == 0 ? "Same as Input" : ctm::transferName(index - 1);
}
constexpr int kOutputGamutChoiceCount = ctm::kGamutCount + 1;
constexpr int kOutputOETFChoiceCount  = ctm::kTFCount + 1;

/// -1 for "same as input", otherwise a ctm::kGamut* value
inline int outputGamutFromChoice(int choice)
{
    return choice <= 0 ? -1 : choice - 1;
}
inline int outputOETFFromChoice(int choice)
{
    return choice <= 0 ? -1 : choice - 1;
}

// --- matrix mode -------------------------------------------------------------
constexpr int kModeTarget = 0;
constexpr int kModeSource = 1;

} // namespace ctparam

#endif // CHROMATRI_PARAMS_HPP
