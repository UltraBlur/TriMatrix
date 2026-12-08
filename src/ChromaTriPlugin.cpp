// =============================================================================
//  ChromaTriPlugin.cpp — ChromaTri Matrix OFX plugin
//
//  Render pipeline per pixel
//      encoded input --log2lin(in_oetf)--> linear
//      linear --M_gpu (3x3)--> linear'
//      linear' --lin2log(out_oetf)--> encoded output
//  where M_gpu already contains the gamut conversion (out != in) and the
//  creative matrix.  When both sides are Linear the codec is skipped entirely,
//  so the node is then a pure RGB Mixer.
// =============================================================================
#include "ChromaTriPlugin.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "ofxsImageEffect.h"
#include "ofxsInteract.h"
#include "ofxsLog.h"
#include "ofxsMultiThread.h"
#include "ofxsProcessing.h"
#include "ofxsSupportPrivate.h"

#include "ChromaTriParams.hpp"
#include "ColorScience.hpp"
#include "MatrixMath.hpp"
#include "TriangleInteract.hpp"

#ifdef __APPLE__
extern "C" bool RunChromaTriMetalKernel(void* p_CmdQ, int p_Width, int p_Height,
                                        const float p_Matrix[9], int p_InTF, int p_OutTF,
                                        int p_Convert, int p_ClampNeg,
                                        const float* p_Input, float* p_Output);
#endif

namespace {

/// ChoiceParam::getValueAtTime needs an out-parameter in the OFX 1.4 support lib
inline int choiceAtTime(OFX::ChoiceParam* param, double t, int fallback)
{
    if (param == nullptr)
        return fallback;
    int v = fallback;
    param->getValueAtTime(t, v);
    return v;
}

// -----------------------------------------------------------------------------
// everything the pixel kernels need, computed once per render
// -----------------------------------------------------------------------------
struct MatrixPack
{
    ctm::Mat3 creative;                // triangle -> matrix (+ luma lock + mix)
    ctm::Mat3 pixel;                   // + gamut conversion, what the kernel uses
    float     pixelF[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    int       inTF = 0;
    int       outTF = 0;
    int       inGamut = ctparam::kDefaultInGamut;
    int       outGamut = -1;
    bool      convert = false;         // any non-linear codec involved
    bool      clampNeg = false;
    bool      sameGamutTF = true;      // no colour management at all
    ctm::SolveStatus status = ctm::SolveStatus::Ok;
};

// -----------------------------------------------------------------------------
// image processor
// -----------------------------------------------------------------------------
class ChromaTriProcessor : public OFX::ImageProcessor
{
public:
    explicit ChromaTriProcessor(OFX::ImageEffect& instance) : OFX::ImageProcessor(instance) {}

    void setSrcImg(OFX::Image* img) { _srcImg = img; }
    void setPack(const MatrixPack& pack) { _pack = pack; }

    void processImagesMetal() override;
    void multiThreadProcessImages(OfxRectI window) override;

private:
    void processCpuRect(OfxRectI window);

