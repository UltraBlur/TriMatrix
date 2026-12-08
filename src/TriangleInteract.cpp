// =============================================================================
//  TriangleInteract.cpp — equilateral-triangle overlay
//
//  Drawing goes through the host's OFX 1.5 DrawSuite when it is available
//  (Resolve 18.5+, and the only supported path for Metal-backed viewers), and
//  falls back to classic immediate-mode OpenGL otherwise.  Both backends share
//  the same geometry code, and the OpenGL fallback restores every GL state it
//  touches (glPushAttrib/glPopAttrib) so Resolve's own viewer drawing is never
//  disturbed.
//
//  Geometry (HANDOFF §6.1):
//      hudCentre = rod.x1 + hudPos.x * rodWidth , rod.y1 + hudPos.y * rodHeight
//      hudRadius = hudSize * rodHeight * 0.5
//      canonical = hudCentre + local * (hudRadius * 0.68)
//  The radius is derived from the *height* only, so the triangle stays strictly
//  equilateral at any aspect ratio.
// =============================================================================
#include "TriangleInteract.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "ofxDrawSuite.h"
#include "ofxsSupportPrivate.h"

#include "ChromaTriParams.hpp"
#include "MatrixMath.hpp"

#ifndef __APPLE__
#error "ChromaTri Matrix ships a Metal/macOS build; the GL fallback assumes Apple OpenGL"
#endif
#include <OpenGL/gl.h>

namespace {

// --- canvas: one drawing API in front of DrawSuite and legacy OpenGL ---------
struct Canvas
{
    const OfxDrawSuiteV1* suite = nullptr;
    OfxDrawContextHandle ctx = nullptr;

    bool useSuite() const { return suite != nullptr && ctx != nullptr; }

    void begin()
    {
        if (!useSuite()) {
            // save everything the fallback touches
            glPushAttrib(GL_ALL_ATTRIB_BITS);
            glMatrixMode(GL_TEXTURE);
            glPushMatrix();
            glMatrixMode(GL_MODELVIEW);
            glPushMatrix();
            glMatrixMode(GL_PROJECTION);
            glPushMatrix();

            glDisable(GL_DEPTH_TEST);
            glDisable(GL_TEXTURE_2D);
            glDisable(GL_LIGHTING);
            glDisable(GL_CULL_FACE);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glEnable(GL_LINE_SMOOTH);
        }
    }

    void end()
    {
        if (!useSuite()) {
            glDisable(GL_LINE_STIPPLE);
            glMatrixMode(GL_PROJECTION);
            glPopMatrix();
            glMatrixMode(GL_MODELVIEW);
            glPopMatrix();
            glMatrixMode(GL_TEXTURE);
            glPopMatrix();
            glPopAttrib();
            glMatrixMode(GL_MODELVIEW);
        }
    }

    void colour(float r, float g, float b, float a)
    {
        if (useSuite()) {
            const OfxRGBAColourF c = {r, g, b, a};
            suite->setColour(ctx, &c);
        } else {
            glColor4f(r, g, b, a);
        }
    }

    void lineWidth(float w)
    {
        if (useSuite())
            suite->setLineWidth(ctx, w);
        else
            glLineWidth(w);
    }

    void stipple(int pattern /*0 solid, 1 dash*/)
    {
        if (useSuite()) {
            suite->setLineStipple(ctx, pattern == 0 ? kOfxDrawLineStipplePatternSolid
                                                    : kOfxDrawLineStipplePatternDash);
        } else {
            if (pattern == 0) {
                glDisable(GL_LINE_STIPPLE);
            } else {
                glEnable(GL_LINE_STIPPLE);
                glLineStipple(1, 0x00FF);
            }
        }
    }

    /// filled convex polygon
    void fillPolygon(const std::vector<OfxPointD>& pts)
    {
        if (pts.size() < 3)
            return;
        if (useSuite()) {
            suite->draw(ctx, kOfxDrawPrimitivePolygon, pts.data(), (int)pts.size());
        } else {
            glBegin(GL_POLYGON);
            for (const OfxPointD& p : pts)
                glVertex2d(p.x, p.y);
            glEnd();
        }
    }

    /// closed outlined polygon
    void outlineLoop(const std::vector<OfxPointD>& pts)
    {
        if (pts.size() < 2)
            return;
        if (useSuite()) {
            suite->draw(ctx, kOfxDrawPrimitiveLineLoop, pts.data(), (int)pts.size());
        } else {
            glBegin(GL_LINE_LOOP);
            for (const OfxPointD& p : pts)
                glVertex2d(p.x, p.y);
            glEnd();
        }
    }

