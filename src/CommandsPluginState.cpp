#include "Commands.h"
#include "BuiltinDynamics.h"
#include "BuiltinMultisample.h"
#include <limits>

namespace afm {
using namespace juce;

var builtinStateProperties(te::Plugin& plugin) {
    auto result = object({});
    auto add = [&]<class T>(const CachedValue<T>& value) {
        result.getDynamicObject()->setProperty(value.getPropertyID(), var(value.get()));
    };
    // These are the non-automatable public CachedValues in the pinned engine.
    // Using their actual property IDs also handles IDs that differ from member
    // names (FourOsc's delayValue is stored as "delay"). No host/internal keys.
    if (auto* p = dynamic_cast<te::FourOscPlugin*>(&plugin)) {
        for (auto* osc : p->oscParams) { add(osc->waveShapeValue); add(osc->voicesValue); }
        for (auto* lfo : p->lfoParams) { add(lfo->waveShapeValue); add(lfo->syncValue); add(lfo->beatValue); }
        add(p->ampAnalogValue); add(p->filterTypeValue); add(p->filterSlopeValue);
        add(p->distortionOnValue); add(p->reverbOnValue); add(p->delayOnValue); add(p->chorusOnValue);
        add(p->delayValue); add(p->voiceModeValue); add(p->voicesValue);
    } else if (auto* p = dynamic_cast<te::EqualiserPlugin*>(&plugin)) add(p->phaseInvert);
    else if (auto* p = dynamic_cast<te::CompressorPlugin*>(&plugin)) add(p->useSidechainTrigger);
    else if (auto* p = dynamic_cast<te::DelayPlugin*>(&plugin)) add(p->lengthMs);
    else if (auto* p = dynamic_cast<te::ChorusPlugin*>(&plugin)) {
        add(p->depthMs); add(p->speedHz); add(p->width); add(p->mixProportion);
    }
    if (isBuiltinMultisample(plugin)) {
        result.getDynamicObject()->setProperty(multisamplePathProperty, plugin.state[multisamplePathProperty].toString());
        result.getDynamicObject()->setProperty(multisampleProgramProperty, (int)plugin.state.getProperty(multisampleProgramProperty, 0));
    }
    // Reverb has no non-automatable sound properties: every CachedValue is
    // attached to an AutomatableParameter, despite different IDs in the tree.
    return result;
}

void setBuiltinStateProperties(te::Plugin& plugin, const NamedValueSet& requested, UndoManager* undo) {
    auto properties = builtinStateProperties(plugin);
    for (const auto& item : requested) {
        require(properties.hasProperty(item.name), "Unknown or automatable built-in property: " + item.name.toString() + "; use plugin.parameter_set for parameters");
        auto expected = properties[item.name];
        const auto& value = item.value;
        if (expected.isBool()) require(value.isBool(), item.name.toString() + " must be boolean");
        else if (expected.isString()) require(value.isString(), item.name.toString() + " must be text");
        else {
            require(value.isInt() || value.isInt64() || value.isDouble(), item.name.toString() + " must be numeric");
            auto number = (double)value;
            require(std::isfinite(number) && std::abs(number) <= std::numeric_limits<float>::max(), item.name.toString() + " must be a finite number");
            if (expected.isInt()) require(number == std::floor(number) && number >= std::numeric_limits<int>::min()
                && number <= std::numeric_limits<int>::max(), item.name.toString() + " must be an integer");
            // Prevent invalid enums, unbounded allocations and zero delay
            // modulo in the engine, with explicit errors rather than clamping.
            auto key = item.name.toString();
            if (dynamic_cast<te::FourOscPlugin*>(&plugin)) {
                if (key.startsWith("waveShape") || key.startsWith("lfoWaveShape")) require(number >= 0 && number <= 6, "Wave shape must be 0..6");
                if (key.startsWith("voices")) require(number >= 1 && number <= 64, "Voice count must be 1..64");
                if (key == "voiceMode") require(number >= 0 && number <= 2, "voiceMode must be 0..2");
                if (key == "filterType") require(number >= 0 && number <= 4, "filterType must be 0..4");
                if (key == "filterSlope") require(number == 12 || number == 24, "filterSlope must be 12 or 24");
                if (key == "delay" || key.startsWith("lfoBeat")) require(number > 0 && number <= 64, "Beat duration must be greater than 0 and at most 64");
            }
            if (dynamic_cast<te::DelayPlugin*>(&plugin)) require(number >= 1 && number <= 10000, "Delay length must be 1..10000 ms");
            if (dynamic_cast<te::ChorusPlugin*>(&plugin)) {
                auto maximum = key == "depthMs" ? 100.0 : key == "speedHz" ? 100.0 : 1.0;
                require(number >= 0 && number <= maximum, "Chorus property out of range: " + key);
            }
        }
    }
    for (const auto& item : requested) plugin.state.setProperty(item.name, item.value, undo);
}

var Session::executePluginState(const String& method, const var& p) {
    te::Plugin::Ptr instance = plugin(stringField(p, "instanceId"));
    require(dynamic_cast<te::ExternalPlugin*>(instance.get()) == nullptr, "External VST3 plugins: use plugin.parameter_set");
    if (isBuiltinConvolution(*instance)) {
        // The convolution reverb's only state property is its impulse response file.
        if (method == "plugin.state") return builtinImpulseState(*instance);
        auto* requested = p["properties"].getDynamicObject();
        require(requested != nullptr && requested->getProperties().size() == 1 && requested->hasProperty("impulse")
            && requested->getProperty("impulse").isString(), "Set exactly one property: impulse (an absolute audio file path)");
        const auto path = requested->getProperty("impulse").toString();
        require(File::isAbsolutePath(path), "impulse must be an absolute file path");
        return loadBuiltinImpulse(*instance, File(path), projectFolder, &edit->getUndoManager());
    }
    require(dynamic_cast<te::FourOscPlugin*>(instance.get()) || dynamic_cast<te::EqualiserPlugin*>(instance.get())
        || dynamic_cast<te::CompressorPlugin*>(instance.get()) || dynamic_cast<te::ReverbPlugin*>(instance.get())
        || dynamic_cast<te::DelayPlugin*>(instance.get()) || dynamic_cast<te::ChorusPlugin*>(instance.get()),
        "plugin.state supports 4OSC, EQ, compressor, reverb, delay and chorus built-ins only");
    if (method == "plugin.state") return object({{"type", instance->getPluginType()}, {"properties", builtinStateProperties(*instance)}});
    auto* requested = p["properties"].getDynamicObject();
    require(requested != nullptr, "properties must be an object");
    setBuiltinStateProperties(*instance, requested->getProperties(), &edit->getUndoManager());
    return true;
}
}
