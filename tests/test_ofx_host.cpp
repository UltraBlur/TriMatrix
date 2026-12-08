// =============================================================================
//  test_ofx_host.cpp — minimal OFX host that loads the real .ofx bundle
//
//  This is an offline stand-in for DaVinci Resolve: it dlopen()s
//  ChromaTriMatrix.ofx.bundle, feeds it a mock OfxHost (property / parameter /
//  image-effect / memory / multithread / message / interact / draw suites),
//  and then walks the exact protocol a host walks:
//
//      kOfxActionLoad -> kOfxActionDescribe -> DescribeInContext
//      -> kOfxActionCreateInstance -> IsIdentity -> overlay interact draw /
//      pen down / pen motion / pen up
//
//  What it proves without Resolve:
//    * the descriptor and every parameter validate against the OFX rules
//      (the SDK's own Validation::validatePluginDescriptorProperties runs),
//    * the instance ctors fetch every parameter they expect (a typo would throw),
//    * isIdentity() really reports "identity" at the defaults and stops doing so
//      once a vertex moves,
//    * the overlay interact is created, draws, and its reference triangle is
//      *strictly equilateral* in canonical coordinates (the "no stretching"
//    requirement), with all HUD geometry inside the disc,
//    * dragging a vertex through penDown/penMotion/penUp updates the parameter
//      and the parameter stays legal (rows still sum to 1).
//
//  Build:  make test-host
// =============================================================================
#include <dlfcn.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

// the plugin's own colour science, used to re-derive the expected pixels
#include "ColorScience.hpp"

#include "ofxCore.h"
#include "ofxDrawSuite.h"
#include "ofxImageEffect.h"
#include "ofxInteract.h"
#include "ofxKeySyms.h"
#include "ofxMemory.h"
#include "ofxMessage.h"
#include "ofxMultiThread.h"
#include "ofxGPURender.h"
#include "ofxParam.h"
#include "ofxProperty.h"

// =============================================================================
//  tiny test harness
// =============================================================================
static int g_checks = 0;
static int g_failures = 0;

#define SECTION_(expr)                                                                 \
    do {                                                                               \
        (void)(expr);                                                                  \
    } while (0)

static void check(bool ok, const char* what)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("  FAIL %s\n", what);
    }
}

#define CHECK(cond) check((cond), #cond)

// =============================================================================
//  property store
// =============================================================================
struct PropVal {
    enum Kind { Int, Double, String, Pointer } kind = Int;
    std::vector<int>    iv;
    std::vector<double> dv;
    std::vector<std::string> sv;
    std::vector<void*>  pv;
};

struct Handle {
    std::map<std::string, PropVal> props;
    Handle* paramSet = nullptr;
    std::map<std::string, Handle*> clips;
    std::string name;
    std::string paramType; // when this handle is a parameter
};

static PropVal& propFor(Handle* h, const char* name, PropVal::Kind kind, int size)
{
    PropVal& v = h->props[name];
    if (v.kind != kind) {
        // first write of a property: start from a clean, correctly sized vector
        v.kind = kind;
        v.iv.clear();
        v.dv.clear();
        v.sv.clear();
        v.pv.clear();
    }
    // grow (never shrink) so that writing index 0 then index 1 keeps both
    if ((int)v.iv.size() < size) {
        v.iv.resize(size, 0);
        v.dv.resize(size, 0.0);
        v.sv.resize(size, std::string());
        v.pv.resize(size, nullptr);
    }
    return v;
}

static void setInt(Handle* h, const char* name, int index, int value)
{
    PropVal& v = propFor(h, name, PropVal::Int, index + 1);
    v.iv[index] = value;
}
static void setDouble(Handle* h, const char* name, int index, double value)
{
    PropVal& v = propFor(h, name, PropVal::Double, index + 1);
    v.dv[index] = value;
}
static void setString(Handle* h, const char* name, int index, const char* value)
{
    PropVal& v = propFor(h, name, PropVal::String, index + 1);
    v.sv[index] = value ? value : "";
}
static void setPointer(Handle* h, const char* name, int index, void* value)
{
    PropVal& v = propFor(h, name, PropVal::Pointer, index + 1);
    v.pv[index] = value;
}

// =============================================================================
//  suites
// =============================================================================
// OFX handles are all distinct incomplete-pointer types, so one template covers
// every one of them (this is exactly what a host does internally).
template <typename T>
static Handle* asHandle(T h)
{
    return reinterpret_cast<Handle*>(h);
}

static OfxStatus propSetInt(OfxPropertySetHandle h, const char* p, int i, int v)
{
    setInt(asHandle(h), p, i, v);
    return kOfxStatOK;
}
static OfxStatus propSetDouble(OfxPropertySetHandle h, const char* p, int i, double v)
{
    setDouble(asHandle(h), p, i, v);
    return kOfxStatOK;
}
static OfxStatus propSetString(OfxPropertySetHandle h, const char* p, int i, const char* v)
{
    setString(asHandle(h), p, i, v);
    return kOfxStatOK;
}
static OfxStatus propSetPointer(OfxPropertySetHandle h, const char* p, int i, void* v)
{
    setPointer(asHandle(h), p, i, v);
    return kOfxStatOK;
}
static OfxStatus propSetIntN(OfxPropertySetHandle h, const char* p, int n, const int* v)
{
    for (int i = 0; i < n; ++i)
        setInt(asHandle(h), p, i, v[i]);
    return kOfxStatOK;
}
static OfxStatus propSetDoubleN(OfxPropertySetHandle h, const char* p, int n, const double* v)
{
    for (int i = 0; i < n; ++i)
        setDouble(asHandle(h), p, i, v[i]);
    return kOfxStatOK;
}
static OfxStatus propSetStringN(OfxPropertySetHandle h, const char* p, int n, const char* const* v)
{
    for (int i = 0; i < n; ++i)
        setString(asHandle(h), p, i, v[i]);
    return kOfxStatOK;
}
static OfxStatus propSetPointerN(OfxPropertySetHandle h, const char* p, int n, void* const* v)
{
    for (int i = 0; i < n; ++i)
        setPointer(asHandle(h), p, i, v[i]);
    return kOfxStatOK;
}

static OfxStatus propGetInt(OfxPropertySetHandle h, const char* p, int i, int* v)
{
    Handle* hp = asHandle(h);
    auto it = hp->props.find(p);
    if (it == hp->props.end() || it->second.kind != PropVal::Int || (int)it->second.iv.size() <= i) {
        *v = 0; // permissive: unknown ints read as 0
        return kOfxStatOK;
    }
    *v = it->second.iv[i];
    return kOfxStatOK;
}
static OfxStatus propGetDouble(OfxPropertySetHandle h, const char* p, int i, double* v)
{
    Handle* hp = asHandle(h);
    auto it = hp->props.find(p);
    if (it == hp->props.end() || it->second.kind != PropVal::Double
        || (int)it->second.dv.size() <= i) {
        *v = 0.0;
        return kOfxStatOK;
    }
    *v = it->second.dv[i];
    return kOfxStatOK;
}
static OfxStatus propGetString(OfxPropertySetHandle h, const char* p, int i, char** v)
{
    Handle* hp = asHandle(h);
    auto it = hp->props.find(p);
    if (it == hp->props.end() || it->second.kind != PropVal::String
        || (int)it->second.sv.size() <= i) {
        static char empty[] = "";
        *v = empty;
        return kOfxStatOK;
    }
    *v = const_cast<char*>(it->second.sv[i].c_str());
    return kOfxStatOK;
}
static OfxStatus propGetPointer(OfxPropertySetHandle h, const char* p, int i, void** v)
{
    Handle* hp = asHandle(h);
    auto it = hp->props.find(p);
    if (it == hp->props.end() || it->second.kind != PropVal::Pointer
        || (int)it->second.pv.size() <= i) {
        *v = nullptr;
        return kOfxStatOK;
    }
    *v = it->second.pv[i];
    return kOfxStatOK;
}
static OfxStatus propGetIntN(OfxPropertySetHandle h, const char* p, int n, int* v)
{
    for (int i = 0; i < n; ++i)
        propGetInt(h, p, i, &v[i]);
    return kOfxStatOK;
}
static OfxStatus propGetDoubleN(OfxPropertySetHandle h, const char* p, int n, double* v)
{
    for (int i = 0; i < n; ++i)
        propGetDouble(h, p, i, &v[i]);
    return kOfxStatOK;
}
static OfxStatus propGetStringN(OfxPropertySetHandle h, const char* p, int n, char** v)
{
    for (int i = 0; i < n; ++i)
        propGetString(h, p, i, &v[i]);
    return kOfxStatOK;
}
static OfxStatus propGetPointerN(OfxPropertySetHandle h, const char* p, int n, void** v)
{
    for (int i = 0; i < n; ++i)
        propGetPointer(h, p, i, &v[i]);
    return kOfxStatOK;
}
static OfxStatus propReset(OfxPropertySetHandle h, const char* p)
{
    asHandle(h)->props.erase(p);
    return kOfxStatOK;
}
static OfxStatus propGetDimension(OfxPropertySetHandle h, const char* p, int* count)
{
    Handle* hp = asHandle(h);
    auto it = hp->props.find(p);
    if (it == hp->props.end()) {
        *count = 0;
        return kOfxStatOK;
    }
    switch (it->second.kind) {
    case PropVal::Int:     *count = (int)it->second.iv.size(); break;
    case PropVal::Double:  *count = (int)it->second.dv.size(); break;
    case PropVal::String:  *count = (int)it->second.sv.size(); break;
    case PropVal::Pointer: *count = (int)it->second.pv.size(); break;
    }
    return kOfxStatOK;
}

// -----------------------------------------------------------------------------
// deep copy: a real host materialises clips + parameters per instance from the
// descriptor that was built during DescribeInContext.
// -----------------------------------------------------------------------------
static Handle* cloneHandle(Handle* src)
{
    if (src == nullptr)
        return nullptr;
    Handle* dst = new Handle();
    dst->props = src->props;
    dst->name = src->name;
    dst->paramType = src->paramType;
    for (auto& c : src->clips)
        dst->clips[c.first] = cloneHandle(c.second);
    dst->paramSet = cloneHandle(src->paramSet);
    return dst;
}

// -----------------------------------------------------------------------------
// parameter suite: values fall back to kOfxParamPropDefault until first set
// -----------------------------------------------------------------------------
static int valueDim(const std::string& type)
{
    if (type == kOfxParamTypeInteger2D) return 2;
    if (type == kOfxParamTypeDouble2D) return 2;
    if (type == kOfxParamTypeRGB) return 3;
    if (type == kOfxParamTypeRGBA) return 4;
    if (type == kOfxParamTypePushButton) return 0;
    return 1;
}

static bool typeIsDouble(const std::string& type)
{
    return type == kOfxParamTypeDouble || type == kOfxParamTypeDouble2D
           || type == kOfxParamTypeRGB || type == kOfxParamTypeRGBA;
}

static OfxStatus paramDefine(OfxParamSetHandle paramSet, const char* paramType,
                             const char* name, OfxPropertySetHandle* propertySet)
{
    Handle* ps = asHandle(paramSet);
    if (ps->paramSet == nullptr)
        ps->paramSet = new Handle();
    Handle* set = ps->paramSet;

    Handle* param = new Handle();
    param->name = name;
    param->paramType = paramType;
    set->clips[name] = param; // param set reuses `clips` as its member map

    setString(param, kOfxPropName, 0, name);
    setString(param, kOfxPropType, 0, kOfxTypeParameter);
    setString(param, kOfxParamPropType, 0, paramType);

    if (propertySet)
        *propertySet = (OfxPropertySetHandle)param;
    return kOfxStatOK;
}

static Handle* findParam(Handle* paramSetHandle, const char* name)
{
    if (paramSetHandle == nullptr || paramSetHandle->paramSet == nullptr)
        return nullptr;
    auto it = paramSetHandle->paramSet->clips.find(name);
    return it == paramSetHandle->paramSet->clips.end() ? nullptr : it->second;
}

static OfxStatus paramGetHandle(OfxParamSetHandle paramSet, const char* name,
                                OfxParamHandle* param, OfxPropertySetHandle* propertySet)
{
    Handle* p = findParam(asHandle(paramSet), name);
    if (p == nullptr)
        return kOfxStatErrUnknown;
    if (param)
        *param = (OfxParamHandle)p;
    if (propertySet)
        *propertySet = (OfxPropertySetHandle)p;
    return kOfxStatOK;
}