    /// disconnected segments, points come in pairs
    void lines(const std::vector<OfxPointD>& pts)
    {
        if (pts.size() < 2)
            return;
        if (useSuite()) {
            suite->draw(ctx, kOfxDrawPrimitiveLines, pts.data(), (int)pts.size());
        } else {
            glBegin(GL_LINES);
            for (const OfxPointD& p : pts)
                glVertex2d(p.x, p.y);
            glEnd();
        }
    }

    void ellipse(double cx, double cy, double rx, double ry, int segments = 64)
    {
        std::vector<OfxPointD> pts;
        pts.reserve(segments);
        for (int i = 0; i < segments; ++i) {
            const double a = 2.0 * M_PI * i / segments;
            pts.push_back(OfxPointD{cx + rx * std::cos(a), cy + ry * std::sin(a)});
        }
        outlineLoop(pts);
    }

    void fillEllipse(double cx, double cy, double rx, double ry, int segments = 48)
    {
        std::vector<OfxPointD> pts;
        pts.reserve(segments);
        for (int i = 0; i < segments; ++i) {
            const double a = 2.0 * M_PI * i / segments;
            pts.push_back(OfxPointD{cx + rx * std::cos(a), cy + ry * std::sin(a)});
        }
        fillPolygon(pts);
    }

    void text(const char* s, double x, double y, int alignment)
    {
        if (!useSuite())
            return; // the GL fallback has no font; the Inspector still shows it
        const OfxPointD p = {x, y};
        suite->drawText(ctx, s, &p, alignment);
    }
};

// --- colour palette ----------------------------------------------------------
const OfxRGBAColourF kBgColour        = {0.075f, 0.082f, 0.100f, 1.0f};
const OfxRGBAColourF kRingColour      = {0.65f, 0.70f, 0.78f, 1.0f};
const OfxRGBAColourF kRefFill         = {0.20f, 0.50f, 1.00f, 1.0f};
const OfxRGBAColourF kRefLine         = {0.42f, 0.68f, 1.00f, 1.0f};
const OfxRGBAColourF kTargetFill      = {0.98f, 0.58f, 0.14f, 1.0f};
const OfxRGBAColourF kTargetFillWide  = {0.96f, 0.28f, 0.35f, 1.0f};
const OfxRGBAColourF kTargetLine      = {1.00f, 0.68f, 0.22f, 1.0f};
const OfxRGBAColourF kTargetLineWide  = {1.00f, 0.36f, 0.40f, 1.0f};
const OfxRGBAColourF kVertexColour[3] = {
    {0.96f, 0.28f, 0.28f, 1.0f}, // R
    {0.20f, 0.86f, 0.42f, 1.0f}, // G
    {0.26f, 0.58f, 1.00f, 1.0f}, // B
};
const OfxRGBAColourF kVertexOutline   = {1.00f, 1.00f, 1.00f, 0.96f};
const OfxRGBAColourF kArrowColour     = {0.96f, 0.97f, 1.00f, 0.90f};
const OfxRGBAColourF kSatRailColour   = {0.30f, 0.86f, 0.96f, 0.85f};
const OfxRGBAColourF kHueRailColour   = {0.76f, 0.56f, 0.98f, 0.85f};

/// Convert angle (radians, R=-30 deg, G=+90 deg, B=-150 deg) to a vivid hue ring RGB.
OfxRGBAColourF hueColorForAngle(double angleRad, float alpha)
{
    double deg = angleRad * (180.0 / M_PI) + 30.0;
    while (deg < 0.0) deg += 360.0;
    while (deg >= 360.0) deg -= 360.0;
    const double h = deg / 60.0;
    const double c = 0.78;
    const double x = c * (1.0 - std::fabs(std::fmod(h, 2.0) - 1.0));
    double r = 0.0, g = 0.0, b = 0.0;
    if (h < 1.0)      { r = c; g = x; }
    else if (h < 2.0) { r = x; g = c; }
    else if (h < 3.0) { g = c; b = x; }
    else if (h < 4.0) { g = x; b = c; }
    else if (h < 5.0) { r = x; b = c; }
    else              { r = c; b = x; }
    const double m = 0.14;
    return OfxRGBAColourF{(float)(r + m), (float)(g + m), (float)(b + m), alpha};
}

void primaryPolarDelta(int index, double vx, double vy, double& outHueDeg, double& outSatPct)
{
    ctm::Vec2 ref[3];
    ctm::referenceVertices(ref);
    const double refAng = std::atan2(ref[index].y, ref[index].x);
    const double curAng = std::atan2(vy, vx);
    double d = (curAng - refAng) * (180.0 / M_PI);
    while (d > 180.0) d -= 360.0;
    while (d < -180.0) d += 360.0;
    outHueDeg = d;
    outSatPct = std::sqrt(vx * vx + vy * vy) * 100.0;
}

void addFaded(Canvas& c, const OfxRGBAColourF& col, float alpha)
{
    c.colour(col.r, col.g, col.b, col.a * alpha);
}

double distance(double ax, double ay, double bx, double by)
{
    return std::sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by));
}

