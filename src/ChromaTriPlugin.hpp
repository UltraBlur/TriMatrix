// =============================================================================
//  ChromaTriPlugin.hpp — ChromaTri Matrix OFX plugin declarations
// =============================================================================
#ifndef CHROMATRI_PLUGIN_HPP
#define CHROMATRI_PLUGIN_HPP

#include "ofxsImageEffect.h"

#define kChromaTriPluginName        "TriMatrix"
#define kChromaTriPluginGrouping    "TriMatrix"
#define kChromaTriPluginDescription \
    "Interactive 3x3 primary mixer driven by an equilateral triangle. " \
    "Row sums are locked to 1.0 (Resolve RGB Mixer 'Preserve Luminance'), " \
    "optional CIE-Y lock, OpenDRT-style in/out gamut and transfer conversion."
#define kChromaTriPluginIdentifier  "io.github.ultrablur.TriMatrix"
#define kChromaTriPluginVersionMajor 1
#define kChromaTriPluginVersionMinor 0

class ChromaTriPluginFactory : public OFX::PluginFactoryHelper<ChromaTriPluginFactory>
{
public:
    ChromaTriPluginFactory();
    virtual void describe(OFX::ImageEffectDescriptor& desc) override;
    virtual void describeInContext(OFX::ImageEffectDescriptor& desc,
                                   OFX::ContextEnum context) override;
    virtual OFX::ImageEffect* createInstance(OfxImageEffectHandle handle,
                                             OFX::ContextEnum context) override;
};

#endif // CHROMATRI_PLUGIN_HPP