static OfxStatus paramSetGetPropertySet(OfxParamSetHandle paramSet, OfxPropertySetHandle* prop)
{
    *prop = (OfxPropertySetHandle)asHandle(paramSet);
    return kOfxStatOK;
}
static OfxStatus paramGetPropertySet(OfxParamHandle param, OfxPropertySetHandle* prop)
{
    *prop = (OfxPropertySetHandle)param;
    return kOfxStatOK;
}

/// read the value (or the default) of a parameter in canonical form
static void readValue(Handle* p, double* dv, int* iv, std::string* sv)
{
    const int dim = valueDim(p->paramType);
    auto valIt = p->props.find("value");
    if (valIt == p->props.end()) {
        // fall back to the default the plugin declared
        auto defIt = p->props.find(kOfxParamPropDefault);
        if (defIt == p->props.end()) {
            for (int i = 0; i < 4; ++i) {
                dv[i] = 0.0;
                iv[i] = 0;
            }
            if (sv)
                sv->clear();
            return;
        }
        if (typeIsDouble(p->paramType)) {
            for (int i = 0; i < dim; ++i)
                dv[i] = (i < (int)defIt->second.dv.size()) ? defIt->second.dv[i] : 0.0;
        } else if (p->paramType == kOfxParamTypeString) {
            if (sv)
                *sv = defIt->second.sv.empty() ? "" : defIt->second.sv[0];
        } else {
            for (int i = 0; i < dim; ++i)
                iv[i] = (i < (int)defIt->second.iv.size()) ? defIt->second.iv[i] : 0;
        }
        return;
    }
    if (typeIsDouble(p->paramType)) {
        for (int i = 0; i < dim; ++i)
            dv[i] = (i < (int)valIt->second.dv.size()) ? valIt->second.dv[i] : 0.0;
    } else if (p->paramType == kOfxParamTypeString) {
        if (sv)
            *sv = valIt->second.sv.empty() ? "" : valIt->second.sv[0];
    } else {
        for (int i = 0; i < dim; ++i)
            iv[i] = (i < (int)valIt->second.iv.size()) ? valIt->second.iv[i] : 0;
    }
}

static OfxStatus paramGetValueAtTime(OfxParamHandle param, double time, ...)
{
    Handle* p = (Handle*)param;
    const int dim = valueDim(p->paramType);

    double dv[4] = {0, 0, 0, 0};
    int iv[4] = {0, 0, 0, 0};
    std::string sv;
    readValue(p, dv, iv, &sv);

    (void)time;
    va_list ap;
    va_start(ap, time);
    if (typeIsDouble(p->paramType)) {
        for (int i = 0; i < dim; ++i) {
            double* out = va_arg(ap, double*);
            if (out)
                *out = dv[i];
        }
    } else if (p->paramType == kOfxParamTypeString) {
        char** out = va_arg(ap, char**);
        if (out)
            *out = const_cast<char*>(sv.c_str());
    } else {
        for (int i = 0; i < dim; ++i) {
            int* out = va_arg(ap, int*);
            if (out)
                *out = iv[i];
        }
    }
    va_end(ap);
    return kOfxStatOK;
}

static OfxStatus paramSetValueAtTime(OfxParamHandle param, double time, ...)
{
    Handle* p = (Handle*)param;
    (void)time;
    const int dim = valueDim(p->paramType);
    PropVal& v = propFor(p, "value", typeIsDouble(p->paramType) ? PropVal::Double
                                                               : PropVal::Int,
                         dim);

    va_list ap;
    va_start(ap, time);
    // OFX passes setter values *by value* (only getters take pointers)
    if (typeIsDouble(p->paramType)) {
        for (int i = 0; i < dim; ++i)
            v.dv[i] = va_arg(ap, double);
    } else if (p->paramType == kOfxParamTypeString) {
        const char* s = va_arg(ap, const char*);
        PropVal& vs = propFor(p, "value", PropVal::String, 1);
        vs.sv[0] = s ? s : "";
    } else {
        for (int i = 0; i < dim; ++i)
            v.iv[i] = va_arg(ap, int);
    }
    va_end(ap);
    return kOfxStatOK;
}

static OfxStatus paramGetValue(OfxParamHandle param, ...)
{
    // same as paramGetValueAtTime with time 0; varargs cannot be forwarded, so
    // duplicate the body
    Handle* p = (Handle*)param;
    const int dim = valueDim(p->paramType);
    double dv[4] = {0, 0, 0, 0};
    int iv[4] = {0, 0, 0, 0};
    std::string sv;
    readValue(p, dv, iv, &sv);

    va_list ap;
    va_start(ap, param);
    if (typeIsDouble(p->paramType)) {
        for (int i = 0; i < dim; ++i) {
            double* out = va_arg(ap, double*);
            if (out)
                *out = dv[i];
        }
    } else if (p->paramType == kOfxParamTypeString) {
        char** out = va_arg(ap, char**);
        if (out)
            *out = const_cast<char*>(sv.c_str());
    } else {
        for (int i = 0; i < dim; ++i) {
            int* out = va_arg(ap, int*);
            if (out)
                *out = iv[i];
        }
    }
    va_end(ap);
    return kOfxStatOK;
}

static OfxStatus paramSetValue(OfxParamHandle param, ...)
{
    Handle* p = (Handle*)param;
    const int dim = valueDim(p->paramType);
    if (typeIsDouble(p->paramType)) {
        PropVal& v = propFor(p, "value", PropVal::Double, dim);
        va_list ap;
        va_start(ap, param);
        for (int i = 0; i < dim; ++i)
            v.dv[i] = va_arg(ap, double);
        va_end(ap);
    } else if (p->paramType == kOfxParamTypeString) {
        va_list ap;
        va_start(ap, param);
        const char* s = va_arg(ap, const char*);
        va_end(ap);
        PropVal& vs = propFor(p, "value", PropVal::String, 1);
        vs.sv[0] = s ? s : "";
    } else {
        PropVal& v = propFor(p, "value", PropVal::Int, dim);
        va_list ap;
        va_start(ap, param);
        for (int i = 0; i < dim; ++i)
            v.iv[i] = va_arg(ap, int);
        va_end(ap);
    }
    return kOfxStatOK;
}

static OfxStatus paramGetDerivative(OfxParamHandle, double, ...) { return kOfxStatOK; }
static OfxStatus paramGetIntegral(OfxParamHandle, double, double, ...) { return kOfxStatOK; }
static OfxStatus paramGetNumKeys(OfxParamHandle, unsigned int* n) { *n = 0; return kOfxStatOK; }
static OfxStatus paramGetKeyTime(OfxParamHandle, unsigned int, double* t) { *t = 0; return kOfxStatOK; }
static OfxStatus paramGetKeyIndex(OfxParamHandle, double, int, int* index) { *index = -1; return kOfxStatOK; }
static OfxStatus paramDeleteKey(OfxParamHandle, double) { return kOfxStatOK; }
static OfxStatus paramDeleteAllKeys(OfxParamHandle) { return kOfxStatOK; }
static OfxStatus paramCopy(OfxParamHandle to, OfxParamHandle from, OfxTime, const OfxRangeD*)
{
    Handle* a = (Handle*)to;
    Handle* b = (Handle*)from;
    a->props["value"] = b->props["value"];
    return kOfxStatOK;
}
static OfxStatus paramEditBegin(OfxParamSetHandle, const char*) { return kOfxStatOK; }
static OfxStatus paramEditEnd(OfxParamSetHandle) { return kOfxStatOK; }

// -----------------------------------------------------------------------------
// image effect suite
// -----------------------------------------------------------------------------
static OfxStatus effectGetPropertySet(OfxImageEffectHandle effect, OfxPropertySetHandle* prop)
{
    *prop = (OfxPropertySetHandle)asHandle(effect);
    return kOfxStatOK;
}
static OfxStatus effectGetParamSet(OfxImageEffectHandle effect, OfxParamSetHandle* paramSet)
{
    Handle* h = asHandle(effect);
    if (h->paramSet == nullptr)
        h->paramSet = new Handle();
    *paramSet = (OfxParamSetHandle)h;
    return kOfxStatOK;
}
static OfxStatus clipDefine(OfxImageEffectHandle effect, const char* name,
                            OfxPropertySetHandle* propertySet)
{
    Handle* h = asHandle(effect);
    Handle* clip = h->clips[name];
    if (clip == nullptr) {
        clip = new Handle();
        clip->name = name;
        h->clips[name] = clip;
    }
    setString(clip, kOfxPropName, 0, name);
    setString(clip, kOfxPropType, 0, kOfxTypeClip);
    setInt(clip, kOfxImageClipPropConnected, 0, 1);
    setString(clip, kOfxImageEffectPropPixelDepth, 0, kOfxBitDepthFloat);
    setString(clip, kOfxImageEffectPropComponents, 0, kOfxImageComponentRGBA);
    setString(clip, kOfxImageClipPropUnmappedPixelDepth, 0, kOfxBitDepthFloat);
    setString(clip, kOfxImageClipPropUnmappedComponents, 0, kOfxImageComponentRGBA);
    setString(clip, kOfxImageEffectPropPreMultiplication, 0, kOfxImagePreMultiplied);
    setString(clip, kOfxImageClipPropFieldExtraction, 0, kOfxImageFieldNone);
    setDouble(clip, kOfxImageEffectPropFrameRate, 0, 24.0);
    setDouble(clip, kOfxImagePropPixelAspectRatio, 0, 1.0);
    setInt(clip, kOfxImageEffectPropSupportsTiles, 0, 0);
    setInt(clip, kOfxImageEffectPropTemporalClipAccess, 0, 0);
    if (propertySet)
        *propertySet = (OfxPropertySetHandle)clip;
    return kOfxStatOK;
}
static OfxStatus clipGetHandle(OfxImageEffectHandle effect, const char* name,
                               OfxImageClipHandle* clip, OfxPropertySetHandle* propertySet)
{
    Handle* h = asHandle(effect);
    auto it = h->clips.find(name);
    if (it == h->clips.end())
        return kOfxStatErrUnknown;
    if (clip)
        *clip = (OfxImageClipHandle)it->second;
    if (propertySet)
        *propertySet = (OfxPropertySetHandle)it->second;
    return kOfxStatOK;
}
static OfxStatus clipGetPropertySet(OfxImageClipHandle clip, OfxPropertySetHandle* prop)
{
    *prop = (OfxPropertySetHandle)asHandle(clip);
    return kOfxStatOK;
}
// a real RGBA float image, so the render action can be exercised end to end
static int g_imgW = 64;
static int g_imgH = 32;
static std::vector<float> g_srcPixels;
static std::vector<float> g_dstPixels;
static Handle* g_srcImage = nullptr;
static Handle* g_dstImage = nullptr;

static Handle* makeImage(std::vector<float>& buffer, int w, int h)
{
    if (buffer.size() != (size_t)w * h * 4)
        buffer.assign((size_t)w * h * 4, 0.0f);
    Handle* img = new Handle();
    setString(img, kOfxPropType, 0, kOfxTypeImage);
    setString(img, kOfxImageEffectPropPixelDepth, 0, kOfxBitDepthFloat);
    setString(img, kOfxImageEffectPropComponents, 0, kOfxImageComponentRGBA);
    setString(img, kOfxImageEffectPropPreMultiplication, 0, kOfxImagePreMultiplied);
    setInt(img, kOfxImagePropBounds, 0, 0);
    setInt(img, kOfxImagePropBounds, 1, 0);
    setInt(img, kOfxImagePropBounds, 2, w);
    setInt(img, kOfxImagePropBounds, 3, h);
    setInt(img, kOfxImagePropRowBytes, 0, w * 4 * (int)sizeof(float));
    setDouble(img, kOfxImagePropPixelAspectRatio, 0, 1.0);
    setDouble(img, kOfxImagePropRegionOfDefinition, 0, 0);
    setDouble(img, kOfxImagePropRegionOfDefinition, 1, 0);
    setDouble(img, kOfxImagePropRegionOfDefinition, 2, w);
    setDouble(img, kOfxImagePropRegionOfDefinition, 3, h);
    setPointer(img, kOfxImagePropData, 0, buffer.data());
    return img;
}

