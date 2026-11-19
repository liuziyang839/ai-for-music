#pragma once
#include "Session.h"

namespace afm {
void initializeProjectTemplateCue(te::Edit&);

inline constexpr auto cueSendPluginType = "afm_cue_send";
inline constexpr auto staticCueGainProperty = "AFM_STATIC_CUE_GAIN";
inline constexpr auto staticCuePanProperty = "AFM_STATIC_CUE_PAN";
inline constexpr int maxProjectCues = 4;

class CueSendPlugin final : public te::Plugin {
public:
    explicit CueSendPlugin(te::PluginCreationInfo);
    ~CueSendPlugin() override;

    static const char* xmlTypeName;
    static juce::ValueTree create();

    juce::String getName() const override { return "Cue Send"; }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getName(); }
    bool takesAudioInput() override { return true; }
    bool takesMidiInput() override { return false; }
    bool producesAudioWhenNoAudioInput() override { return false; }
    bool canBeAddedToClip() override { return false; }
    bool canBeAddedToMaster() override { return false; }
    bool needsConstantBufferSize() override { return false; }
    int getNumOutputChannelsGivenInputs(int numInputChannels) override { return numInputChannels; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    bool shouldMeasureCpuUsage() const noexcept override { return false; }

    void initialise(const te::PluginInitialisationInfo&) override {}
    void deinitialise() override {}
    void applyToBuffer(const te::PluginRenderContext&) override {}
    void restorePluginStateFromValueTree(const juce::ValueTree&) override;

    float staticDb() const;
    float staticPanValue() const;
    void setStaticDb(float db, juce::UndoManager* um);
    void setStaticPanValue(float p, juce::UndoManager* um);

    juce::CachedValue<juce::String> cueId;
    juce::CachedValue<float> gainValue, panValue;
    te::AutomatableParameter::Ptr gain, pan;
};

void registerCueMix(te::Engine&);
void attachCueMixEdit(te::Edit&, const String& cueListenId);
void detachCueMixEdit(te::Edit&);
String syncCueMixRealtime(te::Edit&, const String& cueListenId);

juce::Array<var> cuesSnapshot(te::Edit&);
var findCueSnapshot(te::Edit&, const String& cueId);
String metronomeTargetSnapshot(const te::Edit&);
juce::Array<var> currentOutputChannelNames(juce::AudioDeviceManager&);
var cueMetersSnapshot(te::Edit&, bool playing);

CueSendPlugin* findCueSendPlugin(te::AudioTrack&, const String& cueId);
void addCueAutomationTargets(te::AudioTrack&, std::vector<struct AutomationTarget>&);
void prepareCueRender(te::Edit&, const String& cueId);

} // namespace afm