    OFX::Image* _srcImg = nullptr;
    MatrixPack  _pack;
};

void ChromaTriProcessor::processCpuRect(OfxRectI window)
{
    const int inTF   = _pack.inTF;
    const int outTF  = _pack.outTF;
    const bool conv  = _pack.convert;
    const bool clamp = _pack.clampNeg;
    const float* m   = _pack.pixelF;

    for (int y = window.y1; y < window.y2; ++y) {
        if (_effect.abort())
            break;

        float* dstPix = static_cast<float*>(_dstImg->getPixelAddress(window.x1, y));
        if (dstPix == nullptr)
            continue;

        for (int x = window.x1; x < window.x2; ++x) {
            const float* srcPix =
                _srcImg ? static_cast<const float*>(_srcImg->getPixelAddress(x, y)) : nullptr;

            if (srcPix == nullptr) {
                dstPix[0] = dstPix[1] = dstPix[2] = dstPix[3] = 0.0f;
            } else {
                float r = srcPix[0];
                float g = srcPix[1];
                float b = srcPix[2];

                if (conv) {
                    r = ctm::log2linF(inTF, r);
                    g = ctm::log2linF(inTF, g);
                    b = ctm::log2linF(inTF, b);
                }

                float R = m[0] * r + m[1] * g + m[2] * b;
                float G = m[3] * r + m[4] * g + m[5] * b;
                float B = m[6] * r + m[7] * g + m[8] * b;

                if (clamp) {
                    R = std::max(R, 0.0f);
                    G = std::max(G, 0.0f);
                    B = std::max(B, 0.0f);
                }

                if (conv) {
                    R = ctm::lin2logF(outTF, R);
                    G = ctm::lin2logF(outTF, G);
                    B = ctm::lin2logF(outTF, B);
                }

                dstPix[0] = R;
                dstPix[1] = G;
                dstPix[2] = B;
                dstPix[3] = srcPix[3];
            }

            dstPix += 4;
        }
    }
}

void ChromaTriProcessor::multiThreadProcessImages(OfxRectI window)
{
    processCpuRect(window);
}

void ChromaTriProcessor::processImagesMetal()
{
#ifdef __APPLE__
    const OfxRectI& bounds = _srcImg->getBounds();
    const int width  = bounds.x2 - bounds.x1;
    const int height = bounds.y2 - bounds.y1;

    // Resolve hands out MTLBuffer-backed images on the Metal path: the pixel data
    // pointer *is* the id<MTLBuffer> (same convention as Resolve's GainPlugin).
    float* input  = static_cast<float*>(_srcImg->getPixelData());
    float* output = static_cast<float*>(_dstImg->getPixelData());

    if (RunChromaTriMetalKernel(_pMetalCmdQ, width, height, _pack.pixelF, _pack.inTF,
                                _pack.outTF, _pack.convert ? 1 : 0, _pack.clampNeg ? 1 : 0,
                                input, output)) {
        return;
    }

    // GPU path unavailable -> never lose the frame, render it on the CPU instead
    OFX::Log::print("ChromaTri: Metal kernel unavailable, falling back to CPU");
    processCpuRect(bounds);
#else
    OFX::throwSuiteStatusException(kOfxStatErrUnsupported);
#endif
}

// -----------------------------------------------------------------------------
// the plugin
// -----------------------------------------------------------------------------
class ChromaTriPlugin : public OFX::ImageEffect
{
public:
    explicit ChromaTriPlugin(OfxImageEffectHandle handle);

    void render(const OFX::RenderArguments& args) override;
    bool isIdentity(const OFX::IsIdentityArguments& args, OFX::Clip*& identityClip,
                    double& identityTime) override;
    void changedParam(const OFX::InstanceChangedArgs& args,
                      const std::string& paramName) override;

private:
    void readVertices(double t, ctm::Vec2 v[3]) const;
    void writeVertex(int index, double x, double y);
    void resetAllVertices();
    MatrixPack computeMatrices(double t) const;
    void refreshReadout(double t);
    bool configIsIdentity(const MatrixPack& pack) const;

    OFX::Clip* m_DstClip = nullptr;
    OFX::Clip* m_SrcClip = nullptr;