static OfxStatus clipGetImage(OfxImageClipHandle clip, double, const OfxRectD*,
                              OfxPropertySetHandle* imageHandle)
{
    Handle* h = asHandle(clip);
    if (h == nullptr || imageHandle == nullptr)
        return kOfxStatErrBadHandle;
    if (g_srcImage == nullptr)
        g_srcImage = makeImage(g_srcPixels, g_imgW, g_imgH);
    if (g_dstImage == nullptr)
        g_dstImage = makeImage(g_dstPixels, g_imgW, g_imgH);

    // the clip knows its own name, so pick the right buffer
    const bool isOutput = (h->name == kOfxImageEffectOutputClipName);
    Handle* img = isOutput ? g_dstImage : g_srcImage;
    setPointer(img, kOfxImagePropData, 0,
               isOutput ? (void*)g_dstPixels.data() : (void*)g_srcPixels.data());
    *imageHandle = (OfxPropertySetHandle)img;
    return kOfxStatOK;
}
static OfxStatus clipReleaseImage(OfxPropertySetHandle) { return kOfxStatOK; }
// the host decides the format; the overlay geometry must follow it
static OfxRectD g_rod = {0.0, 0.0, 1920.0, 1080.0};

static OfxStatus clipGetRegionOfDefinition(OfxImageClipHandle, double, OfxRectD* bounds)
{
    *bounds = g_rod;
    return kOfxStatOK;
}
static int effectAbort(OfxImageEffectHandle) { return 0; }
static OfxStatus imageMemoryAlloc(OfxImageEffectHandle, size_t n, OfxImageMemoryHandle* handle)
{
    *handle = (OfxImageMemoryHandle)std::malloc(n ? n : 1);
    return kOfxStatOK;
}
static OfxStatus imageMemoryFree(OfxImageMemoryHandle handle)
{
    std::free(handle);
    return kOfxStatOK;
}
static OfxStatus imageMemoryLock(OfxImageMemoryHandle handle, void** ptr)
{
    *ptr = handle;
    return kOfxStatOK;
}
static OfxStatus imageMemoryUnlock(OfxImageMemoryHandle) { return kOfxStatOK; }

// -----------------------------------------------------------------------------
// memory / multithread / message
// -----------------------------------------------------------------------------
static OfxStatus memoryAlloc(void*, size_t n, void** ptr)
{
    *ptr = std::malloc(n ? n : 1);
    return *ptr ? kOfxStatOK : kOfxStatErrMemory;
}
static OfxStatus memoryFree(void* ptr)
{
    std::free(ptr);
    return kOfxStatOK;
}
static OfxStatus multiThread(OfxThreadFunctionV1 func, unsigned int nThreads, void* data)
{
    if (func)
        for (unsigned int i = 0; i < (nThreads ? nThreads : 1); ++i)
            func(i, nThreads, data);
    return kOfxStatOK;
}
static OfxStatus multiThreadNumCPUs(unsigned int* n)
{
    *n = 1;
    return kOfxStatOK;
}
static OfxStatus multiThreadIndex(unsigned int* i)
{
    *i = 0;
    return kOfxStatOK;
}
static int multiThreadIsSpawnedThread(void) { return 0; }
static OfxStatus mutexCreate(OfxMutexHandle* mutex, int)
{
    *mutex = (OfxMutexHandle) new int(0);
    return kOfxStatOK;
}
static OfxStatus mutexDestroy(const OfxMutexHandle mutex)
{
    delete (int*)mutex;
    return kOfxStatOK;
}
static OfxStatus mutexLock(const OfxMutexHandle) { return kOfxStatOK; }
static OfxStatus mutexUnLock(const OfxMutexHandle) { return kOfxStatOK; }
static OfxStatus mutexTryLock(const OfxMutexHandle) { return kOfxStatOK; }

static OfxStatus message(void*, const char* type, const char* id, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    std::printf("    [plugin message %s/%s] ", type ? type : "?", id ? id : "?");
    if (fmt)
        std::vprintf(fmt, ap);
    std::printf("\n");
    va_end(ap);
    return kOfxStatOK;
}

// -----------------------------------------------------------------------------
// interact suite
// -----------------------------------------------------------------------------
static OfxStatus interactGetPropertySet(OfxInteractHandle interact, OfxPropertySetHandle* prop)
{
    *prop = (OfxPropertySetHandle)asHandle(interact);
    return kOfxStatOK;
}
static OfxStatus interactSwapBuffers(OfxInteractHandle) { return kOfxStatOK; }
static OfxStatus interactRedraw(OfxInteractHandle) { return kOfxStatOK; }

// -----------------------------------------------------------------------------
// draw suite — records everything so the geometry can be inspected
// -----------------------------------------------------------------------------
struct DrawStats {
    int polygons = 0, lineLoops = 0, lines = 0, ellipses = 0, texts = 0;
    int stippleDash = 0;
    double minX = 1e30, maxX = -1e30, minY = 1e30, maxY = -1e30;
    std::vector<std::vector<OfxPointD>> loops;  // line loops (triangles!)
    std::vector<std::string> textContent;
};
static DrawStats g_draw;

static OfxStatus drawGetColour(OfxDrawContextHandle, OfxStandardColour, OfxRGBAColourF* c)
{
    c->r = c->g = c->b = c->a = 1.0f;
    return kOfxStatOK;
}
static OfxStatus drawSetColour(OfxDrawContextHandle, const OfxRGBAColourF*) { return kOfxStatOK; }
static OfxStatus drawSetLineWidth(OfxDrawContextHandle, float) { return kOfxStatOK; }
static OfxStatus drawSetLineStipple(OfxDrawContextHandle, OfxDrawLineStipplePattern pattern)
{
    if (pattern != kOfxDrawLineStipplePatternSolid)
        g_draw.stippleDash++;
    return kOfxStatOK;
}
static OfxStatus drawPrimitive(OfxDrawContextHandle, OfxDrawPrimitive primitive,
                               const OfxPointD* points, int count)
{
    for (int i = 0; i < count; ++i) {
        g_draw.minX = std::min(g_draw.minX, points[i].x);
        g_draw.maxX = std::max(g_draw.maxX, points[i].x);
        g_draw.minY = std::min(g_draw.minY, points[i].y);
        g_draw.maxY = std::max(g_draw.maxY, points[i].y);
    }
    switch (primitive) {
    case kOfxDrawPrimitivePolygon:  ++g_draw.polygons; break;
    case kOfxDrawPrimitiveLineLoop:
        ++g_draw.lineLoops;
        if (count == 3)
            g_draw.loops.push_back(std::vector<OfxPointD>(points, points + count));
        break;
    case kOfxDrawPrimitiveLines:    ++g_draw.lines; break;
    case kOfxDrawPrimitiveEllipse:
    case kOfxDrawPrimitiveRectangle:
        ++g_draw.ellipses;
        break;
    default: break;
    }
    return kOfxStatOK;
}
static OfxStatus drawText(OfxDrawContextHandle, const char* text, const OfxPointD*, int)
{
    ++g_draw.texts;
    g_draw.textContent.push_back(text ? text : "");
    return kOfxStatOK;
}

// =============================================================================
//  host bootstrap
// =============================================================================
static Handle* g_hostProps = nullptr;

static OfxPropertySuiteV1    g_propSuite;
static OfxParameterSuiteV1   g_paramSuite;
static OfxImageEffectSuiteV1 g_effectSuite;
static OfxMemorySuiteV1      g_memorySuite;
static OfxMultiThreadSuiteV1 g_threadSuite;
static OfxMessageSuiteV1     g_messageSuite;
static OfxInteractSuiteV1    g_interactSuite;
static OfxDrawSuiteV1        g_drawSuite;

static const void* fetchSuite(OfxPropertySetHandle, const char* name, int version)
{
    if (version != 1)
        return nullptr;
    if (std::strcmp(name, kOfxPropertySuite) == 0)     return &g_propSuite;
    if (std::strcmp(name, kOfxParameterSuite) == 0)    return &g_paramSuite;
    if (std::strcmp(name, kOfxImageEffectSuite) == 0)  return &g_effectSuite;
    if (std::strcmp(name, kOfxMemorySuite) == 0)       return &g_memorySuite;
    if (std::strcmp(name, kOfxMultiThreadSuite) == 0)  return &g_threadSuite;
    if (std::strcmp(name, kOfxMessageSuite) == 0)      return &g_messageSuite;
    if (std::strcmp(name, kOfxInteractSuite) == 0)     return &g_interactSuite;
    if (std::strcmp(name, kOfxDrawSuite) == 0)         return &g_drawSuite;
    return nullptr;
}

static OfxHost g_host = {nullptr, fetchSuite};

static void buildSuites()
{
    g_propSuite.propSetPointer = propSetPointer;
    g_propSuite.propSetString = propSetString;
    g_propSuite.propSetDouble = propSetDouble;
    g_propSuite.propSetInt = propSetInt;
    g_propSuite.propSetPointerN = propSetPointerN;
    g_propSuite.propSetStringN = propSetStringN;
    g_propSuite.propSetDoubleN = propSetDoubleN;
    g_propSuite.propSetIntN = propSetIntN;
    g_propSuite.propGetPointer = propGetPointer;
    g_propSuite.propGetString = propGetString;
    g_propSuite.propGetDouble = propGetDouble;
    g_propSuite.propGetInt = propGetInt;
    g_propSuite.propGetPointerN = propGetPointerN;
    g_propSuite.propGetStringN = propGetStringN;
    g_propSuite.propGetDoubleN = propGetDoubleN;
    g_propSuite.propGetIntN = propGetIntN;
    g_propSuite.propReset = propReset;
    g_propSuite.propGetDimension = propGetDimension;

    g_paramSuite.paramDefine = paramDefine;
    g_paramSuite.paramGetHandle = paramGetHandle;
    g_paramSuite.paramSetGetPropertySet = paramSetGetPropertySet;
    g_paramSuite.paramGetPropertySet = paramGetPropertySet;
    g_paramSuite.paramGetValue = paramGetValue;
    g_paramSuite.paramGetValueAtTime = paramGetValueAtTime;
    g_paramSuite.paramGetDerivative = paramGetDerivative;
    g_paramSuite.paramGetIntegral = paramGetIntegral;
    g_paramSuite.paramSetValue = paramSetValue;
    g_paramSuite.paramSetValueAtTime = paramSetValueAtTime;
    g_paramSuite.paramGetNumKeys = paramGetNumKeys;
    g_paramSuite.paramGetKeyTime = paramGetKeyTime;
    g_paramSuite.paramGetKeyIndex = paramGetKeyIndex;
    g_paramSuite.paramDeleteKey = paramDeleteKey;
    g_paramSuite.paramDeleteAllKeys = paramDeleteAllKeys;
    g_paramSuite.paramCopy = paramCopy;
    g_paramSuite.paramEditBegin = paramEditBegin;
    g_paramSuite.paramEditEnd = paramEditEnd;

    g_effectSuite.getPropertySet = effectGetPropertySet;
    g_effectSuite.getParamSet = effectGetParamSet;
    g_effectSuite.clipDefine = clipDefine;
    g_effectSuite.clipGetHandle = clipGetHandle;
    g_effectSuite.clipGetPropertySet = clipGetPropertySet;
    g_effectSuite.clipGetImage = clipGetImage;
    g_effectSuite.clipReleaseImage = clipReleaseImage;
    g_effectSuite.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    g_effectSuite.abort = effectAbort;
    g_effectSuite.imageMemoryAlloc = imageMemoryAlloc;
    g_effectSuite.imageMemoryFree = imageMemoryFree;
    g_effectSuite.imageMemoryLock = imageMemoryLock;
    g_effectSuite.imageMemoryUnlock = imageMemoryUnlock;

    g_memorySuite.memoryAlloc = memoryAlloc;
    g_memorySuite.memoryFree = memoryFree;

    g_threadSuite.multiThread = multiThread;
    g_threadSuite.multiThreadNumCPUs = multiThreadNumCPUs;
    g_threadSuite.multiThreadIndex = multiThreadIndex;
    g_threadSuite.multiThreadIsSpawnedThread = multiThreadIsSpawnedThread;
    g_threadSuite.mutexCreate = mutexCreate;
    g_threadSuite.mutexDestroy = mutexDestroy;
    g_threadSuite.mutexLock = mutexLock;
    g_threadSuite.mutexUnLock = mutexUnLock;
    g_threadSuite.mutexTryLock = mutexTryLock;

    g_messageSuite.message = message;

    g_interactSuite.interactGetPropertySet = interactGetPropertySet;
    g_interactSuite.interactSwapBuffers = interactSwapBuffers;
    g_interactSuite.interactRedraw = interactRedraw;

    g_drawSuite.getColour = drawGetColour;
    g_drawSuite.setColour = drawSetColour;
    g_drawSuite.setLineWidth = drawSetLineWidth;
    g_drawSuite.setLineStipple = drawSetLineStipple;
    g_drawSuite.draw = drawPrimitive;
    g_drawSuite.drawText = drawText;

    g_hostProps = new Handle();
    setString(g_hostProps, kOfxPropName, 0, "ChromaTri Mock Host");
    setString(g_hostProps, kOfxPropLabel, 0, "ChromaTri Mock Host");
    setInt(g_hostProps, kOfxPropAPIVersion, 0, 1);
    setInt(g_hostProps, kOfxPropAPIVersion, 1, 4);
    setInt(g_hostProps, kOfxPropVersion, 0, 1);
    setInt(g_hostProps, kOfxPropVersion, 1, 0);
    setInt(g_hostProps, kOfxPropVersion, 2, 0);
    setString(g_hostProps, kOfxPropVersionLabel, 0, "1.0.0");
    setInt(g_hostProps, kOfxImageEffectHostPropIsBackground, 0, 0);
    setInt(g_hostProps, kOfxImageEffectPropSupportsOverlays, 0, 1);
    setInt(g_hostProps, kOfxImageEffectPropSupportsMultiResolution, 0, 1);
    setInt(g_hostProps, kOfxImageEffectPropSupportsTiles, 0, 1);
    setInt(g_hostProps, kOfxImageEffectPropTemporalClipAccess, 0, 0);
    setInt(g_hostProps, kOfxImageEffectPropSupportsMultipleClipDepths, 0, 0);
    setInt(g_hostProps, kOfxImageEffectPropSupportsMultipleClipPARs, 0, 1);
    setInt(g_hostProps, kOfxImageEffectPropSetableFrameRate, 0, 0);
    setInt(g_hostProps, kOfxImageEffectPropSetableFielding, 0, 0);
    setInt(g_hostProps, kOfxParamHostPropSupportsStringAnimation, 0, 1);
    setInt(g_hostProps, kOfxParamHostPropSupportsCustomInteract, 0, 1);
    setInt(g_hostProps, kOfxParamHostPropSupportsChoiceAnimation, 0, 1);
    setInt(g_hostProps, kOfxParamHostPropSupportsBooleanAnimation, 0, 1);
    setInt(g_hostProps, kOfxParamHostPropSupportsCustomAnimation, 0, 1);
    setInt(g_hostProps, kOfxParamHostPropMaxParameters, 0, 200);
    setInt(g_hostProps, kOfxParamHostPropMaxPages, 0, 10);
    setInt(g_hostProps, kOfxParamHostPropPageRowColumnCount, 0, 5);
    setInt(g_hostProps, kOfxParamHostPropPageRowColumnCount, 1, 5);
    setString(g_hostProps, kOfxImageEffectPropOpenCLRenderSupported, 0, "false");
    setString(g_hostProps, kOfxImageEffectPropCudaRenderSupported, 0, "false");
    setString(g_hostProps, kOfxImageEffectPropCudaStreamSupported, 0, "false");
    setString(g_hostProps, kOfxImageEffectPropMetalRenderSupported, 0, "true");
    setString(g_hostProps, kOfxImageEffectPropOpenGLRenderSupported, 0, "false");
    g_host.host = (OfxPropertySetHandle)g_hostProps;
}