/// arrow head at (tx,ty) pointing along the normalised (dx,dy)
void drawArrowHead(Canvas& c, double tx, double ty, double dx, double dy, double size)
{
    // build the head in local space and squash y by `aspect` when emitting
    const double px = -dy, py = dx;
    const double bx = tx - dx * size, by = ty - dy * size;
    std::vector<OfxPointD> tri = {
        OfxPointD{tx, ty},
        OfxPointD{bx + px * size * 0.45, by + py * size * 0.45},
        OfxPointD{bx - px * size * 0.45, by - py * size * 0.45},
    };
    c.fillPolygon(tri);
}

} // namespace

// =============================================================================
//  construction
// =============================================================================
ChromaTriInteract::ChromaTriInteract(OfxInteractHandle handle, OFX::ImageEffect* /*effect*/)
    : OFX::OverlayInteract(handle)
{
    // _effect is set by OFX::Interact's constructor from the interact handle
    ensureParams();
}

bool ChromaTriInteract::ensureParams()
{
    if (m_paramsReady)
        return true;
    if (_effect == nullptr)
        return false;

    m_vertex[0] = _effect->fetchDouble2DParam(ctparam::kVertexR);
    m_vertex[1] = _effect->fetchDouble2DParam(ctparam::kVertexG);
    m_vertex[2] = _effect->fetchDouble2DParam(ctparam::kVertexB);
    m_hudPos        = _effect->fetchDouble2DParam(ctparam::kHudPos);
    m_hudSize       = _effect->fetchDoubleParam(ctparam::kHudSize);
    m_hudOpacity    = _effect->fetchDoubleParam(ctparam::kHudOpacity);
    m_mix           = _effect->fetchDoubleParam(ctparam::kMix);
    m_showOverlay   = _effect->fetchBooleanParam(ctparam::kShowOverlay);
    m_strictLuma    = _effect->fetchBooleanParam(ctparam::kStrictLumaLock);
    m_matrixMode    = _effect->fetchChoiceParam(ctparam::kMatrixMode);
    m_inGamut       = _effect->fetchChoiceParam(ctparam::kInGamut);
    m_outGamut      = _effect->fetchChoiceParam(ctparam::kOutGamut);

    m_paramsReady = m_vertex[0] && m_vertex[1] && m_vertex[2] && m_hudPos && m_hudSize
                    && m_hudOpacity && m_mix && m_showOverlay;

    if (m_paramsReady) {
        for (int k = 0; k < 3; ++k)
            addParamToSlaveTo(m_vertex[k]);
        addParamToSlaveTo(m_hudPos);
        addParamToSlaveTo(m_hudSize);
        addParamToSlaveTo(m_hudOpacity);
        addParamToSlaveTo(m_mix);
        addParamToSlaveTo(m_showOverlay);
        if (m_strictLuma)
            addParamToSlaveTo(m_strictLuma);
        if (m_matrixMode)
            addParamToSlaveTo(m_matrixMode);
        if (m_inGamut)
            addParamToSlaveTo(m_inGamut);
        if (m_outGamut)
            addParamToSlaveTo(m_outGamut);
    }
    return m_paramsReady;
}

// =============================================================================
//  geometry
// =============================================================================
ChromaTriInteract::Geometry ChromaTriInteract::computeGeometry(
    const OFX::InteractArgs& args) const
{
    Geometry g;

    double hudX = ctparam::kDefaultHudPosX;
    double hudY = ctparam::kDefaultHudPosY;
    double hudSize = ctparam::kDefaultHudSize;
    if (m_hudPos)
        m_hudPos->getValueAtTime(args.time, hudX, hudY);
    if (m_hudSize)
        hudSize = m_hudSize->getValueAtTime(args.time);

    double x1 = 0.0, y1 = 0.0, x2 = 1920.0, y2 = 1080.0;
    if (_effect != nullptr) {
        OFX::Clip* src = _effect->fetchClip(kOfxImageEffectSimpleSourceClipName);
        if (src != nullptr && src->isConnected()) {
            const OfxRectD rod = src->getRegionOfDefinition(args.time);
            if (rod.x2 > rod.x1 && rod.y2 > rod.y1) {
                x1 = rod.x1;
                y1 = rod.y1;
                x2 = rod.x2;
                y2 = rod.y2;
            }
        }
    }

    const double w = x2 - x1;
    const double h = y2 - y1;
    g.cx = x1 + hudX * w;
    g.cy = y1 + hudY * h;
    g.radius = hudSize * h * 0.5;
    // 0.68 leaves room to drag a vertex out to ~1.47x the reference radius
    g.scale = g.radius * 0.68;
    if (!(g.scale > 0.0))
        g.scale = 1.0;
    return g;
}

