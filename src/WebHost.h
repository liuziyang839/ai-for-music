#pragma once
#include "Session.h"
#include "Meters.h"

namespace afm {
class WebHost final : public juce::Component, private juce::Timer {
public:
    WebHost(Session&, const String& devUrl = {});
    ~WebHost() override;
    void resized() override;
    void paint(juce::Graphics&) override;
    void focusBrowser();
private:
    using Completion = juce::WebBrowserComponent::NativeFunctionCompletion;
    class Browser final : public juce::WebBrowserComponent {
    public:
        Browser(WebHost& h, const Options& options) : WebBrowserComponent(options), host(h) {}
        void pageFinishedLoading(const String&) override;
        bool pageAboutToLoad(const String&) override;
    private:
        WebHost& host;
    };
    juce::WebBrowserComponent::Options options();
    std::optional<juce::WebBrowserComponent::Resource> resource(const String&) const;
    void saveText(const var&, Completion);
    void saveScoreFiles(const var&, bool batch, Completion);
    void dialog(const juce::Array<var>&, Completion);
    double uiZoom() const;
    void windowAction(const juce::Array<var>&, Completion);
    void timerCallback() override;
    void pushState();
    Session& session;
    String devUrl;
    juce::int64 stateRevision = -1;
    bool incrementalState = false;
    juce::File uiFolder;
    std::unique_ptr<Browser> browser;
    std::unique_ptr<juce::FileChooser> chooser;
    Meters meters;
    bool loaded = false, wasPlaying = false;
    int liveTail = 0;  // timer ticks left to keep pushing meters after a live-played instrument falls silent
    int ticks = 0;
    double syncMilliseconds = 0;
    juce::int64 syncCalls = 0, syncMessages = 0, syncBytes = 0;
    struct MeterFrameTiming { double collection = 0, emission = 0, total = 0; };
    std::array<MeterFrameTiming, 300> meterTimings{};
    juce::int64 meterFrames = 0;
};
}