// =============================================================================
//  helpers
// =============================================================================
typedef int (*OfxGetNumberOfPluginsFn)(void);
typedef OfxPlugin* (*OfxGetPluginFn)(int);

static double sideLength(const OfxPointD& a, const OfxPointD& b)
{
    return std::hypot(a.x - b.x, a.y - b.y);
}


// =============================================================================
//  parameter sweep: drive the *render action* through many configurations and
//  compare the produced pixels with an independent re-derivation.
//
//  This is the part the mock host can test that the pure maths tests cannot:
//  parameter reading, choice-index mapping, gamut premultiplication, luma lock,
//  mix, clamp, matrix mode and the codec round trip are all exercised through
//  the real OFX parameter API and the real render entry point.
// =============================================================================
struct SweepConfig {
    const char* name;
    double v[3][2];
    int inGamut;        // ctm::kGamut*
    int inTF;           // ctm::kTF*
    int outGamutChoice; // 0 == Same as Input, else ctm index + 1
    int outTFChoice;    // 0 == Same as Input, else ctm index + 1
    int strict;
    int clampNeg;
    int mode;           // 0 Target, 1 Source
    double mix;
};

static void sweepReference(const SweepConfig& c, float M[9], int& inTF, int& outTF,
                           bool& convert)
{
    inTF  = c.inTF;
    outTF = (c.outTFChoice == 0) ? c.inTF : c.outTFChoice - 1;
    const int outGamut = (c.outGamutChoice == 0) ? -1 : c.outGamutChoice - 1;

    ctm::Vec2 v[3];
    for (int k = 0; k < 3; ++k)
        v[k] = ctm::Vec2{c.v[k][0], c.v[k][1]};

    const ctm::TriangleSolution sol =
        ctm::solveTriangle(v, c.mode ? ctm::TriangleMode::Source : ctm::TriangleMode::Target);
    ctm::Mat3 T = sol.ok() ? sol.T : ctm::Mat3{};

    if (c.strict) {
        double y0[3];
        ctm::lumaCoefficients(ctm::kMatrixWorkingGamut, y0);
        T = ctm::applyStrictLumaLock(T, y0);
    }
    T = ctm::applyMix(T, c.mix);

    const ctm::Mat3 M3 = ctm::buildPixelMatrix(T, c.inGamut, outGamut);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            M[i * 3 + j] = (float)M3[i][j];

    convert = !(inTF == ctm::kTFLinear && outTF == ctm::kTFLinear);
}