void ChromaTriInteract::localToCanonical(const Geometry& g, double lx, double ly,
                                         double& cx, double& cy) const
{
    cx = g.cx + lx * g.scale;
    cy = g.cy + ly * g.scale;
}

void ChromaTriInteract::canonicalToLocal(const Geometry& g, double cx, double cy,
                                         double& lx, double& ly) const
{
    lx = (cx - g.cx) / g.scale;
    ly = (cy - g.cy) / g.scale;
}

void ChromaTriInteract::readVertices(double t, double v[3][2]) const
{
    ctm::Vec2 ref[3];
    ctm::referenceVertices(ref);
    for (int k = 0; k < 3; ++k) {
        v[k][0] = ref[k].x;
        v[k][1] = ref[k].y;
        if (m_vertex[k])
            m_vertex[k]->getValueAtTime(t, v[k][0], v[k][1]);
    }
}

void ChromaTriInteract::writeVertex(int index, double time, double x, double y)
{
    (void)time;
    if (index < 0 || index > 2 || m_vertex[index] == nullptr)
        return;
    m_vertex[index]->setValue(x, y);
}

void ChromaTriInteract::resetVertex(int index)
{
    if (index < 0 || index > 2 || m_vertex[index] == nullptr)
        return;
    ctm::Vec2 ref[3];
    ctm::referenceVertices(ref);
    m_vertex[index]->setValue(ref[index].x, ref[index].y);
    requestRedraw();
}

void ChromaTriInteract::resetAllVertices()
{
    for (int k = 0; k < 3; ++k)
        resetVertex(k);
}

double ChromaTriInteract::hitRadiusCanonical(const OFX::PenArgs& args,
                                             const Geometry& g) const
{
    // pixelScale converts canonical -> screen pixels, so 12 screen px is
    // 12 / pixelScale canonical units.
    const double ps = std::max(args.pixelScale.x, 1e-6);
    double r = 12.0 / ps;
    // keep it usable no matter how extreme the viewer zoom is
    r = std::min(r, g.radius * 0.45);
    r = std::max(r, g.radius * 0.06);
    return r;
}

