#pragma once
#include "Session.h"

namespace afm {
// Some ASIO drivers hang or crash while loading, including before open() returns.
// Test the requested setup in a disposable process before loading it in the host.
inline juce::String preflightAsio(const juce::File& runtime, const juce::XmlElement& setup) {
    const auto name = "asio-probe-" + juce::Uuid().toString();
    const auto input = runtime.getChildFile(name + ".xml");
    const auto result = runtime.getChildFile(name + ".json");
    struct Cleanup {
        juce::File input, result;
        ~Cleanup() { input.deleteFile(); result.deleteFile(); }
    } cleanup{input, result};
    if (!setup.writeTo(input)) return "Cannot prepare ASIO driver probe";
    juce::ChildProcess child;
    if (!child.start(juce::StringArray{juce::File::getSpecialLocation(juce::File::currentExecutableFile).getFullPathName(),
            "--probe-asio", input.getFullPathName(), result.getFullPathName()}, 0))
        return "Cannot start ASIO driver probe";
    if (!child.waitForProcessToFinish(8000)) {
        child.kill();
        child.waitForProcessToFinish(1000);
        return "ASIO driver did not respond within 8 seconds (possibly disconnected or in exclusive use)";
    }
    const auto reply = juce::JSON::parse(result);
    if (child.getExitCode() != 0 || !reply.isObject())
        return "ASIO driver failed in the isolated probe (exit " + juce::String(child.getExitCode()) + ")";
    return reply["error"].toString();
}
}