    OFX::ChoiceParam*     m_InGamut = nullptr;
    OFX::ChoiceParam*     m_InOETF = nullptr;
    OFX::ChoiceParam*     m_OutGamut = nullptr;
    OFX::ChoiceParam*     m_OutOETF = nullptr;
    OFX::ChoiceParam*     m_MatrixMode = nullptr;
    OFX::BooleanParam*    m_StrictLuma = nullptr;
    OFX::Double2DParam*   m_Vertex[3] = {nullptr, nullptr, nullptr};
    OFX::PushButtonParam* m_ResetTriangle = nullptr;
    OFX::DoubleParam*     m_Mix = nullptr;
    OFX::BooleanParam*    m_ClampNeg = nullptr;
    OFX::StringParam*     m_Readout = nullptr;
};

ChromaTriPlugin::ChromaTriPlugin(OfxImageEffectHandle handle) : OFX::ImageEffect(handle)
{
    m_DstClip = fetchClip(kOfxImageEffectOutputClipName);
    m_SrcClip = fetchClip(kOfxImageEffectSimpleSourceClipName);

    m_InGamut       = fetchChoiceParam(ctparam::kInGamut);
    m_InOETF        = fetchChoiceParam(ctparam::kInOETF);
    m_OutGamut      = fetchChoiceParam(ctparam::kOutGamut);
    m_OutOETF       = fetchChoiceParam(ctparam::kOutOETF);
    m_MatrixMode    = fetchChoiceParam(ctparam::kMatrixMode);
    m_StrictLuma    = fetchBooleanParam(ctparam::kStrictLumaLock);
    m_Vertex[0]     = fetchDouble2DParam(ctparam::kVertexR);
    m_Vertex[1]     = fetchDouble2DParam(ctparam::kVertexG);
    m_Vertex[2]     = fetchDouble2DParam(ctparam::kVertexB);
    m_ResetTriangle = fetchPushButtonParam(ctparam::kResetTriangle);
    m_Mix           = fetchDoubleParam(ctparam::kMix);
    m_ClampNeg      = fetchBooleanParam(ctparam::kClampNegatives);
    m_Readout       = fetchStringParam(ctparam::kMatrixReadout);

    refreshReadout(0.0);
}

void ChromaTriPlugin::readVertices(double t, ctm::Vec2 v[3]) const
{
    ctm::Vec2 ref[3];
    ctm::referenceVertices(ref);
    for (int k = 0; k < 3; ++k) {
        v[k] = ref[k];
        if (m_Vertex[k] != nullptr) {
            double x = ref[k].x, y = ref[k].y;
            m_Vertex[k]->getValueAtTime(t, x, y);
            v[k] = ctm::Vec2{x, y};
        }
    }
}

void ChromaTriPlugin::writeVertex(int index, double x, double y)
{
    if (index < 0 || index > 2 || m_Vertex[index] == nullptr)
        return;
    m_Vertex[index]->setValue(x, y);
}

void ChromaTriPlugin::resetAllVertices()
{
    ctm::Vec2 ref[3];
    ctm::referenceVertices(ref);
    for (int k = 0; k < 3; ++k)
        writeVertex(k, ref[k].x, ref[k].y);
}

MatrixPack ChromaTriPlugin::computeMatrices(double t) const
{
    MatrixPack pack;

    pack.inGamut = std::min(std::max(choiceAtTime(m_InGamut, t, ctparam::kDefaultInGamut), 0),
                            ctm::kGamutCount - 1);
    pack.inTF    = std::min(std::max(choiceAtTime(m_InOETF, t, ctparam::kDefaultInOETF), 0),
                            ctm::kTFCount - 1);
    pack.outGamut = ctparam::outputGamutFromChoice(choiceAtTime(m_OutGamut, t, 0));
    pack.outTF    = ctparam::outputOETFFromChoice(choiceAtTime(m_OutOETF, t, 0));
    if (pack.outGamut >= ctm::kGamutCount)
        pack.outGamut = -1;
    if (pack.outTF >= ctm::kTFCount)
        pack.outTF = -1;

    const int effectiveOutTF = (pack.outTF < 0) ? pack.inTF : pack.outTF;

    ctm::Vec2 v[3];
    readVertices(t, v);

    const int mode = choiceAtTime(m_MatrixMode, t, ctparam::kModeTarget);
    const ctm::TriangleSolution sol =
        ctm::solveTriangle(v, mode == ctparam::kModeSource ? ctm::TriangleMode::Source
                                                           : ctm::TriangleMode::Target);
    pack.status = sol.status;
    // defensive: an illegal triangle (should never happen thanks to the drag
    // clamp) silently degrades to identity instead of producing NaN pixels
    ctm::Mat3 T = sol.ok() ? sol.T : ctm::Mat3{};

    if (m_StrictLuma && m_StrictLuma->getValueAtTime(t)) {
        // Lock CIE Y in the internal AP1 working space — because M_In->AP1 and
        // M_AP1->Out preserve CIE Y, this preserves CIE Y across every gamut pair.
        double y0[3];
        ctm::lumaCoefficients(ctm::kMatrixWorkingGamut, y0);
        T = ctm::applyStrictLumaLock(T, y0);
    }

    const double mix = m_Mix ? m_Mix->getValueAtTime(t) : 1.0;
    pack.creative = ctm::applyMix(T, std::min(1.0, std::max(0.0, mix)));
    pack.pixel    = ctm::buildPixelMatrix(pack.creative, pack.inGamut, pack.outGamut);

    pack.clampNeg = m_ClampNeg ? m_ClampNeg->getValueAtTime(t) : false;

    // A codec round trip is only skipped when *both* sides are linear; otherwise
    // the matrix must be applied in linear light, which needs the decode/encode.
    const bool outLinear = (effectiveOutTF == ctm::kTFLinear);
    pack.convert = !(pack.inTF == ctm::kTFLinear && outLinear);
    pack.outTF   = effectiveOutTF;

    pack.sameGamutTF = (pack.outGamut < 0 || pack.outGamut == pack.inGamut)
                       && (pack.outTF == pack.inTF);

    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            pack.pixelF[i * 3 + j] = static_cast<float>(pack.pixel[i][j]);

    return pack;
}

bool ChromaTriPlugin::configIsIdentity(const MatrixPack& pack) const
{
    return pack.sameGamutTF && !pack.clampNeg && ctm::matrixIsIdentity(pack.pixel, 1e-7);
}

void ChromaTriPlugin::render(const OFX::RenderArguments& args)
{
    if (m_DstClip->getPixelDepth() != OFX::eBitDepthFloat
        || m_DstClip->getPixelComponents() != OFX::ePixelComponentRGBA) {
        OFX::throwSuiteStatusException(kOfxStatErrUnsupported);
    }

    std::unique_ptr<OFX::Image> dst(m_DstClip->fetchImage(args.time));
    if (!dst) {
        OFX::throwSuiteStatusException(kOfxStatFailed);
        return;
    }
    std::unique_ptr<OFX::Image> src(m_SrcClip->fetchImage(args.time));
    if (!src) {
        // no source: nothing sensible to produce, leave the buffer alone
        return;
    }

    if (src->getPixelDepth() != OFX::eBitDepthFloat
        || src->getPixelComponents() != OFX::ePixelComponentRGBA) {
        OFX::throwSuiteStatusException(kOfxStatErrUnsupported);
    }

    const MatrixPack pack = computeMatrices(args.time);

    ChromaTriProcessor processor(*this);
    processor.setSrcImg(src.get());
    processor.setDstImg(dst.get());
    processor.setPack(pack);
    processor.setGPURenderArgs(args);
    processor.setRenderWindow(args.renderWindow);
    processor.process();
}

bool ChromaTriPlugin::isIdentity(const OFX::IsIdentityArguments& args,
                                 OFX::Clip*& identityClip, double& identityTime)
{
    const MatrixPack pack = computeMatrices(args.time);
    if (configIsIdentity(pack)) {
        identityClip = m_SrcClip;
        identityTime = args.time;
        return true;
    }
    return false;
}

void ChromaTriPlugin::refreshReadout(double t)
{
    if (m_Readout == nullptr)
        return;

    const MatrixPack pack = computeMatrices(t);
    std::string text = ctm::formatMatrix(pack.creative);
    if (pack.status != ctm::SolveStatus::Ok) {
        text += "\n! triangle invalid: ";
        text += ctm::solveStatusName(pack.status);
    }
    if (pack.outGamut >= 0 && pack.outGamut != pack.inGamut) {
        text += "\n-> ";
        text += ctm::gamutName(pack.outGamut);
    }

    std::string current;
    m_Readout->getValue(current);
    if (current != text)
        m_Readout->setValue(text);
}

void ChromaTriPlugin::changedParam(const OFX::InstanceChangedArgs& args,
                                   const std::string& paramName)
{
    if (paramName == ctparam::kMatrixReadout)
        return; // our own write, never recurse into refreshReadout

    if (paramName == ctparam::kResetTriangle) {
        resetAllVertices();
        refreshReadout(args.time);
        return;
    }

    // Everything else can move the matrix (vertices, mode, luma lock, mix,
    // gamuts), so simply recompute - it is cheap and idempotent.
    refreshReadout(args.time);
}

} // namespace

// =============================================================================
//  factory
// =============================================================================
using namespace OFX;

ChromaTriPluginFactory::ChromaTriPluginFactory()
    : OFX::PluginFactoryHelper<ChromaTriPluginFactory>(kChromaTriPluginIdentifier,
                                                       kChromaTriPluginVersionMajor,
                                                       kChromaTriPluginVersionMinor)
{
}

void ChromaTriPluginFactory::describe(OFX::ImageEffectDescriptor& desc)
{
    desc.setLabels(kChromaTriPluginName, kChromaTriPluginName, kChromaTriPluginName);
    desc.setPluginGrouping(kChromaTriPluginGrouping);
    desc.setPluginDescription(kChromaTriPluginDescription);

    desc.addSupportedContext(eContextFilter);
    desc.addSupportedContext(eContextGeneral);

    desc.addSupportedBitDepth(eBitDepthFloat);

    desc.setSingleInstance(false);
    desc.setHostFrameThreading(false);
    desc.setSupportsMultiResolution(false);
    desc.setSupportsTiles(false);
    desc.setTemporalClipAccess(false);
    desc.setRenderTwiceAlways(false);
    desc.setSupportsMultipleClipPARs(false);

#ifdef __APPLE__
    desc.setSupportsMetalRender(true);
#endif

    // pure 3x3 per-pixel maths -> Resolve may bake us into a 3D LUT
    desc.setNoSpatialAwareness(true);

    desc.setOverlayInteractDescriptor(new ChromaTriOverlayDescriptor());
}

void ChromaTriPluginFactory::describeInContext(OFX::ImageEffectDescriptor& desc,
                                               OFX::ContextEnum /*context*/)
{
    ClipDescriptor* srcClip = desc.defineClip(kOfxImageEffectSimpleSourceClipName);
    srcClip->addSupportedComponent(ePixelComponentRGBA);
    srcClip->setTemporalClipAccess(false);
    srcClip->setSupportsTiles(false);
    srcClip->setIsMask(false);

    ClipDescriptor* dstClip = desc.defineClip(kOfxImageEffectOutputClipName);
    dstClip->addSupportedComponent(ePixelComponentRGBA);
    dstClip->setSupportsTiles(false);

    PageParamDescriptor* page = desc.definePageParam("Controls");

    // ---- group 1: colour management -------------------------------------
    GroupParamDescriptor* cmGroup = desc.defineGroupParam("colourManagement");
    cmGroup->setLabels("Color Management", "Color Management", "Color Management");
    cmGroup->setOpen(false);
    page->addChild(*cmGroup);

    {
        ChoiceParamDescriptor* p = desc.defineChoiceParam(ctparam::kInGamut);
        p->setLabels("Input Gamut", "Input Gamut", "Input Gamut");
        p->setHint("Gamut the incoming image is encoded in (linear light is derived "
                   "with the transfer curve below).");
        for (int i = 0; i < ctm::kGamutCount; ++i)
            p->appendOption(ctm::gamutName(i), ctm::gamutName(i));
        p->setDefault(ctparam::kDefaultInGamut);
        p->setParent(*cmGroup);
        page->addChild(*p);
    }
    {
        ChoiceParamDescriptor* p = desc.defineChoiceParam(ctparam::kInOETF);
        p->setLabels("Input Transfer", "Input Transfer", "Input Transfer");
        p->setHint("Opto-electronic transfer function of the incoming image.");
        for (int i = 0; i < ctm::kTFCount; ++i)
            p->appendOption(ctm::transferName(i), ctm::transferName(i));
        p->setDefault(ctparam::kDefaultInOETF);
        p->setParent(*cmGroup);
        page->addChild(*p);
    }
    {
        ChoiceParamDescriptor* p = desc.defineChoiceParam(ctparam::kOutGamut);
        p->setLabels("Output Gamut", "Output Gamut", "Output Gamut");
        p->setHint("Keep it on 'Same as Input' unless you want the node to convert.");
        for (int i = 0; i < ctparam::kOutputGamutChoiceCount; ++i)
            p->appendOption(ctparam::outputGamutLabel(i), ctparam::outputGamutLabel(i));
        p->setDefault(0);
        p->setParent(*cmGroup);
        page->addChild(*p);
    }
    {
        ChoiceParamDescriptor* p = desc.defineChoiceParam(ctparam::kOutOETF);
        p->setLabels("Output Transfer", "Output Transfer", "Output Transfer");
        p->setHint("Keep it on 'Same as Input' unless you want the node to convert.");
        for (int i = 0; i < ctparam::kOutputOETFChoiceCount; ++i)
            p->appendOption(ctparam::outputOETFLabel(i), ctparam::outputOETFLabel(i));
        p->setDefault(0);
        p->setParent(*cmGroup);
        page->addChild(*p);
    }

    // ---- group 2: triangle ----------------------------------------------
    GroupParamDescriptor* triGroup = desc.defineGroupParam("triangleControls");
    triGroup->setLabels("Triangle Controls", "Triangle Controls", "Triangle Controls");
    triGroup->setOpen(true);
    page->addChild(*triGroup);

    {
        ChoiceParamDescriptor* p = desc.defineChoiceParam(ctparam::kMatrixMode);
        p->setLabels("Matrix Mode", "Matrix Mode", "Matrix Mode");
        p->setHint("Target: map the reference primaries onto the drawn triangle "
                   "(creative). Source: the inverse, to correct a known skew.");
        p->appendOption("Target (Creative)", "Target (Creative)");
        p->appendOption("Source (Inverse)", "Source (Inverse)");
        p->setDefault(ctparam::kModeTarget);
        p->setParent(*triGroup);
        page->addChild(*p);
    }
    {
        BooleanParamDescriptor* p = desc.defineBooleanParam(ctparam::kStrictLumaLock);
        p->setLabels("Strict Luma Lock", "Strict Luma Lock", "Strict Luma Lock");
        p->setHint("Off: only the row sums are locked (Resolve RGB Mixer 'Preserve "
                   "Luminance'). On: the CIE Y weighting of the input gamut is "
                   "preserved for every pixel as well.");
        p->setDefault(false);
        p->setParent(*triGroup);
        page->addChild(*p);
    }

    const char* vertexNames[3] = {ctparam::kVertexR, ctparam::kVertexG, ctparam::kVertexB};
    const char* vertexLabels[3] = {"Red Vertex", "Green Vertex", "Blue Vertex"};
    const char* vertexHints[3] = {
        "Position of the red primary in the abstract triangle plane.",
        "Position of the green primary in the abstract triangle plane.",
        "Position of the blue primary in the abstract triangle plane.",
    };
    ctm::Vec2 ref[3];
    ctm::referenceVertices(ref);
    for (int k = 0; k < 3; ++k) {
        Double2DParamDescriptor* p = desc.defineDouble2DParam(vertexNames[k]);
        p->setLabels(vertexLabels[k], vertexLabels[k], vertexLabels[k]);
        p->setHint(vertexHints[k]);
        p->setDefault(ref[k].x, ref[k].y);
        p->setRange(-2.0, -2.0, 2.0, 2.0);
        p->setDisplayRange(-1.5, -1.5, 1.5, 1.5);
        p->setIncrement(0.002);
        p->setParent(*triGroup);
        page->addChild(*p);
    }
    {
        PushButtonParamDescriptor* p = desc.definePushButtonParam(ctparam::kResetTriangle);
        p->setLabels("Reset Triangle", "Reset Triangle", "Reset Triangle");
        p->setHint("Restore the reference equilateral triangle (identity matrix).");
        p->setParent(*triGroup);
        page->addChild(*p);
    }

    // ---- group 3: output & mix ------------------------------------------
    GroupParamDescriptor* outGroup = desc.defineGroupParam("outputMix");
    outGroup->setLabels("Output & Mix", "Output & Mix", "Output & Mix");
    outGroup->setOpen(true);
    page->addChild(*outGroup);

    {
        DoubleParamDescriptor* p = desc.defineDoubleParam(ctparam::kMix);
        p->setLabels("Mix", "Mix", "Mix");
        p->setHint("Blend between the identity matrix (0) and the drawn triangle (1).");
        p->setDefault(1.0);
        p->setRange(0.0, 1.0);
        p->setDisplayRange(0.0, 1.0);
        p->setIncrement(0.01);
        p->setDoubleType(eDoubleTypePlain);
        p->setParent(*outGroup);
        page->addChild(*p);
    }
    {
        BooleanParamDescriptor* p = desc.defineBooleanParam(ctparam::kClampNegatives);
        p->setLabels("Clamp Negatives", "Clamp Negatives", "Clamp Negatives");
        p->setHint("Clamp the linear result at 0. Off keeps wide-gamut excursions, "
                   "which is what you want inside a linear timeline.");
        p->setDefault(false);
        p->setParent(*outGroup);
        page->addChild(*p);
    }
    {
        StringParamDescriptor* p = desc.defineStringParam(ctparam::kMatrixReadout);
        p->setLabels("Matrix", "Matrix", "Matrix");
        p->setHint("Live 3x3 read-out. The nine numbers can be typed straight into a "
                   "RGB Mixer or a DCTL.");
        p->setDefault("");
        p->setParent(*outGroup);
        page->addChild(*p);
    }

    // ---- group 4: overlay -----------------------------------------------
    GroupParamDescriptor* hudGroup = desc.defineGroupParam("overlayHud");
    hudGroup->setLabels("Overlay HUD", "Overlay HUD", "Overlay HUD");
    hudGroup->setOpen(true);
    page->addChild(*hudGroup);

    {
        BooleanParamDescriptor* p = desc.defineBooleanParam(ctparam::kShowOverlay);
        p->setLabels("Show Overlay", "Show Overlay", "Show Overlay");
        p->setHint("Draw the triangle widget in the viewer (OpenFX Overlay mode).");
        p->setDefault(true);
        p->setParent(*hudGroup);
        page->addChild(*p);
    }
    {
        Double2DParamDescriptor* p = desc.defineDouble2DParam(ctparam::kHudPos);
        p->setLabels("HUD Position", "HUD Position", "HUD Position");
        p->setHint("Centre of the widget, normalised to the picture. >1.0 places it in "
                   "the off-canvas margin to the right of the video frame.");
        p->setDefault(ctparam::kDefaultHudPosX, ctparam::kDefaultHudPosY);
        p->setRange(-0.8, -0.5, 1.8, 1.5);
        p->setDisplayRange(-0.5, 0.0, 1.5, 1.0);
        p->setIncrement(0.01);
        p->setDoubleType(eDoubleTypePlain);
        p->setParent(*hudGroup);
        page->addChild(*p);
    }
    {
        DoubleParamDescriptor* p = desc.defineDoubleParam(ctparam::kHudSize);
        p->setLabels("HUD Size", "HUD Size", "HUD Size");
        p->setHint("Widget diameter as a fraction of the picture height.");
        p->setDefault(ctparam::kDefaultHudSize);
        p->setRange(0.15, 0.90);
        p->setDisplayRange(0.15, 0.90);
        p->setIncrement(0.01);
        p->setDoubleType(eDoubleTypePlain);
        p->setParent(*hudGroup);
        page->addChild(*p);
    }
    {
        DoubleParamDescriptor* p = desc.defineDoubleParam(ctparam::kHudOpacity);
        p->setLabels("HUD Opacity", "HUD Opacity", "HUD Opacity");
        p->setDefault(ctparam::kDefaultHudAlpha);
        p->setRange(0.15, 1.0);
        p->setDisplayRange(0.15, 1.0);
        p->setIncrement(0.01);
        p->setDoubleType(eDoubleTypePlain);
        p->setParent(*hudGroup);
        page->addChild(*p);
    }
}

OFX::ImageEffect* ChromaTriPluginFactory::createInstance(OfxImageEffectHandle handle,
                                                         OFX::ContextEnum /*context*/)
{
    return new ChromaTriPlugin(handle);
}

void OFX::Plugin::getPluginIDs(OFX::PluginFactoryArray& ids)
{
    static ChromaTriPluginFactory factory;
    ids.push_back(&factory);
}