// =============================================================================
//  drawing
// =============================================================================
bool ChromaTriInteract::draw(const OFX::DrawArgs& args)
{
    if (!ensureParams())
        return false;

    const double t = args.time;
    if (m_showOverlay && !m_showOverlay->getValueAtTime(t))
        return false;

    const Geometry g = computeGeometry(args);
    if (g.radius <= 0.0)
        return false;

    double opacity = ctparam::kDefaultHudAlpha;
    if (m_hudOpacity)
        opacity = m_hudOpacity->getValueAtTime(t);
    opacity = std::min(1.0, std::max(0.05, opacity));

    double v[3][2];
    readVertices(t, v);

    ctm::Vec2 ref[3];
    ctm::referenceVertices(ref);

    int mode = ctparam::kModeTarget;
    if (m_matrixMode)
        m_matrixMode->getValueAtTime(t, mode);

    ctm::Vec2 vv[3];
    for (int k = 0; k < 3; ++k)
        vv[k] = ctm::Vec2{v[k][0], v[k][1]};
    const ctm::TriangleSolution sol =
        ctm::solveTriangle(vv, mode == ctparam::kModeSource ? ctm::TriangleMode::Source
                                                           : ctm::TriangleMode::Target);
    bool hasNegative = false;
    if (sol.ok()) {
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                if (sol.T[i][j] < -1e-4)
                    hasNegative = true;
    }

    Canvas c;
    if (OFX::Private::gDrawSuite != nullptr)
        c.suite = OFX::Private::gDrawSuite;
    c.ctx = args.context;
    if (c.suite == nullptr)
        c.ctx = nullptr;

    c.begin();

    // ---- 1. backdrop disc + 360-degree hue ring + polar grid ------------
    addFaded(c, kBgColour, (float)(opacity * 0.88));
    c.fillEllipse(g.cx, g.cy, g.radius, g.radius, 64);

    // 360-degree segmented hue ring around the perimeter
    {
        const int segs = 72;
        const double ringR = g.radius * 0.985;
        c.lineWidth(3.5f);
        c.stipple(0);
        for (int i = 0; i < segs; ++i) {
            const double a0 = 2.0 * M_PI * i / segs;
            const double a1 = 2.0 * M_PI * (i + 1.08) / segs;
            const OfxRGBAColourF hc = hueColorForAngle(0.5 * (a0 + a1), (float)(opacity * 0.68));
            c.colour(hc.r, hc.g, hc.b, hc.a);
            std::vector<OfxPointD> seg = {
                OfxPointD{g.cx + ringR * std::cos(a0), g.cy + ringR * std::sin(a0)},
                OfxPointD{g.cx + ringR * std::cos(a1), g.cy + ringR * std::sin(a1)},
            };
            c.lines(seg);
        }

        // 6 primary/secondary sector labels (R, Y, G, C, B, M)
        const char* secLabels[6] = {"R", "Y", "G", "C", "B", "M"};
        const double secAngles[6] = {-30.0, 30.0, 90.0, 150.0, 210.0, 270.0};
        const double labelR = g.radius * 1.085;
        for (int i = 0; i < 6; ++i) {
            const double rad = secAngles[i] * (M_PI / 180.0);
            const OfxRGBAColourF hc = hueColorForAngle(rad, (float)(opacity * 0.90));
            c.colour(hc.r, hc.g, hc.b, hc.a);
            c.text(secLabels[i],
                   g.cx + labelR * std::cos(rad),
                   g.cy + labelR * std::sin(rad),
                   kOfxDrawTextAlignmentCenterH | kOfxDrawTextAlignmentCenterV);
        }
    }

    // concentric reference circles at local radius 0.5 and 1.0 + 6 radial spokes
    c.lineWidth(1.0f);
    addFaded(c, kRingColour, (float)(opacity * 0.24));
    c.stipple(1);
    c.ellipse(g.cx, g.cy, g.scale, g.scale, 64);
    c.ellipse(g.cx, g.cy, g.scale * 0.5, g.scale * 0.5, 64);
    c.stipple(0);

    addFaded(c, kRingColour, (float)(opacity * 0.12));
    {
        std::vector<OfxPointD> spokes;
        spokes.reserve(12);
        for (int i = 0; i < 6; ++i) {
            const double rad = (-30.0 + i * 60.0) * (M_PI / 180.0);
            spokes.push_back(OfxPointD{g.cx, g.cy});
            spokes.push_back(OfxPointD{g.cx + g.radius * 0.95 * std::cos(rad),
                                       g.cy + g.radius * 0.95 * std::sin(rad)});
        }
        c.lines(spokes);
    }

    // centre white cross-hair
    addFaded(c, kRingColour, (float)(opacity * 0.65));
    c.lineWidth(1.2f);
    {
        const double k = g.scale * 0.07;
        std::vector<OfxPointD> cross = {{g.cx - k, g.cy}, {g.cx + k, g.cy},
                                        {g.cx, g.cy - k}, {g.cx, g.cy + k}};
        c.lines(cross);
    }

    // ---- 2. reference triangle (dashed, blue) ----------------------------
    std::vector<OfxPointD> refPts, targetPts;
    for (int k = 0; k < 3; ++k) {
        double x = 0.0, y = 0.0;
        localToCanonical(g, ref[k].x, ref[k].y, x, y);
        refPts.push_back(OfxPointD{x, y});
        double tx = 0.0, ty = 0.0;
        localToCanonical(g, v[k][0], v[k][1], tx, ty);
        targetPts.push_back(OfxPointD{tx, ty});
    }

    addFaded(c, kRefFill, (float)(opacity * 0.09));
    c.fillPolygon(refPts);
    addFaded(c, kRefLine, (float)(opacity * 0.80));
    c.lineWidth(1.4f);
    c.stipple(1);
    c.outlineLoop(refPts);
    c.stipple(0);

    // ---- 3. target triangle (solid, amber / coral-red when wide) ---------
    addFaded(c, hasNegative ? kTargetFillWide : kTargetFill, (float)(opacity * 0.16));
    c.fillPolygon(targetPts);
    const OfxRGBAColourF targetLine = hasNegative ? kTargetLineWide : kTargetLine;
    addFaded(c, targetLine, (float)(opacity * 0.98));
    c.lineWidth(2.2f);
    c.outlineLoop(targetPts);

    // ---- 4. displacement arrows -----------------------------------------
    addFaded(c, kArrowColour, (float)(opacity * 0.90));
    c.lineWidth(1.5f);
    for (int k = 0; k < 3; ++k) {
        const double dxl = v[k][0] - ref[k].x;
        const double dyl = v[k][1] - ref[k].y;
        if (std::sqrt(dxl * dxl + dyl * dyl) <= 0.02)
            continue;
        double ax = 0.0, ay = 0.0, bx = 0.0, by = 0.0;
        localToCanonical(g, ref[k].x, ref[k].y, ax, ay);
        localToCanonical(g, v[k][0], v[k][1], bx, by);
        const double len = distance(ax, ay, bx, by);
        if (len < 1e-9)
            continue;
        const double ux = (bx - ax) / len, uy = (by - ay) / len;
        const double head = std::min(g.scale * 0.11, len * 0.45);
        const double endX = bx - ux * head;
        const double endY = by - uy * head;
        std::vector<OfxPointD> seg = {{ax, ay}, {endX, endY}};
        c.lines(seg);
        drawArrowHead(c, endX, endY, ux, uy, head);
    }

    // ---- 5. vertex handles (large, tactile R / G / B discs) --------------
    const char* pNames[3] = {"R", "G", "B"};
    const double handleR = std::max(g.scale * 0.088, g.radius * 0.055);
    for (int k = 0; k < 3; ++k) {
        const bool active = (m_dragVertex == k);
        const bool hover  = (m_hoverVertex == k) || active;
        const double r = active ? handleR * 1.32 : (hover ? handleR * 1.22 : handleR);
        const OfxRGBAColourF& col = kVertexColour[k];

        if (hover) {
            // soft outer glow ring on hover / drag
            c.colour(col.r, col.g, col.b, (float)(opacity * 0.30));
            c.fillEllipse(targetPts[k].x, targetPts[k].y, r * 1.48, r * 1.48, 32);
        }

        c.colour(col.r, col.g, col.b, (float)(opacity * 0.98));
        c.fillEllipse(targetPts[k].x, targetPts[k].y, r, r, 32);

        c.colour(kVertexOutline.r, kVertexOutline.g, kVertexOutline.b,
                 (float)(opacity * 0.95));
        c.lineWidth(hover ? 2.4f : 1.6f);
        c.ellipse(targetPts[k].x, targetPts[k].y, r, r, 32);

        // crisp R / G / B letter centered inside handle
        c.colour(1.0f, 1.0f, 1.0f, (float)(opacity * 0.98));
        c.text(pNames[k], targetPts[k].x, targetPts[k].y,
               kOfxDrawTextAlignmentCenterH | kOfxDrawTextAlignmentCenterV);

        if (active) {
            // modifier guide rail while dragging
            c.stipple(1);
            if (m_shift) {
                const double ang = std::atan2(ref[k].y, ref[k].x);
                addFaded(c, kSatRailColour, (float)opacity);
                c.lineWidth(1.6f);
                std::vector<OfxPointD> rail = {
                    {g.cx, g.cy},
                    {g.cx + g.radius * 0.95 * std::cos(ang),
                     g.cy + g.radius * 0.95 * std::sin(ang)},
                };
                c.lines(rail);
            } else if (m_alt) {
                const double r0 = std::hypot(m_dragStart[k][0], m_dragStart[k][1]) * g.scale;
                addFaded(c, kHueRailColour, (float)opacity);
                c.lineWidth(1.6f);
                c.ellipse(g.cx, g.cy, r0, r0, 64);
            } else {
                addFaded(c, kRingColour, (float)(opacity * 0.45));
                c.lineWidth(1.1f);
                std::vector<OfxPointD> ray = {{g.cx, g.cy}, {targetPts[k].x, targetPts[k].y}};
                c.lines(ray);
            }
            c.stipple(0);

            // live ΔHue / Sat readout next to active handle
            double dHue = 0.0, sat = 100.0;
            primaryPolarDelta(k, v[k][0], v[k][1], dHue, sat);
            char tip[64];
            std::snprintf(tip, sizeof(tip), "%s %+.1f deg  %.0f%%", pNames[k], dHue, sat);
            c.colour(0.96f, 0.97f, 1.0f, (float)(opacity * 0.98));
            c.text(tip, targetPts[k].x, targetPts[k].y + r * 1.9,
                   kOfxDrawTextAlignmentCenterH);
        }
    }

    // ---- 6. minimal surrounding cues (top badge + bottom shortcut hint) --
    {
        char topLabel[96];
        std::snprintf(topLabel, sizeof(topLabel), "%s%s",
                      mode == ctparam::kModeSource ? "Source" : "Target",
                      hasNegative ? "  [WIDE]" : "");
        addFaded(c, hasNegative ? kTargetLineWide : OfxRGBAColourF{0.88f, 0.91f, 0.96f, 1.0f},
                 (float)(opacity * 0.92));
        c.text(topLabel, g.cx, g.cy + g.radius * 1.18, kOfxDrawTextAlignmentCenterH);

        addFaded(c, kRingColour, (float)(opacity * 0.72));
        c.text("Shift:Sat  Opt:Hue  Cmd:Fine  2x:Reset",
               g.cx, g.cy - g.radius * 1.18, kOfxDrawTextAlignmentCenterH);
    }

    c.end();
    return true;
}