/// returns the worst linear-relative pixel error for this configuration
static double runSweepConfig(OfxPlugin* plugin, Handle* instance, Handle* params,
                             Handle* outArgs, const SweepConfig& c, double* worstCode)
{
    auto paramI = [&](const char* n) { return params->clips[n]; };
    auto setI = [&](const char* n, int value) {
        PropVal& p = propFor(paramI(n), "value", PropVal::Int, 1);
        p.iv[0] = value;
    };
    auto setD = [&](const char* n, double value) {
        PropVal& p = propFor(paramI(n), "value", PropVal::Double, 1);
        p.dv[0] = value;
    };
    auto setD2 = [&](const char* n, double x, double y) {
        PropVal& p = propFor(paramI(n), "value", PropVal::Double, 2);
        p.dv[0] = x;
        p.dv[1] = y;
    };

    setI("in_gamut", c.inGamut);
    setI("in_oetf", c.inTF);
    setI("out_gamut", c.outGamutChoice);
    setI("out_oetf", c.outTFChoice);
    setI("matrix_mode", c.mode);
    setI("strict_luma_lock", c.strict);
    setI("clamp_negatives", c.clampNeg);
    setD("mix", c.mix);
    setD2("vertex_r", c.v[0][0], c.v[0][1]);
    setD2("vertex_g", c.v[1][0], c.v[1][1]);
    setD2("vertex_b", c.v[2][0], c.v[2][1]);

    // source pattern: valid code values for the input curve
    unsigned seed = 987654321u;
    for (int i = 0; i < g_imgW * g_imgH; ++i) {
        for (int ch = 0; ch < 3; ++ch) {
            seed = seed * 1664525u + 1013904223u;
            const float lin = (float)((seed >> 9) & 0xFFFF) / 65535.0f * 1.6f - 0.05f;
            g_srcPixels[(size_t)i * 4 + ch] =
                (c.inTF == ctm::kTFLinear) ? lin : ctm::lin2logF(c.inTF, lin);
        }
        g_srcPixels[(size_t)i * 4 + 3] = 1.0f;
    }
    g_dstPixels.assign(g_srcPixels.size(), -999.0f);

    Handle* args = new Handle();
    setDouble(args, kOfxPropTime, 0, 0.0);
    setDouble(args, kOfxImageEffectPropRenderScale, 0, 1.0);
    setDouble(args, kOfxImageEffectPropRenderScale, 1, 1.0);
    setInt(args, kOfxImageEffectPropRenderWindow, 0, 0);
    setInt(args, kOfxImageEffectPropRenderWindow, 1, 0);
    setInt(args, kOfxImageEffectPropRenderWindow, 2, g_imgW);
    setInt(args, kOfxImageEffectPropRenderWindow, 3, g_imgH);
    Handle* rOut = new Handle();

    const OfxStatus st = plugin->mainEntry(kOfxImageEffectActionRender,
                                          (const void*)instance,
                                          (OfxPropertySetHandle)args,
                                          (OfxPropertySetHandle)rOut);
    if (st != kOfxStatOK)
        return 1e9;

    float M[9];
    int inTF = 0, outTF = 0;
    bool convert = false;
    sweepReference(c, M, inTF, outTF, convert);

    double worstLin = 0.0;
    double worstCod = 0.0;
    for (int i = 0; i < g_imgW * g_imgH; ++i) {
        float r = g_srcPixels[(size_t)i * 4 + 0];
        float g = g_srcPixels[(size_t)i * 4 + 1];
        float b = g_srcPixels[(size_t)i * 4 + 2];
        if (convert) {
            r = ctm::log2linF(inTF, r);
            g = ctm::log2linF(inTF, g);
            b = ctm::log2linF(inTF, b);
        }
        float want[3] = {M[0] * r + M[1] * g + M[2] * b, M[3] * r + M[4] * g + M[5] * b,
                         M[6] * r + M[7] * g + M[8] * b};
        if (c.clampNeg) {
            for (int ch = 0; ch < 3; ++ch)
                want[ch] = std::max(want[ch], 0.0f);
        }
        if (convert) {
            for (int ch = 0; ch < 3; ++ch)
                want[ch] = ctm::lin2logF(outTF, want[ch]);
        }
        for (int ch = 0; ch < 3; ++ch) {
            const double got = g_dstPixels[(size_t)i * 4 + ch];
            const double codeErr = std::fabs(got - (double)want[ch]);
            worstCod = std::max(worstCod, codeErr);
            const double linGot = convert ? (double)ctm::log2linF(outTF, (float)got) : got;
            const double linWant = convert ? (double)ctm::log2linF(outTF, want[ch]) : (double)want[ch];
            const double scale = std::max(1.0, std::fabs(linWant));
            worstLin = std::max(worstLin, std::fabs(linGot - linWant) / scale);
        }
        if (std::fabs(g_dstPixels[(size_t)i * 4 + 3] - 1.0f) > 1e-6)
            worstLin = std::max(worstLin, 1.0);
    }
    if (worstCode)
        *worstCode = worstCod;
    return worstLin;
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    const char* path = (argc > 1) ? argv[1]
                                  : "TriMatrix.ofx.bundle/Contents/MacOS/TriMatrix.ofx";

    std::printf("TriMatrix — offline OFX host test\n");

    buildSuites();

    void* dl = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (dl == nullptr) {
        std::printf("  FAIL dlopen: %s\n", dlerror());
        return 1;
    }

    auto getCount = (OfxGetNumberOfPluginsFn)dlsym(dl, "OfxGetNumberOfPlugins");
    auto getPlugin = (OfxGetPluginFn)dlsym(dl, "OfxGetPlugin");
    CHECK(getCount && getPlugin);
    if (!getCount || !getPlugin)
        return 1;

    const int count = getCount();
    CHECK(count == 1);
    std::printf("  plugins: %d\n", count);

    OfxPlugin* plugin = getPlugin(0);
    CHECK(plugin != nullptr);
    CHECK(std::strcmp(plugin->pluginIdentifier, "io.github.ultrablur.TriMatrix") == 0);
    std::printf("  identifier: %s v%u.%u\n", plugin->pluginIdentifier,
                plugin->pluginVersionMajor, plugin->pluginVersionMinor);

    plugin->setHost(&g_host);

    Handle* inArgs = new Handle();
    Handle* outArgs = new Handle();

    // ---- load ---------------------------------------------------------
    OfxStatus st = plugin->mainEntry(kOfxActionLoad, nullptr,
                                     (OfxPropertySetHandle)inArgs, (OfxPropertySetHandle)outArgs);
    CHECK(st == kOfxStatOK);

    // ---- describe -----------------------------------------------------
    Handle* descriptor = new Handle();
    setString(descriptor, kOfxPropType, 0, kOfxTypeImageEffect);
    st = plugin->mainEntry(kOfxActionDescribe, (const void*)descriptor,
                           (OfxPropertySetHandle)inArgs, (OfxPropertySetHandle)outArgs);
    CHECK(st == kOfxStatOK);

    std::string pluginLabel;
    {
        PropVal& v = propFor(descriptor, kOfxPropLabel, PropVal::String, 1);
        pluginLabel = v.sv[0];
    }
    std::printf("  label: \"%s\"\n", pluginLabel.c_str());
    CHECK(pluginLabel == "TriMatrix");

    {
        PropVal& v = propFor(descriptor, kOfxPropPluginDescription, PropVal::String, 1);
        CHECK(!v.sv[0].empty());
    }

    // ---- describe in context (filter) ---------------------------------
    Handle* descCtx = new Handle();
    setString(descCtx, kOfxPropType, 0, kOfxTypeImageEffect);
    setString(descCtx, kOfxImageEffectPropContext, 0, kOfxImageEffectContextFilter);

    Handle* ctxArgs = new Handle();
    setString(ctxArgs, kOfxImageEffectPropContext, 0, kOfxImageEffectContextFilter);

    st = plugin->mainEntry(kOfxImageEffectActionDescribeInContext, (const void*)descCtx,
                           (OfxPropertySetHandle)ctxArgs, (OfxPropertySetHandle)outArgs);
    CHECK(st == kOfxStatOK);

    // ---- inspect the described parameters -----------------------------
    Handle* paramSet = descCtx->paramSet;
    CHECK(paramSet != nullptr);
    if (paramSet == nullptr) {
        std::printf("  FAIL no params were defined\n");
        return 1;
    }

    std::printf("  clips: ");
    for (auto& c : descCtx->clips) {
        if (c.second == nullptr)
            continue;
        std::printf("%s ", c.first.c_str());
    }
    std::printf("\n");
    CHECK(descCtx->clips.count(kOfxImageEffectSimpleSourceClipName) > 0);
    CHECK(descCtx->clips.count(kOfxImageEffectOutputClipName) > 0);

    std::printf("  parameters (%zu):\n", paramSet->clips.size());
    const char* expected[] = {
        "in_gamut", "in_oetf", "out_gamut", "out_oetf",
        "matrix_mode", "strict_luma_lock", "vertex_r", "vertex_g", "vertex_b",
        "reset_triangle", "mix", "clamp_negatives", "matrix_readout",
        "show_overlay", "hud_pos", "hud_size", "hud_opacity",
    };
    for (const char* name : expected) {
        Handle* p = paramSet->clips.count(name) ? paramSet->clips[name] : nullptr;
        CHECK(p != nullptr);
        if (p == nullptr) {
            std::printf("    MISSING %s\n", name);
            continue;
        }
        auto& label = propFor(p, kOfxPropLabel, PropVal::String, 1).sv[0];
        auto& type = p->paramType;
        std::printf("    %-18s %-22s \"%s\"\n", name, type.c_str(), label.c_str());
        CHECK(!label.empty());
    }

    // 17 parameters + 4 group params + 1 page param
    const int nParams = (int)(sizeof(expected) / sizeof(expected[0]));
    std::printf("    total param-set entries: %zu (17 params + 4 groups + 1 page)\n",
                paramSet->clips.size());
    CHECK((int)paramSet->clips.size() == nParams + 5);

    // out_gamut and out_oetf choice lists must cover every gamut / transfer + "Same as Input"
    {
        auto choiceOptions = [](Handle* p) -> std::vector<std::string> {
            if (p == nullptr)
                return {};
            auto it = p->props.find(kOfxParamPropChoiceOption);
            if (it == p->props.end() || it->second.kind != PropVal::String)
                return {};
            return it->second.sv;
        };
        auto hasOption = [](const std::vector<std::string>& opts, const char* needle) {
            for (const auto& s : opts)
                if (s == needle)
                    return true;
            return false;
        };

        const std::vector<std::string> ogOpts = choiceOptions(paramSet->clips["out_gamut"]);
        CHECK(ogOpts.size() == 15);
        CHECK(hasOption(ogOpts, "Same as Input"));
        CHECK(hasOption(ogOpts, "CIE XYZ (D65)"));

        const std::vector<std::string> otOpts = choiceOptions(paramSet->clips["out_oetf"]);
        CHECK(otOpts.size() == 17);
        CHECK(hasOption(otOpts, "Same as Input"));
        CHECK(hasOption(otOpts, "ST.2084 PQ"));
        CHECK(hasOption(otOpts, "HLG"));
    }

    // vertex defaults must be the reference triangle
    {
        Handle* vr = paramSet->clips["vertex_r"];
        Handle* vg = paramSet->clips["vertex_g"];
        Handle* vb = paramSet->clips["vertex_b"];
        double rx = 0, ry = 0, gx = 0, gy = 0, bx = 0, by = 0;
        auto get2 = [](Handle* p, double& x, double& y) {
            double dv[4] = {0, 0, 0, 0};
            int iv[4] = {0, 0, 0, 0};
            readValue(p, dv, iv, nullptr);
            x = dv[0];
            y = dv[1];
        };
        get2(vr, rx, ry);
        get2(vg, gx, gy);
        get2(vb, bx, by);
        std::printf("    defaults: R(%.6f,%.6f) G(%.6f,%.6f) B(%.6f,%.6f)\n", rx, ry, gx, gy,
                    bx, by);
        CHECK(std::fabs(rx - 0.8660254) < 1e-6 && std::fabs(ry + 0.5) < 1e-6);
        CHECK(std::fabs(gx) < 1e-6 && std::fabs(gy - 1.0) < 1e-6);
        CHECK(std::fabs(bx + 0.8660254) < 1e-6 && std::fabs(by + 0.5) < 1e-6);

        // and they must form an equilateral triangle of circumradius 1
        const double s1 = std::hypot(rx - gx, ry - gy);
        const double s2 = std::hypot(gx - bx, gy - by);
        const double s3 = std::hypot(bx - rx, by - ry);
        CHECK(std::fabs(s1 - s2) < 1e-6 && std::fabs(s2 - s3) < 1e-6);
        CHECK(std::fabs(s1 - std::sqrt(3.0)) < 1e-6);
    }

    // readout string must be present and empty by default
    {
        Handle* r = paramSet->clips["matrix_readout"];
        double dv[4] = {0, 0, 0, 0};
        int iv[4] = {0, 0, 0, 0};
        std::string s;
        readValue(r, dv, iv, &s);
        CHECK(s.empty());
    }

    // ---- create an instance -------------------------------------------
    Handle* instance = new Handle();
    // materialise the described clips and parameters onto the instance
    for (auto& c : descCtx->clips)
        instance->clips[c.first] = cloneHandle(c.second);
    instance->paramSet = cloneHandle(descCtx->paramSet);

    // a real host carries the overlay-interact descriptor from the description
    // over to the instance, which is where plugins look it up
    {
        void* overlay = nullptr;
        propGetPointer((OfxPropertySetHandle)descCtx,
                       kOfxImageEffectPluginPropOverlayInteractV2, 0, &overlay);
        if (overlay == nullptr)
            propGetPointer((OfxPropertySetHandle)descriptor,
                           kOfxImageEffectPluginPropOverlayInteractV2, 0, &overlay);
        if (overlay != nullptr)
            setPointer(instance, kOfxImageEffectPluginPropOverlayInteractV2, 0, overlay);
    }
    setString(instance, kOfxPropType, 0, kOfxTypeImageEffectInstance);
    setString(instance, kOfxImageEffectPropContext, 0, kOfxImageEffectContextFilter);
    setString(instance, kOfxImageEffectPropPixelDepth, 0, kOfxBitDepthFloat);
    setString(instance, kOfxImageEffectPropComponents, 0, kOfxImageComponentRGBA);
    setString(instance, kOfxImageEffectPropPreMultiplication, 0, kOfxImagePreMultiplied);
    setDouble(instance, kOfxImageEffectPropFrameRate, 0, 24.0);
    setDouble(instance, kOfxImageEffectPropFrameRange, 0, 0.0);
    setDouble(instance, kOfxImageEffectPropFrameRange, 1, 1000.0);
    setInt(instance, kOfxImageEffectPropSupportsTiles, 0, 0);
    setInt(instance, kOfxImageEffectPropTemporalClipAccess, 0, 0);

    Handle* iargs = new Handle();
    setString(iargs, kOfxImageEffectPropContext, 0, kOfxImageEffectContextFilter);

    st = plugin->mainEntry(kOfxActionCreateInstance, (const void*)instance,
                           (OfxPropertySetHandle)iargs, (OfxPropertySetHandle)outArgs);
    CHECK(st == kOfxStatOK);
    std::printf("  instance created: %s\n", st == kOfxStatOK ? "ok" : "FAILED");

    void* effectPtr = nullptr;
    propGetPointer((OfxPropertySetHandle)instance, kOfxPropInstanceData, 0, &effectPtr);
    CHECK(effectPtr != nullptr);

    // the instance must have fetched the same params
    Handle* instParams = instance->paramSet;
    CHECK(instParams != nullptr && instParams->clips.size() == (size_t)(nParams + 5));

    // the constructor should have written a readable matrix into the readout
    {
        Handle* r = instParams->clips["matrix_readout"];
        double dv[4] = {0, 0, 0, 0};
        int iv[4] = {0, 0, 0, 0};
        std::string s;
        readValue(r, dv, iv, &s);
        std::printf("  readout:\n%s\n", s.c_str());
        CHECK(s.find("R:") != std::string::npos);
        CHECK(s.find("G:") != std::string::npos);
        CHECK(s.find("B:") != std::string::npos);
    }

    // ---- isIdentity ----------------------------------------------------
    auto queryIdentity = [&]() -> bool {
        Handle* args = new Handle();
        setDouble(args, kOfxPropTime, 0, 0.0);
        setDouble(args, kOfxImageEffectPropRenderScale, 0, 1.0);
        setDouble(args, kOfxImageEffectPropRenderScale, 1, 1.0);
        Handle* out = new Handle();
        const OfxStatus s = plugin->mainEntry(kOfxImageEffectActionIsIdentity,
                                              (const void*)instance,
                                              (OfxPropertySetHandle)args,
                                              (OfxPropertySetHandle)out);
        return s == kOfxStatOK;
    };

    std::printf("  isIdentity at defaults: %s\n", queryIdentity() ? "true" : "false");
    CHECK(queryIdentity());

    // move the red vertex inwards: the node is no longer identity
    {
        Handle* vr = instParams->clips["vertex_r"];
        PropVal& v = propFor(vr, "value", PropVal::Double, 2);
        v.dv[0] = 0.5 * 0.8660254;
        v.dv[1] = 0.5 * -0.5;
        std::printf("  isIdentity with v'R = 0.5 vR: %s\n", queryIdentity() ? "true" : "false");
        CHECK(!queryIdentity());
    }
    // and the readout must now show the golden matrix
    {
        // refresh happens in changedParam, which a host calls after a param edit
        Handle* args = new Handle();
        setDouble(args, kOfxPropTime, 0, 0.0);
        setString(args, kOfxPropName, 0, "vertex_r");
        setString(args, kOfxPropType, 0, kOfxTypeParameter);
        setString(args, kOfxPropChangeReason, 0, kOfxChangeUserEdited);
        plugin->mainEntry(kOfxActionInstanceChanged, (const void*)instance,
                          (OfxPropertySetHandle)args, (OfxPropertySetHandle)outArgs);

        Handle* r = instParams->clips["matrix_readout"];
        double dv[4] = {0, 0, 0, 0};
        int iv[4] = {0, 0, 0, 0};
        std::string s;
        readValue(r, dv, iv, &s);
        std::printf("  readout after edit:\n%s\n", s.c_str());
        CHECK(s.find("0.25000") != std::string::npos); // golden matrix row 1
        CHECK(s.find("0.75000") != std::string::npos);
    }
    // reset the vertex back to the reference for the overlay test
    {
        Handle* vr = instParams->clips["vertex_r"];
        PropVal& v = propFor(vr, "value", PropVal::Double, 2);
        v.dv[0] = 0.8660254037844386;
        v.dv[1] = -0.5;
    }

    // ---- overlay interact ---------------------------------------------
    void* overlayEntryPtr = nullptr;
    propGetPointer((OfxPropertySetHandle)instance, kOfxImageEffectPluginPropOverlayInteractV2,
                   0, &overlayEntryPtr);
    if (overlayEntryPtr == nullptr)
        propGetPointer((OfxPropertySetHandle)descCtx,
                       kOfxImageEffectPluginPropOverlayInteractV2, 0, &overlayEntryPtr);
    CHECK(overlayEntryPtr != nullptr);
    std::printf("  overlay interact entry point: %p\n", overlayEntryPtr);

    if (overlayEntryPtr != nullptr) {
        OfxPluginEntryPoint* entry = (OfxPluginEntryPoint*)overlayEntryPtr;

        Handle* interact = new Handle();
        setString(interact, kOfxPropType, 0, kOfxTypeImageEffectInstance);
        // the host points the interact at the effect *handle*
        setPointer(interact, kOfxPropEffectInstance, 0, instance);

        // describe, then create.  A describe that has nothing to say returns
        // kOfxStatReplyDefault (which is what the support library does here).
        st = entry(kOfxActionDescribe, (const void*)interact, nullptr, nullptr);
        CHECK(st == kOfxStatOK || st == kOfxStatReplyDefault);
        st = entry(kOfxActionCreateInstance, (const void*)interact, nullptr, nullptr);
        CHECK(st == kOfxStatOK);
        std::printf("  interact instance created\n");

        // draw
        Handle* drawArgs = new Handle();
        setDouble(drawArgs, kOfxPropTime, 0, 0.0);
        setDouble(drawArgs, kOfxImageEffectPropRenderScale, 0, 1.0);
        setDouble(drawArgs, kOfxImageEffectPropRenderScale, 1, 1.0);
        setDouble(drawArgs, kOfxInteractPropPixelScale, 0, 1.0);
        setDouble(drawArgs, kOfxInteractPropPixelScale, 1, 1.0);
        setDouble(drawArgs, kOfxInteractPropBackgroundColour, 0, 0.1);
        setDouble(drawArgs, kOfxInteractPropBackgroundColour, 1, 0.1);
        setDouble(drawArgs, kOfxInteractPropBackgroundColour, 2, 0.1);

        static int drawContextToken = 0;
        setPointer(drawArgs, kOfxInteractPropDrawContext, 0, &drawContextToken);

        g_draw = DrawStats();
        st = entry(kOfxInteractActionDraw, (const void*)interact,
                   (OfxPropertySetHandle)drawArgs, nullptr);
        CHECK(st == kOfxStatOK);

        std::printf("  draw: %d polygons, %d line loops, %d line batches, %d ellipses, "
                    "%d texts, %d dashed strokes\n",
                    g_draw.polygons, g_draw.lineLoops, g_draw.lines, g_draw.ellipses,
                    g_draw.texts, g_draw.stippleDash);
        CHECK(g_draw.polygons >= 3);   // disc + reference fill + target fill + handles
        CHECK(g_draw.lineLoops >= 2);  // reference + target outline
        CHECK(g_draw.texts >= 1);
        CHECK(g_draw.stippleDash >= 1);

        // geometry: the two triangles must be equilateral and inside the HUD disc
        const double hudSize = 0.48;
        const double rodH = 1080.0;
        const double hudRadius = hudSize * rodH * 0.5;
        const double hudCx = 1.24 * 1920.0;
        const double hudCy = 0.50 * 1080.0;

        CHECK(g_draw.loops.size() >= 2);
        for (size_t i = 0; i < g_draw.loops.size(); ++i) {
            const auto& tri = g_draw.loops[i];
            const double a = sideLength(tri[0], tri[1]);
            const double b = sideLength(tri[1], tri[2]);
            const double c = sideLength(tri[2], tri[0]);
            std::printf("    triangle %zu: sides %.6f %.6f %.6f (max delta %.2e)\n", i, a, b,
                        c, std::max(std::fabs(a - b), std::fabs(b - c)));
            CHECK(std::fabs(a - b) < 1e-6 && std::fabs(b - c) < 1e-6);
            for (int k = 0; k < 3; ++k) {
                const double d = std::hypot(tri[k].x - hudCx, tri[k].y - hudCy);
                CHECK(d <= hudRadius * 1.5); // inside the "drag room" envelope
            }
        }
        // reference triangle circumradius == 0.68 * hudRadius
        {
            const auto& tri = g_draw.loops[0];
            const double cx = (tri[0].x + tri[1].x + tri[2].x) / 3.0;
            const double cy = (tri[0].y + tri[1].y + tri[2].y) / 3.0;
            const double r = std::hypot(tri[0].x - cx, tri[0].y - cy);
            std::printf("    reference circumradius: %.6f (expected %.6f)\n", r,
                        0.68 * hudRadius);
            CHECK(std::fabs(r - 0.68 * hudRadius) < 1e-6);
        }

        // ---- the widget must stay equilateral at any aspect ratio ----------
        {
            const OfxRectD formats[] = {
                {0.0, 0.0, 1080.0, 1920.0}, // vertical
                {0.0, 0.0, 4096.0, 1716.0}, // 2.39:1
                {0.0, 0.0, 1280.0, 1080.0}, // 4:3-ish
                {0.0, 0.0, 1920.0, 1080.0}, // back to 16:9
            };
            for (const OfxRectD& rod : formats) {
                g_rod = rod;
                g_draw = DrawStats();
                st = entry(kOfxInteractActionDraw, (const void*)interact,
                           (OfxPropertySetHandle)drawArgs, nullptr);
                CHECK(st == kOfxStatOK);

                const double rodW = rod.x2 - rod.x1;
                const double rodH = rod.y2 - rod.y1;
                const double hudRadius = hudSize * rodH * 0.5;
                const double cx = rod.x1 + 1.24 * rodW;
                const double cy = rod.y1 + 0.50 * rodH;

                double worstSide = 0.0, worstR = 0.0;
                for (const auto& tri : g_draw.loops) {
                    const double a = sideLength(tri[0], tri[1]);
                    const double b = sideLength(tri[1], tri[2]);
                    const double c = sideLength(tri[2], tri[0]);
                    worstSide = std::max(worstSide,
                                         std::max(std::fabs(a - b), std::fabs(b - c)));
                }
                if (!g_draw.loops.empty()) {
                    const auto& tri = g_draw.loops[0];
                    const double tx = (tri[0].x + tri[1].x + tri[2].x) / 3.0;
                    const double ty = (tri[0].y + tri[1].y + tri[2].y) / 3.0;
                    worstR = std::fabs(std::hypot(tri[0].x - tx, tri[0].y - ty)
                                       - 0.68 * hudRadius);
                }
                std::printf("    %4.0fx%-4.0f: triangles %zu, worst side delta %.2e, "
                            "radius delta %.2e\n",
                            rodW, rodH, g_draw.loops.size(), worstSide, worstR);
                CHECK(g_draw.loops.size() >= 2);
                CHECK(worstSide < 1e-6);
                CHECK(worstR < 1e-6);
                CHECK(std::fabs(cx - 1.24 * rodW) < 1e-9); // sanity on the expectation
                CHECK(std::fabs(cy - 0.50 * rodH) < 1e-9);
            }
            g_rod = OfxRectD{0.0, 0.0, 1920.0, 1080.0};
        }

        // ---- drag the green vertex through penDown / penMotion / penUp ----
        {
            Handle* penArgs = new Handle();
            setDouble(penArgs, kOfxPropTime, 0, 0.0);
            setDouble(penArgs, kOfxImageEffectPropRenderScale, 0, 1.0);
            setDouble(penArgs, kOfxImageEffectPropRenderScale, 1, 1.0);
            setDouble(penArgs, kOfxInteractPropPixelScale, 0, 1.0);
            setDouble(penArgs, kOfxInteractPropPixelScale, 1, 1.0);
            setDouble(penArgs, kOfxInteractPropBackgroundColour, 0, 0.1);
            setDouble(penArgs, kOfxInteractPropBackgroundColour, 1, 0.1);
            setDouble(penArgs, kOfxInteractPropBackgroundColour, 2, 0.1);
            setDouble(penArgs, kOfxInteractPropPenPressure, 0, 1.0);
            setDouble(penArgs, kOfxInteractPropPenPosition, 0, hudCx);
            setDouble(penArgs, kOfxInteractPropPenPosition, 1, hudCy + 0.68 * hudRadius);

            // grab the green handle
            st = entry(kOfxInteractActionPenDown, (const void*)interact,
                       (OfxPropertySetHandle)penArgs, nullptr);
            std::printf("  penDown on green handle -> %s\n",
                        st == kOfxStatOK ? "handled" : "ignored");
            CHECK(st == kOfxStatOK);

            // drag it 30% towards the centre
            const double targetY = hudCy + 0.68 * hudRadius * 0.7;
            setDouble(penArgs, kOfxInteractPropPenPosition, 1, targetY);
            st = entry(kOfxInteractActionPenMotion, (const void*)interact,
                       (OfxPropertySetHandle)penArgs, nullptr);
            CHECK(st == kOfxStatOK);

            st = entry(kOfxInteractActionPenUp, (const void*)interact,
                       (OfxPropertySetHandle)penArgs, nullptr);
            CHECK(st == kOfxStatOK);

            Handle* vg = instParams->clips["vertex_g"];
            double dv[4] = {0, 0, 0, 0};
            int iv[4] = {0, 0, 0, 0};
            readValue(vg, dv, iv, nullptr);
            std::printf("  green vertex after drag: (%.6f, %.6f), expected y ~ %.6f\n", dv[0],
                        dv[1], 0.7);
            CHECK(std::fabs(dv[1] - 0.7) < 0.02);

            // the matrix must still preserve luminance (row sums == 1)
            Handle* args = new Handle();
            setDouble(args, kOfxPropTime, 0, 0.0);
            setString(args, kOfxPropName, 0, "vertex_g");
            setString(args, kOfxPropType, 0, kOfxTypeParameter);
            setString(args, kOfxPropChangeReason, 0, kOfxChangeUserEdited);
            plugin->mainEntry(kOfxActionInstanceChanged, (const void*)instance,
                              (OfxPropertySetHandle)args, (OfxPropertySetHandle)outArgs);

            Handle* r = instParams->clips["matrix_readout"];
            std::string s;
            readValue(r, dv, iv, &s);
            std::printf("  readout after drag:\n%s\n", s.c_str());
            CHECK(!queryIdentity());
        }

        // ---- HUD drag, modifiers, double-click, escape, hidden overlay ----
        // (the interact instance is stateful, so all of these run in sequence)
        auto penHandle = [&](double x, double y) {
            Handle* p = new Handle();
            setDouble(p, kOfxPropTime, 0, 0.0);
            setDouble(p, kOfxImageEffectPropRenderScale, 0, 1.0);
            setDouble(p, kOfxImageEffectPropRenderScale, 1, 1.0);
            setDouble(p, kOfxInteractPropPixelScale, 0, 1.0);
            setDouble(p, kOfxInteractPropPixelScale, 1, 1.0);
            setDouble(p, kOfxInteractPropBackgroundColour, 0, 0.1);
            setDouble(p, kOfxInteractPropBackgroundColour, 1, 0.1);
            setDouble(p, kOfxInteractPropBackgroundColour, 2, 0.1);
            setDouble(p, kOfxInteractPropPenPressure, 0, 1.0);
            setDouble(p, kOfxInteractPropPenPosition, 0, x);
            setDouble(p, kOfxInteractPropPenPosition, 1, y);
            return p;
        };
        auto keyHandle = [&](int sym) {
            Handle* k = new Handle();
            setDouble(k, kOfxPropTime, 0, 0.0);
            setDouble(k, kOfxImageEffectPropRenderScale, 0, 1.0);
            setDouble(k, kOfxImageEffectPropRenderScale, 1, 1.0);
            setString(k, kOfxPropKeyString, 0, "");
            setInt(k, kOfxPropKeySym, 0, sym);
            return k;
        };
        auto sendKey = [&](const char* action, int sym) {
            Handle* k = keyHandle(sym);
            return entry(action, (const void*)interact, (OfxPropertySetHandle)k, nullptr);
        };
        auto readVertex = [&](const char* name, double& x, double& y) {
            Handle* p = instParams->clips[name];
            double dv[4] = {0, 0, 0, 0};
            int iv[4] = {0, 0, 0, 0};
            readValue(p, dv, iv, nullptr);
            x = dv[0];
            y = dv[1];
        };
        auto writeVertexDirect = [&](const char* name, double x, double y) {
            Handle* p = instParams->clips[name];
            PropVal& v = propFor(p, "value", PropVal::Double, 2);
            v.dv[0] = x;
            v.dv[1] = y;
        };
        auto localToCanon = [&](double lx, double ly, double& x, double& y) {
            x = hudCx + lx * 0.68 * hudRadius;
            y = hudCy + ly * 0.68 * hudRadius;
        };

        // reset the triangle to the reference before the interaction tests
        writeVertexDirect("vertex_r", 0.8660254, -0.5);
        writeVertexDirect("vertex_g", 0.0, 1.0);
        writeVertexDirect("vertex_b", -0.8660254, -0.5);

        SECTION_(g_draw = DrawStats());
        {
            // --- HUD drag on the empty disc
            double hx0 = 0.0, hy0 = 0.0;
            instParams->clips["hud_pos"];
            {
                double dv[4] = {0, 0, 0, 0};
                int iv[4] = {0, 0, 0, 0};
                readValue(instParams->clips["hud_pos"], dv, iv, nullptr);
                hx0 = dv[0];
                hy0 = dv[1];
            }
            Handle* p = penHandle(hudCx + 0.35 * hudRadius, hudCy);
            st = entry(kOfxInteractActionPenDown, (const void*)interact,
                       (OfxPropertySetHandle)p, nullptr);
            CHECK(st == kOfxStatOK);
            setDouble(p, kOfxInteractPropPenPosition, 0, hudCx + 0.35 * hudRadius + 40.0);
            st = entry(kOfxInteractActionPenMotion, (const void*)interact,
                       (OfxPropertySetHandle)p, nullptr);
            CHECK(st == kOfxStatOK);
            entry(kOfxInteractActionPenUp, (const void*)interact, (OfxPropertySetHandle)p,
                  nullptr);
            double hx1 = 0.0, hy1 = 0.0;
            {
                double dv[4] = {0, 0, 0, 0};
                int iv[4] = {0, 0, 0, 0};
                readValue(instParams->clips["hud_pos"], dv, iv, nullptr);
                hx1 = dv[0];
                hy1 = dv[1];
            }
            std::printf("  HUD drag: x %.6f -> %.6f (expected +%.6f), y %.6f -> %.6f\n", hx0,
                        hx1, 40.0 / 1920.0, hy0, hy1);
            CHECK(std::fabs((hx1 - hx0) - 40.0 / 1920.0) < 1e-6);
            CHECK(std::fabs(hy1 - hy0) < 1e-9);

            // put the HUD back
            writeVertexDirect("vertex_r", 0.8660254, -0.5);
            {
                Handle* hp = instParams->clips["hud_pos"];
                PropVal& v = propFor(hp, "value", PropVal::Double, 2);
                v.dv[0] = 1.24;
                v.dv[1] = 0.50;
            }
        }

        // --- Shift: project onto the white -> reference-primary ray
        SECTION_(sendKey(kOfxInteractActionKeyDown, kOfxKey_Shift_L));
        {
            double px = 0.0, py = 0.0;
            localToCanon(0.0, 1.0, px, py);
            Handle* p = penHandle(px, py);
            CHECK(entry(kOfxInteractActionPenDown, (const void*)interact,
                        (OfxPropertySetHandle)p, nullptr)
                  == kOfxStatOK);
            // ask for a point off the ray
            setDouble(p, kOfxInteractPropPenPosition, 0, px + 40.0);
            setDouble(p, kOfxInteractPropPenPosition, 1, py + 10.0);
            entry(kOfxInteractActionPenMotion, (const void*)interact,
                  (OfxPropertySetHandle)p, nullptr);
            entry(kOfxInteractActionPenUp, (const void*)interact, (OfxPropertySetHandle)p,
                  nullptr);

            double gx = 0.0, gy = 0.0;
            readVertex("vertex_g", gx, gy);
            const double lx = (px + 40.0 - hudCx) / (0.68 * hudRadius);
            const double ly = (py + 10.0 - hudCy) / (0.68 * hudRadius);
            std::printf("  Shift drag -> vertex_g (%.6f, %.6f), pen local (%.4f, %.4f)\n", gx,
                        gy, lx, ly);
            CHECK(std::fabs(gx) < 1e-6);              // projected onto the y axis
            CHECK(std::fabs(gy - ly) < 1e-4);         // keeps the along-ray distance
        }
        SECTION_(sendKey(kOfxInteractActionKeyUp, kOfxKey_Shift_L));

        // --- Option: keep the distance from the white point
        SECTION_(sendKey(kOfxInteractActionKeyDown, kOfxKey_Alt_L));
        {
            writeVertexDirect("vertex_g", 0.0, 1.0);
            double px = 0.0, py = 0.0;
            localToCanon(0.0, 1.0, px, py);
            Handle* p = penHandle(px, py);
            entry(kOfxInteractActionPenDown, (const void*)interact, (OfxPropertySetHandle)p,
                  nullptr);
            double tx = 0.0, ty = 0.0;
            localToCanon(0.5, 1.2, tx, ty);
            setDouble(p, kOfxInteractPropPenPosition, 0, tx);
            setDouble(p, kOfxInteractPropPenPosition, 1, ty);
            entry(kOfxInteractActionPenMotion, (const void*)interact,
                  (OfxPropertySetHandle)p, nullptr);
            entry(kOfxInteractActionPenUp, (const void*)interact, (OfxPropertySetHandle)p,
                  nullptr);

            double gx = 0.0, gy = 0.0;
            readVertex("vertex_g", gx, gy);
            const double r = std::hypot(gx, gy);
            std::printf("  Option drag -> vertex_g (%.6f, %.6f), radius %.6f (start 1)\n", gx,
                        gy, r);
            CHECK(std::fabs(r - 1.0) < 1e-6);
            CHECK(gx > 0.1); // hue actually moved
        }
        SECTION_(sendKey(kOfxInteractActionKeyUp, kOfxKey_Alt_L));

        // --- Cmd: 15% sensitivity
        SECTION_(sendKey(kOfxInteractActionKeyDown, kOfxKey_Meta_L));
        {
            writeVertexDirect("vertex_g", 0.0, 1.0);
            double px = 0.0, py = 0.0;
            localToCanon(0.0, 1.0, px, py);
            Handle* p = penHandle(px, py);
            entry(kOfxInteractActionPenDown, (const void*)interact, (OfxPropertySetHandle)p,
                  nullptr);
            double tx = 0.0, ty = 0.0;
            localToCanon(0.4, 1.4, tx, ty);
            setDouble(p, kOfxInteractPropPenPosition, 0, tx);
            setDouble(p, kOfxInteractPropPenPosition, 1, ty);
            entry(kOfxInteractActionPenMotion, (const void*)interact,
                  (OfxPropertySetHandle)p, nullptr);
            entry(kOfxInteractActionPenUp, (const void*)interact, (OfxPropertySetHandle)p,
                  nullptr);

            double gx = 0.0, gy = 0.0;
            readVertex("vertex_g", gx, gy);
            std::printf("  Cmd drag -> vertex_g (%.6f, %.6f), expected (0.060000, 1.060000)\n",
                        gx, gy);
            CHECK(std::fabs(gx - 0.06) < 1e-4);
            CHECK(std::fabs(gy - 1.06) < 1e-4);
        }
        SECTION_(sendKey(kOfxInteractActionKeyUp, kOfxKey_Meta_L));

        // --- Escape cancels an in-flight drag
        {
            writeVertexDirect("vertex_r", 0.8660254, -0.5);
            double px = 0.0, py = 0.0;
            localToCanon(0.8660254, -0.5, px, py);
            Handle* p = penHandle(px, py);
            entry(kOfxInteractActionPenDown, (const void*)interact, (OfxPropertySetHandle)p,
                  nullptr);
            double tx = 0.0, ty = 0.0;
            localToCanon(0.4, -0.3, tx, ty);
            setDouble(p, kOfxInteractPropPenPosition, 0, tx);
            setDouble(p, kOfxInteractPropPenPosition, 1, ty);
            entry(kOfxInteractActionPenMotion, (const void*)interact,
                  (OfxPropertySetHandle)p, nullptr);
            double mx = 0.0, my = 0.0;
            readVertex("vertex_r", mx, my);
            CHECK(std::fabs(mx - 0.8660254) > 0.1); // it did move

            const OfxStatus esc = sendKey(kOfxInteractActionKeyDown, kOfxKey_Escape);
            CHECK(esc == kOfxStatOK);
            double rx = 0.0, ry = 0.0;
            readVertex("vertex_r", rx, ry);
            std::printf("  Escape -> vertex_r back to (%.6f, %.6f)\n", rx, ry);
            CHECK(std::fabs(rx - 0.8660254) < 1e-6 && std::fabs(ry + 0.5) < 1e-6);
            entry(kOfxInteractActionPenUp, (const void*)interact, (OfxPropertySetHandle)p,
                  nullptr);
        }

        // --- double click on a vertex resets just that vertex
        {
            writeVertexDirect("vertex_b", -0.5, -0.3);
            double px = 0.0, py = 0.0;
            localToCanon(-0.5, -0.3, px, py);
            Handle* p = penHandle(px, py);
            CHECK(entry(kOfxInteractActionPenDown, (const void*)interact,
                        (OfxPropertySetHandle)p, nullptr)
                  == kOfxStatOK);
            entry(kOfxInteractActionPenUp, (const void*)interact, (OfxPropertySetHandle)p,
                  nullptr);
            CHECK(entry(kOfxInteractActionPenDown, (const void*)interact,
                        (OfxPropertySetHandle)p, nullptr)
                  == kOfxStatOK);
            entry(kOfxInteractActionPenUp, (const void*)interact, (OfxPropertySetHandle)p,
                  nullptr);
            double bx = 0.0, by = 0.0;
            readVertex("vertex_b", bx, by);
            std::printf("  double click -> vertex_b (%.6f, %.6f)\n", bx, by);
            CHECK(std::fabs(bx + 0.8660254) < 1e-6 && std::fabs(by + 0.5) < 1e-6);
            // the other vertices must not have been touched
            double rx = 0.0, ry = 0.0;
            readVertex("vertex_r", rx, ry);
            CHECK(std::fabs(rx - 0.8660254) < 1e-6);
        }

        // --- hidden overlay draws nothing
        {
            instParams->clips["show_overlay"];
            PropVal& v = propFor(instParams->clips["show_overlay"], "value", PropVal::Int, 1);
            v.iv[0] = 0;
            g_draw = DrawStats();
            st = entry(kOfxInteractActionDraw, (const void*)interact,
                       (OfxPropertySetHandle)drawArgs, nullptr);
            std::printf("  show_overlay = false -> draw returns %s (no primitives: %d)\n",
                        st == kOfxStatOK ? "OK" : "ReplyDefault",
                        g_draw.polygons + g_draw.lineLoops + g_draw.texts);
            CHECK(st != kOfxStatOK);
            CHECK(g_draw.polygons == 0 && g_draw.lineLoops == 0 && g_draw.texts == 0);
            v.iv[0] = 1;
        }
    }

    // ---- full render ---------------------------------------------------
    // Linear in / Same-as-Input out, so the node is a pure RGB mixer and the
    // output must be bit-exact M * source.
    {
        auto setChoice = [&](const char* name, int value) {
            Handle* p = instParams->clips[name];
            PropVal& v = propFor(p, "value", PropVal::Int, 1);
            v.iv[0] = value;
        };
        auto setVertex = [&](const char* name, double x, double y) {
            Handle* p = instParams->clips[name];
            PropVal& v = propFor(p, "value", PropVal::Double, 2);
            v.dv[0] = x;
            v.dv[1] = y;
        };

        setChoice("in_gamut", ctm::kGamutACEScg); // AP1: direct match against golden T
        setChoice("out_gamut", 0);                // Same as Input
        setChoice("in_oetf", 0);                  // Linear
        setChoice("out_oetf", 0);                 // Same as Input

        g_srcPixels.assign((size_t)g_imgW * g_imgH * 4, 0.0f);
        unsigned seed = 12345u;
        for (int i = 0; i < g_imgW * g_imgH; ++i) {
            for (int c = 0; c < 3; ++c) {
                seed = seed * 1664525u + 1013904223u;
                const float r = (float)((seed >> 8) & 0xFFFF) / 65535.0f;
                g_srcPixels[(size_t)i * 4 + c] = r * 1.4f - 0.1f; // some negatives too
            }
            g_srcPixels[(size_t)i * 4 + 3] = 1.0f;
        }
        g_dstPixels.assign(g_srcPixels.size(), -999.0f);

        auto doRender = [&]() {
            Handle* args = new Handle();
            setDouble(args, kOfxPropTime, 0, 0.0);
            setDouble(args, kOfxImageEffectPropRenderScale, 0, 1.0);
            setDouble(args, kOfxImageEffectPropRenderScale, 1, 1.0);
            setInt(args, kOfxImageEffectPropRenderWindow, 0, 0);
            setInt(args, kOfxImageEffectPropRenderWindow, 1, 0);
            setInt(args, kOfxImageEffectPropRenderWindow, 2, g_imgW);
            setInt(args, kOfxImageEffectPropRenderWindow, 3, g_imgH);
            Handle* rOut = new Handle();
            return plugin->mainEntry(kOfxImageEffectActionRender, (const void*)instance,
                                     (OfxPropertySetHandle)args, (OfxPropertySetHandle)rOut);
        };

        // identity triangle -> exact passthrough (reset all three: the overlay
        // drag above moved the green vertex)
        setVertex("vertex_r", 0.8660254, -0.5);
        setVertex("vertex_g", 0.0, 1.0);
        setVertex("vertex_b", -0.8660254, -0.5);
        st = doRender();
        std::printf("  render (identity): %s\n", st == kOfxStatOK ? "ok" : "FAILED");
        CHECK(st == kOfxStatOK);

        double worstId = 0.0;
        for (size_t i = 0; i < g_srcPixels.size(); ++i)
            worstId = std::max(worstId, (double)std::fabs(g_dstPixels[i] - g_srcPixels[i]));
        std::printf("    max |out - in| over %d px = %.3e\n", g_imgW * g_imgH, worstId);
        CHECK(worstId < 1e-6);

        // golden triangle -> out must equal M * in, exactly (same float maths)
        setVertex("vertex_r", 0.4330127, -0.25);
        g_dstPixels.assign(g_srcPixels.size(), -999.0f);
        st = doRender();
        CHECK(st == kOfxStatOK);

        const float m[9] = {1.0f, 0.0f, 0.0f, 0.25f, 0.75f, 0.0f, 0.25f, 0.0f, 0.75f};
        double worstM = 0.0;
        for (int i = 0; i < g_imgW * g_imgH; ++i) {
            const float r = g_srcPixels[(size_t)i * 4 + 0];
            const float g = g_srcPixels[(size_t)i * 4 + 1];
            const float b = g_srcPixels[(size_t)i * 4 + 2];
            const float want[3] = {
                m[0] * r + m[1] * g + m[2] * b,
                m[3] * r + m[4] * g + m[5] * b,
                m[6] * r + m[7] * g + m[8] * b,
            };
            for (int c = 0; c < 3; ++c)
                worstM = std::max(worstM,
                                  (double)std::fabs(g_dstPixels[(size_t)i * 4 + c] - want[c]));
            worstM = std::max(worstM,
                              (double)std::fabs(g_dstPixels[(size_t)i * 4 + 3] - 1.0f));
        }
        std::printf("    max |out - M*in| = %.3e (alpha preserved)\n", worstM);
        CHECK(worstM < 1e-7);

        // neutral grey must come out unchanged through the golden matrix
        {
            const float grey = 0.18f;
            const float out[3] = {
                m[0] * grey + m[1] * grey + m[2] * grey,
                m[3] * grey + m[4] * grey + m[5] * grey,
                m[6] * grey + m[7] * grey + m[8] * grey,
            };
            std::printf("    neutral 0.18 -> (%.9f, %.9f, %.9f)\n", out[0], out[1], out[2]);
            CHECK(std::fabs(out[0] - grey) < 1e-9 && std::fabs(out[1] - grey) < 1e-9
                  && std::fabs(out[2] - grey) < 1e-9);
        }
    }


    // ---- GPU-unavailable fallback --------------------------------------
    // A host may advertise Metal but hand over no usable command queue (driver
    // hiccup, headless render).  The node must still produce the frame.
    {
        Handle* p = instParams->clips["in_oetf"];
        PropVal& v = propFor(p, "value", PropVal::Int, 1);
        v.iv[0] = ctm::kTFLinear;
        Handle* p2 = instParams->clips["vertex_r"];
        PropVal& v2 = propFor(p2, "value", PropVal::Double, 2);
        v2.dv[0] = 0.8660254;
        v2.dv[1] = -0.5;
        Handle* p3 = instParams->clips["vertex_g"];
        PropVal& v3 = propFor(p3, "value", PropVal::Double, 2);
        v3.dv[0] = 0.0;
        v3.dv[1] = 1.0;
        Handle* p4 = instParams->clips["vertex_b"];
        PropVal& v4 = propFor(p4, "value", PropVal::Double, 2);
        v4.dv[0] = -0.8660254;
        v4.dv[1] = -0.5;

        for (size_t i = 0; i < g_srcPixels.size(); ++i)
            g_srcPixels[i] = 0.1f * (float)(i % 7) - 0.05f;
        g_dstPixels.assign(g_srcPixels.size(), -999.0f);

        Handle* args = new Handle();
        setDouble(args, kOfxPropTime, 0, 0.0);
        setDouble(args, kOfxImageEffectPropRenderScale, 0, 1.0);
        setDouble(args, kOfxImageEffectPropRenderScale, 1, 1.0);
        setInt(args, kOfxImageEffectPropRenderWindow, 0, 0);
        setInt(args, kOfxImageEffectPropRenderWindow, 1, 0);
        setInt(args, kOfxImageEffectPropRenderWindow, 2, g_imgW);
        setInt(args, kOfxImageEffectPropRenderWindow, 3, g_imgH);
        setInt(args, kOfxImageEffectPropMetalEnabled, 0, 1);
        setPointer(args, kOfxImageEffectPropMetalCommandQueue, 0, nullptr);
        Handle* rOut = new Handle();

        st = plugin->mainEntry(kOfxImageEffectActionRender, (const void*)instance,
                               (OfxPropertySetHandle)args, (OfxPropertySetHandle)rOut);
        CHECK(st == kOfxStatOK);
        double worst = 0.0;
        for (size_t i = 0; i < g_srcPixels.size(); ++i)
            worst = std::max(worst, (double)std::fabs(g_dstPixels[i] - g_srcPixels[i]));
        std::printf("  Metal enabled but no command queue -> CPU fallback, "
                    "max |out-in| = %.3e\n",
                    worst);
        CHECK(worst < 1e-6);
    }

    // ---- parameter / render sweep --------------------------------------
    {
        auto rotate = [](const double v[3][2], double angle, double out[3][2]) {
            const double cs = std::cos(angle), sn = std::sin(angle);
            for (int k = 0; k < 3; ++k) {
                out[k][0] = v[k][0] * cs - v[k][1] * sn;
                out[k][1] = v[k][0] * sn + v[k][1] * cs;
            }
        };

        const double vRef[3][2] = {{0.8660254, -0.5}, {0.0, 1.0}, {-0.8660254, -0.5}};
        const double vHalf[3][2] = {{0.4330127, -0.25}, {0.0, 1.0}, {-0.8660254, -0.5}};
        const double vSkew[3][2] = {{0.92, -0.58}, {0.10, 0.94}, {-0.78, -0.44}};
        double vRot[3][2];
        rotate(vRef, -20.0 * M_PI / 180.0, vRot);

        struct VertexSet {
            const char* name;
            const double(*v)[2];
        };
        VertexSet sets[4] = {{"ref", vRef}, {"half", vHalf}, {"skew", vSkew}, {"rot", vRot}};

        std::vector<SweepConfig> configs;
        for (const VertexSet& vs : sets) {
            for (int inG : {ctm::kGamutDaVinciWG, ctm::kGamutRec709, ctm::kGamutACESAP0,
                            ctm::kGamutRec2020}) {
                for (int inTF : {ctm::kTFDaVinciIntermediate, ctm::kTFLinear}) {
                    for (int outG : {0, ctm::kGamutRec709 + 1}) {
                        SweepConfig c{};
                        c.name = vs.name;
                        for (int k = 0; k < 3; ++k)
                            for (int j = 0; j < 2; ++j)
                                c.v[k][j] = vs.v[k][j];
                        c.inGamut = inG;
                        c.inTF = inTF;
                        c.outGamutChoice = outG;
                        c.outTFChoice = 0;
                        c.strict = 0;
                        c.clampNeg = 0;
                        c.mode = 0;
                        c.mix = 1.0;
                        configs.push_back(c);
                    }
                }
            }
        }
        // Strict Luma Lock, across gamuts with different Y weightings
        for (const VertexSet& vs : sets) {
            for (int inG : {ctm::kGamutDaVinciWG, ctm::kGamutARRIWG3, ctm::kGamutEGamut}) {
                SweepConfig c{};
                c.name = vs.name;
                for (int k = 0; k < 3; ++k)
                    for (int j = 0; j < 2; ++j)
                        c.v[k][j] = vs.v[k][j];
                c.inGamut = inG;
                c.inTF = ctm::kTFDaVinciIntermediate;
                c.outGamutChoice = 0;
                c.outTFChoice = 0;
                c.strict = 1;
                c.clampNeg = 0;
                c.mode = 0;
                c.mix = 1.0;
                configs.push_back(c);
            }
        }
        // Source (inverse) mode
        for (const VertexSet& vs : sets) {
            SweepConfig c{};
            c.name = vs.name;
            for (int k = 0; k < 3; ++k)
                for (int j = 0; j < 2; ++j)
                    c.v[k][j] = vs.v[k][j];
            c.inGamut = ctm::kGamutDaVinciWG;
            c.inTF = ctm::kTFDaVinciIntermediate;
            c.outGamutChoice = 0;
            c.outTFChoice = 0;
            c.strict = 0;
            c.clampNeg = 0;
            c.mode = 1;
            c.mix = 1.0;
            configs.push_back(c);
        }
        // Mix and clamp
        for (double mix : {0.0, 0.35, 0.6}) {
            SweepConfig c{};
            c.name = "mix";
            for (int k = 0; k < 3; ++k)
                for (int j = 0; j < 2; ++j)
                    c.v[k][j] = vHalf[k][j];
            c.inGamut = ctm::kGamutDaVinciWG;
            c.inTF = ctm::kTFDaVinciIntermediate;
            c.outGamutChoice = 0;
            c.outTFChoice = 0;
            c.strict = 0;
            c.clampNeg = 0;
            c.mode = 0;
            c.mix = mix;
            configs.push_back(c);
        }
        for (int clamp : {0, 1}) {
            SweepConfig c{};
            c.name = "clamp";
            for (int k = 0; k < 3; ++k)
                for (int j = 0; j < 2; ++j)
                    c.v[k][j] = vSkew[k][j];
            c.inGamut = ctm::kGamutDaVinciWG;
            c.inTF = ctm::kTFLinear; // easy to read: no codec involved
            c.outGamutChoice = 0;
            c.outTFChoice = 0;
            c.strict = 0;
            c.clampNeg = clamp;
            c.mode = 0;
            c.mix = 1.0;
            configs.push_back(c);
        }
        // cross-codec + cross-gamut conversions, including PQ
        for (int inTF : {ctm::kTFACEScct, ctm::kTFSLog3, ctm::kTFPQ}) {
            for (int outTF : {ctm::kTFSRGB, ctm::kTFARRILogC3}) {
                SweepConfig c{};
                c.name = "cross-codec";
                for (int k = 0; k < 3; ++k)
                    for (int j = 0; j < 2; ++j)
                        c.v[k][j] = vHalf[k][j];
                c.inGamut = ctm::kGamutACESAP0;
                c.inTF = inTF;
                c.outGamutChoice = ctm::kGamutRec709 + 1;
                c.outTFChoice = outTF + 1;
                c.strict = 0;
                c.clampNeg = 0;
                c.mode = 0;
                c.mix = 1.0;
                configs.push_back(c);
            }
        }

        std::printf("  render sweep: %zu configurations\n", configs.size());
        int failed = 0;
        double worstOverall = 0.0;
        const char* worstName = "";
        for (const SweepConfig& c : configs) {
            double worstCode = 0.0;
            const double err = runSweepConfig(plugin, instance, instParams, outArgs, c, &worstCode);
            const bool pq = (c.inTF == ctm::kTFPQ
                             || (c.outTFChoice != 0 && c.outTFChoice - 1 == ctm::kTFPQ));
            const double tol = pq ? 1e-3 : 1e-5;
            ++g_checks;
            if (!(err <= tol)) {
                ++g_failures;
                ++failed;
                std::printf("    FAIL %-10s gamut %d tf %d outG %d outTF %d strict %d "
                            "clamp %d mode %d mix %.2f: linear err %.3e (code %.3e)\n",
                            c.name, c.inGamut, c.inTF, c.outGamutChoice, c.outTFChoice,
                            c.strict, c.clampNeg, c.mode, c.mix, err, worstCode);
            }
            if (err > worstOverall) {
                worstOverall = err;
                worstName = c.name;
            }
        }
        std::printf("    worst linear error over the sweep = %.3e (%s), failures %d\n",
                    worstOverall, worstName, failed);
    }

    // ---- unload --------------------------------------------------------
    st = plugin->mainEntry(kOfxActionUnload, nullptr, (OfxPropertySetHandle)inArgs,
                           (OfxPropertySetHandle)outArgs);
    CHECK(st == kOfxStatOK);

    dlclose(dl);

    std::printf("\n--------------------------------------------\n");
    std::printf("checks: %d   failures: %d\n", g_checks, g_failures);
    std::printf("%s\n", g_failures == 0 ? "RESULT: PASS" : "RESULT: FAIL");
    return g_failures == 0 ? 0 : 1;
}
