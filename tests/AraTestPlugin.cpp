#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include <set>
using namespace juce;

// The existing JUCE example supplies the ARA document/archive/source renderer.
// Its complete ISC notice is retained in the included upstream source.
#include "../.deps/tracktion_engine/modules/juce/examples/Plugins/ARAPluginDemo.h"

class ModelEditPulse final : public AudioParameterBool {
public:
    ModelEditPulse() : AudioParameterBool(ParameterID{"modelDim", 1}, "Toggle Model Dim", false) {}
    bool isMetaParameter() const override { return true; }
};

class AraTestProcessor final : public ARADemoPluginAudioProcessorImpl,
                               private AudioProcessorParameter::Listener,
                               private AsyncUpdater {
public:
    AraTestProcessor() {
        gain = new AudioParameterFloat(ParameterID{"gain", 1}, "Fixture Gain", 0.f, 1.f, .5f);
        addParameter(gain);
        modelEdit = new ModelEditPulse();
        addParameter(modelEdit);
        modelEdit->addListener(this);
    }
    ~AraTestProcessor() override {
        cancelPendingUpdate();
        modelEdit->removeListener(this);
    }
    const String getName() const override { return "AFM ARA Test"; }
    bool hasEditor() const override { return false; }
    AudioProcessorEditor* createEditor() override { return nullptr; }
    void processBlock(AudioBuffer<float>& audio, MidiBuffer& midi) override {
        ARADemoPluginAudioProcessorImpl::processBlock(audio, midi);
        audio.applyGain(gain->get());
    }
    void getStateInformation(MemoryBlock& state) override {
        MemoryOutputStream stream(state, false);
        stream.writeFloat(gain->get());
    }
    void setStateInformation(const void* data, int bytes) override {
        if (bytes != 4) return;
        MemoryInputStream stream(data, (size_t)bytes, false);
        const float value = stream.readFloat();
        if (std::isfinite(value) && value >= 0 && value <= 1) gain->setValueNotifyingHost(value);
    }
private:
    AudioParameterFloat* gain = nullptr;
    ModelEditPulse* modelEdit = nullptr;

    void parameterValueChanged(int, float value) override {
        if (value >= .5f) triggerAsyncUpdate();
    }
    void parameterGestureChanged(int, bool) override {}
    void handleAsyncUpdate() override {
        std::set<ARADemoPluginAudioModification*> modifications;
        if (auto* renderer = getARAClientExtensions()->getPlaybackRenderer())
            for (auto* region : renderer->getPlaybackRegions())
                modifications.insert(region->getAudioModification<ARADemoPluginAudioModification>());
        for (auto* modification : modifications) {
            modification->setDimmed(!modification->isDimmed());
            modification->notifyContentChanged(ARAContentUpdateScopes::samplesAreAffected(), true);
            for (auto* region : modification->getPlaybackRegions())
                region->notifyContentChanged(ARAContentUpdateScopes::samplesAreAffected(), true);
        }
        modelEdit->setValueNotifyingHost(0.f);
    }
};

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new AraTestProcessor(); }

const ARA::ARAFactory* JUCE_CALLTYPE createARAFactory() {
    return ARADocumentControllerSpecialisation::createARAFactory<ARADemoPluginDocumentControllerSpecialisation>();
}