// =============================================================================
//  interaction
// =============================================================================
bool ChromaTriInteract::penDown(const OFX::PenArgs& args)
{
    if (!ensureParams())
        return false;

    const double t = args.time;
    if (m_showOverlay && !m_showOverlay->getValueAtTime(t))
        return false;

    const Geometry g = computeGeometry(args);
    double v[3][2];
    readVertices(t, v);

    const double penX = args.penPosition.x;
    const double penY = args.penPosition.y;
    const double hitR = hitRadiusCanonical(args, g);

    int hit = -1;
    double bestDist = hitR;
    for (int k = 0; k < 3; ++k) {
        double x = 0.0, y = 0.0;
        localToCanonical(g, v[k][0], v[k][1], x, y);
        const double d = distance(penX, penY, x, y);
        if (d <= bestDist) {
            bestDist = d;
            hit = k;
        }
    }

    if (hit < 0) {
        // inside the disc -> move the whole HUD
        if (distance(penX, penY, g.cx, g.cy) <= g.radius) {
            hit = 3;
        } else {
            return false;
        }
    }

    // Double click on the same vertex resets just that vertex - but only when the
    // previous click did *not* turn into a drag, otherwise two quick successive
    // adjustments of the same primary would wipe the first one.
    if (hit >= 0 && hit < 3) {
        const auto now = std::chrono::steady_clock::now();
        if (m_lastClickVertex == hit && !m_lastClickMoved) {
            const auto dt = std::chrono::duration_cast<std::chrono::milliseconds>(
                                now - m_lastClickTime)
                                .count();
            if (dt < 300) {
                resetVertex(hit);
                m_lastClickVertex = -1;
                return true;
            }
        }
        m_lastClickVertex = hit;
        m_lastClickTime = now;
        m_lastClickMoved = false;
    }

    m_dragVertex = hit;
    for (int k = 0; k < 3; ++k) {
        m_dragStart[k][0] = v[k][0];
        m_dragStart[k][1] = v[k][1];
    }
    if (m_hudPos)
        m_hudPos->getValue(m_dragStartHud[0], m_dragStartHud[1]);
    m_dragPenCanonical[0] = penX;
    m_dragPenCanonical[1] = penY;

    if (_effect)
        _effect->beginEditBlock("TriMatrix drag");

    requestRedraw();
    return true;
}

