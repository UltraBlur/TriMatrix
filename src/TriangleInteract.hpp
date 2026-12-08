// =============================================================================
//  TriangleInteract.hpp — OpenGL/OFX-DrawSuite overlay for ChromaTri Matrix
// =============================================================================
#ifndef CHROMATRI_TRIANGLE_INTERACT_HPP
#define CHROMATRI_TRIANGLE_INTERACT_HPP

#include <chrono>

#include "ofxsImageEffect.h"
#include "ofxsInteract.h"

/// Viewer overlay: draws the reference + edited triangle and turns vertex
/// dragging into the three vertex parameters.
class ChromaTriInteract : public OFX::OverlayInteract
{
public:
    ChromaTriInteract(OfxInteractHandle handle, OFX::ImageEffect* effect);

    bool draw(const OFX::DrawArgs& args) override;
    bool penDown(const OFX::PenArgs& args) override;
    bool penMotion(const OFX::PenArgs& args) override;
    bool penUp(const OFX::PenArgs& args) override;
    bool keyDown(const OFX::KeyArgs& args) override;
    bool keyUp(const OFX::KeyArgs& args) override;
    void gainFocus(const OFX::FocusArgs& args) override;
    void loseFocus(const OFX::FocusArgs& args) override;

private:
    // parameter cache (fetched lazily, the effect pointer is set by the ctor)
    bool ensureParams();

    // geometry helpers
    struct Geometry {
        double cx = 0.0, cy = 0.0;   // HUD centre, canonical
        double radius = 0.0;         // HUD radius, canonical
        double scale = 0.0;          // canonical units per local unit
    };
    Geometry computeGeometry(const OFX::InteractArgs& args) const;

    void localToCanonical(const Geometry& g, double lx, double ly, double& cx,
                          double& cy) const;
    void canonicalToLocal(const Geometry& g, double cx, double cy, double& lx,
                          double& ly) const;

    void readVertices(double t, double v[3][2]) const;
    void writeVertex(int index, double t, double x, double y);
    void resetVertex(int index);
    void resetAllVertices();

    /// canonical hit radius for a vertex handle (≈12 screen pixels)
    double hitRadiusCanonical(const OFX::PenArgs& args, const Geometry& g) const;

    // params
    OFX::Double2DParam* m_vertex[3] = {nullptr, nullptr, nullptr};
    OFX::Double2DParam* m_hudPos     = nullptr;
    OFX::DoubleParam*   m_hudSize    = nullptr;
    OFX::DoubleParam*   m_hudOpacity = nullptr;
    OFX::DoubleParam*   m_mix        = nullptr;
    OFX::BooleanParam*  m_showOverlay = nullptr;
    OFX::BooleanParam*  m_strictLuma  = nullptr;
    OFX::ChoiceParam*   m_matrixMode  = nullptr;
    OFX::ChoiceParam*   m_inGamut     = nullptr;
    OFX::ChoiceParam*   m_outGamut    = nullptr;
    bool m_paramsReady = false;

    // interaction state
    int    m_dragVertex = -1;      // 0..2 vertex, 3 = move HUD, -1 idle
    double m_dragStart[3][2] = {{0, 0}, {0, 0}, {0, 0}};
    double m_dragStartHud[2] = {0, 0};
    double m_dragPenCanonical[2] = {0, 0};
    int    m_hoverVertex = -1;
    std::chrono::steady_clock::time_point m_lastClickTime{};
    int    m_lastClickVertex = -1;
    bool   m_lastClickMoved = false; // true once that click turned into a drag

    // modifier state, fed by keyDown/keyUp
    bool m_shift = false;
    bool m_alt = false;
    bool m_cmd = false;
};

class ChromaTriOverlayDescriptor
    : public OFX::DefaultEffectOverlayDescriptor<ChromaTriOverlayDescriptor, ChromaTriInteract>
{
};

#endif // CHROMATRI_TRIANGLE_INTERACT_HPP