bool ChromaTriInteract::penMotion(const OFX::PenArgs& args)
{
    if (!ensureParams())
        return false;

    const double t = args.time;
    if (m_showOverlay && !m_showOverlay->getValueAtTime(t))
        return false;

    const Geometry g = computeGeometry(args);
    const double penX = args.penPosition.x;
    const double penY = args.penPosition.y;

    if (m_dragVertex < 0) {
        // hover feedback only
        double v[3][2];
        readVertices(t, v);
        const double hitR = hitRadiusCanonical(args, g);
        int hover = -1;
        for (int k = 0; k < 3; ++k) {
            double x = 0.0, y = 0.0;
            localToCanonical(g, v[k][0], v[k][1], x, y);
            if (distance(penX, penY, x, y) <= hitR) {
                hover = k;
                break;
            }
        }
        if (hover != m_hoverVertex) {
            m_hoverVertex = hover;
            requestRedraw();
            return true;
        }
        // still return true inside the disc so the host shows no "grab" cursor
        return distance(penX, penY, g.cx, g.cy) <= g.radius;
    }

    if (m_dragVertex == 3) {
        // move the HUD: camera-relative offset in normalised picture units
        double rodW = 1920.0, rodH = 1080.0;
        if (_effect != nullptr) {
            OFX::Clip* src = _effect->fetchClip(kOfxImageEffectSimpleSourceClipName);
            if (src != nullptr && src->isConnected()) {
                const OfxRectD rod = src->getRegionOfDefinition(t);
                if (rod.x2 > rod.x1 && rod.y2 > rod.y1) {
                    rodW = rod.x2 - rod.x1;
                    rodH = rod.y2 - rod.y1;
                }
            }
        }
        const double dx = (penX - m_dragPenCanonical[0]) / rodW;
        const double dy = (penY - m_dragPenCanonical[1]) / rodH;
        double nx = m_dragStartHud[0] + dx;
        double ny = m_dragStartHud[1] + dy;
        nx = std::min(1.8, std::max(-0.8, nx));
        ny = std::min(1.5, std::max(-0.5, ny));
        if (m_hudPos)
            m_hudPos->setValue(nx, ny);
        requestRedraw();
        return true;
    }

    // ---- dragging a vertex --------------------------------------------------
    double lx = 0.0, ly = 0.0;
    canonicalToLocal(g, penX, penY, lx, ly);

    const int k = m_dragVertex;
    double wantX = lx;
    double wantY = ly;

    ctm::Vec2 ref[3];
    ctm::referenceVertices(ref);

    if (m_cmd) {
        // fine tuning: move 15% of the requested delta
        const double baseX = m_dragStart[k][0];
        const double baseY = m_dragStart[k][1];
        wantX = baseX + (wantX - baseX) * 0.15;
        wantY = baseY + (wantY - baseY) * 0.15;
    }

    if (m_shift) {
        // project on the white-point -> reference vertex ray (saturation only)
        const double ux = ref[k].x;
        const double uy = ref[k].y;
        const double len2 = ux * ux + uy * uy;
        const double tproj = (wantX * ux + wantY * uy) / len2;
        const double tclamped = tproj < 0.05 ? 0.05 : tproj;
        wantX = ux * tclamped;
        wantY = uy * tclamped;
    } else if (m_alt) {
        // keep the distance from the white point (hue only)
        const double r0 = std::sqrt(m_dragStart[k][0] * m_dragStart[k][0]
                                    + m_dragStart[k][1] * m_dragStart[k][1]);
        const double r1 = std::sqrt(wantX * wantX + wantY * wantY);
        if (r1 > 1e-6 && r0 > 1e-6) {
            wantX *= r0 / r1;
            wantY *= r0 / r1;
        }
    }

    // keep the value inside the parameter's hard range (-2 .. 2) before the
    // legality check, otherwise Resolve would clip the parameter behind our back
    {
        const double rmax = 1.9;
        const double r = std::sqrt(wantX * wantX + wantY * wantY);
        if (r > rmax) {
            wantX *= rmax / r;
            wantY *= rmax / r;
        }
    }

    // legality: never let the triangle invert or swallow the white point
    ctm::Vec2 prev[3], want[3], fixed[3];
    for (int i = 0; i < 3; ++i) {
        prev[i] = ctm::Vec2{m_dragStart[i][0], m_dragStart[i][1]};
        want[i] = prev[i];
    }
    want[k] = ctm::Vec2{wantX, wantY};
    ctm::clampDraggedVertex(prev, want, k, fixed);

    writeVertex(k, t, fixed[k].x, fixed[k].y);
    m_lastClickMoved = true; // this click became a drag, so it is not a double click
    requestRedraw();
    return true;
}

bool ChromaTriInteract::penUp(const OFX::PenArgs& /*args*/)
{
    if (m_dragVertex < 0)
        return false;
    if (_effect)
        _effect->endEditBlock();
    m_dragVertex = -1;
    requestRedraw();
    return true;
}

void ChromaTriInteract::loseFocus(const OFX::FocusArgs& /*args*/)
{
    // never leave an undo block half open if the focus is stolen mid-drag
    if (m_dragVertex >= 0) {
        if (_effect)
            _effect->endEditBlock();
        m_dragVertex = -1;
        requestRedraw();
    }
    m_shift = m_alt = m_cmd = false;
}

void ChromaTriInteract::gainFocus(const OFX::FocusArgs& /*args*/)
{
}

bool ChromaTriInteract::keyDown(const OFX::KeyArgs& args)
{
    switch (args.keySymbol) {
    case kOfxKey_Shift_L:
    case kOfxKey_Shift_R:
    case kOfxKey_Shift_Lock:
        m_shift = true;
        return true;
    case kOfxKey_Alt_L:
    case kOfxKey_Alt_R:
        m_alt = true;
        return true;
    case kOfxKey_Meta_L:
    case kOfxKey_Meta_R:
    case kOfxKey_Control_L:
    case kOfxKey_Control_R:
        m_cmd = true;
        return true;
    case kOfxKey_Escape:
        if (m_dragVertex >= 0 && m_dragVertex < 3) {
            // cancel: put the vertices back where the drag started
            for (int k = 0; k < 3; ++k)
                writeVertex(k, args.time, m_dragStart[k][0], m_dragStart[k][1]);
            if (_effect)
                _effect->endEditBlock();
            m_dragVertex = -1;
            requestRedraw();
            return true;
        }
        return false;
    default:
        break;
    }
    return false;
}

bool ChromaTriInteract::keyUp(const OFX::KeyArgs& args)
{
    switch (args.keySymbol) {
    case kOfxKey_Shift_L:
    case kOfxKey_Shift_R:
    case kOfxKey_Shift_Lock:
        m_shift = false;
        return true;
    case kOfxKey_Alt_L:
    case kOfxKey_Alt_R:
        m_alt = false;
        return true;
    case kOfxKey_Meta_L:
    case kOfxKey_Meta_R:
    case kOfxKey_Control_L:
    case kOfxKey_Control_R:
        m_cmd = false;
        return true;
    default:
        break;
    }
    return false;
}
