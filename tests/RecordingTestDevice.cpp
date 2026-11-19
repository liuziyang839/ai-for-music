#include "RecordingTestDevice.h"
#include "../src/RealtimeLatencyProbe.h"
#include "../src/VcaControls.h"
#include "../src/MidiMapping.h"
#include <cmath>
#include <bit>

namespace afm {
RecordingTestDevice::RecordingTestDevice(Session& owner)
    : Thread("AFM test capture writer"), session(owner), device(session.engine.getDeviceManager().getHostedAudioDeviceInterface()),
      metricsFile(session.root.getChildFile(".runtime/test-inputs.json")),
      triggerFile(session.root.getChildFile(".runtime/test-midi-trigger.txt")),
      routeFile(session.root.getChildFile(".runtime/test-midi-output")),
      captureOutput(session.root.getChildFile(".runtime/test-midi-output").existsAsFile()),
      pairedInputs(session.root.getChildFile(".runtime/test-paired-inputs").existsAsFile()) {
    const auto script = session.root.getChildFile(".runtime/test-midi.json");
    scriptedMidi = script.existsAsFile();
    if (scriptedMidi) {
        const auto data = juce::JSON::parse(script);
        const bool clockSettings = data.getDynamicObject() != nullptr;
        if (clockSettings) {
            const auto clock = data["clock"].toString();
            if (clock == "manual") scriptClock = ScriptClock::manual;
            if (clock == "playing") scriptClock = ScriptClock::playing;
            scriptStartBeat = (double)data["startBeat"];
        }
        const auto& entries = clockSettings ? data["events"] : data;
        const auto* events = entries.getArray();
        if (events) for (const auto& event : *events) {
            const auto kind = event["kind"].toString();
            const auto channel = juce::jlimit(1, 16, (int)event.getProperty("channel", 1));
            const auto number = juce::jlimit(0, 127, (int)event["number"]);
            const auto value = juce::jlimit(0, 127, (int)event["value"]);
            const auto frame = (juce::int64)std::llround((double)event["seconds"] * 48000.0);
            if (kind == "on") midiScript.push_back({frame, juce::MidiMessage::noteOn(channel, number, (juce::uint8)value)});
            else if (kind == "off") midiScript.push_back({frame, juce::MidiMessage::noteOff(channel, number, (juce::uint8)value)});
            else if (kind == "cc") midiScript.push_back({frame, juce::MidiMessage::controllerEvent(channel, number, value)});
        }
        std::stable_sort(midiScript.begin(), midiScript.end(), [](const auto& a, const auto& b) { return a.frame < b.frame; });
    }
    te::HostedAudioDeviceInterface::Parameters parameters;
    const auto audioConfig = juce::JSON::parse(session.root.getChildFile(".runtime/test-audio.json"));
    if (audioConfig.isObject()) {
        inputLatency = juce::jlimit(0, 48000, (int)audioConfig["inputLatencySamples"]);
        outputLatency = juce::jlimit(0, 48000, (int)audioConfig["outputLatencySamples"]);
        parameters.inputLatencyNumSamples = inputLatency;
        parameters.outputLatencyNumSamples = outputLatency;
        loopbackAudio = (bool)audioConfig["loopback"];
        if (audioConfig.hasProperty("outputChannels"))
            configuredOutputChannels = juce::jlimit(2, 16, (int)audioConfig["outputChannels"]);
        parameters.outputChannels = configuredOutputChannels;
        if (const auto* outNames = audioConfig["outputNames"].getArray()) {
            for (const auto& item : *outNames) parameters.outputNames.add(item.toString());
        } else if (configuredOutputChannels > 2) {
            for (int ch = 1; ch <= configuredOutputChannels; ++ch)
                parameters.outputNames.add("Out " + juce::String(ch));
        }
        buffer.setSize(std::max(2, configuredOutputChannels), 480);
        audioBlocks.resize(1024);
        audioCapture = std::make_unique<std::ofstream>(
            session.root.getChildFile(".runtime/test-output.blocks").getFullPathName().toWideCharPointer(), std::ios::binary);
        require((bool)*audioCapture, "Could not create private audio capture");
        if ((bool)audioConfig["captureCallbackTiming"]) {
            timingCapture = std::make_unique<std::ofstream>(
                session.root.getChildFile(".runtime/test-output.timing").getFullPathName().toWideCharPointer(), std::ios::binary);
            require((bool)*timingCapture, "Could not create private callback timing capture");
        }
        if (configuredOutputChannels > 2) {
            multiAudioBlocks.resize(1024);
            multiAudioCapture = std::make_unique<std::ofstream>(
                session.root.getChildFile(".runtime/test-multichannel.blocks").getFullPathName().toWideCharPointer(), std::ios::binary);
            require((bool)*multiAudioCapture, "Could not create multichannel audio capture");
        }
    }
    parameters.sampleRate = 48000; parameters.blockSize = 480;
    parameters.inputNames = {"Test sine", "Test silence"};
    parameters.useMidiDevices = false;
    device.initialise(parameters);
    auto& manager = session.engine.getDeviceManager();
    if (loopbackAudio)
        for (auto* input : manager.getWaveInputDevices()) input->setMonitorMode(te::InputDevice::MonitorMode::off);
    if (pairedInputs) {
        const auto inputs = manager.getWaveInputDevices();
        if (!inputs.empty()) manager.setDeviceNumChannels(*inputs.front(), 2);
        manager.dispatchPendingUpdates();
    }
    device.prepareToPlay(48000, 480);
    // Hosted-only initialise disables the hardware scan timer, including its
    // initial pending MIDI scan. Explicitly request the first hosted MIDI scan.
    manager.rescanMidiDeviceList();
    session.edit->getTransport().ensureContextAllocated();
    session.onEditWillChange = [this] { juce::HighResolutionTimer::stopTimer(); };
    session.onEditDidChange = [this] { juce::HighResolutionTimer::startTimer(10); };
    startThread();
    juce::HighResolutionTimer::startTimer(10);
    juce::Timer::startTimer(100);
}
RecordingTestDevice::~RecordingTestDevice() {
    session.onEditWillChange = {};
    session.onEditDidChange = {};
    juce::HighResolutionTimer::stopTimer();
    juce::Timer::stopTimer();
    signalThreadShouldExit(); notify(); stopThread(-1);
}
void RecordingTestDevice::hiResTimerCallback() {
    auto start = frames.load();
    // Pair the sample position with its actual callback time, not the later
    // publication time of the metrics file (which can stall in filesystem I/O).
    clockSequence.fetch_add(1, std::memory_order_acq_rel);
    clockFrame.store(start, std::memory_order_relaxed);
    clockTicks.store(juce::Time::getHighResolutionTicks(), std::memory_order_relaxed);
    clockSequence.fetch_add(1, std::memory_order_release);
    RealtimeLatencyProbe::beginDeviceBlock(start);
    midi.clear();
    for (int i = 0; i < buffer.getNumSamples(); ++i) {
        auto frame = start + i;
        if (!loopbackAudio) {
            buffer.setSample(0, i, 0.125f * (float)std::sin(frame * juce::MathConstants<double>::twoPi * 220.0 / 48000.0));
            buffer.setSample(1, i, pairedInputs ? 0.125f * (float)std::sin(frame * juce::MathConstants<double>::twoPi * 330.0 / 48000.0) : 0.0f);
        }
        if (!scriptedMidi && !session.midiMapping->testing() && frame % 24000 == 0) midi.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)100), i);
        if (!scriptedMidi && !session.midiMapping->testing() && frame % 24000 == 12000) midi.addEvent(juce::MidiMessage::noteOff(1, 69), i);
    }
    if (const auto origin = midiOrigin.load(); scriptedMidi && origin >= 0) {
        const auto first = start - origin, last = first + buffer.getNumSamples();
        for (auto it = std::lower_bound(midiScript.begin(), midiScript.end(), first,
                [](const auto& event, auto frame) { return event.frame < frame; }); it != midiScript.end() && it->frame < last; ++it)
            midi.addEvent(it->message, (int)(it->frame - first));
    }
    const auto processingStarted = juce::Time::getMillisecondCounterHiRes();
    session.midiMapping->processTestInput(midi);
    device.processBlock(buffer, midi);
    const auto micros = (juce::Time::getMillisecondCounterHiRes() - processingStarted) * 1000.0;
    maxProcessingMicros.store(juce::jmax(maxProcessingMicros.load(), micros));
    double curTotal = totalProcessingMicros.load(std::memory_order_relaxed);
    while (!totalProcessingMicros.compare_exchange_weak(curTotal, curTotal + micros, std::memory_order_relaxed)) {}
    processingCallbacks.fetch_add(1, std::memory_order_relaxed);
    if (micros > 10000.0) ++callbackOverruns;
    if (audioCapture) {
        if (audioQueue.getFreeSpace() == 0) ++captureOverflows;
        audioQueue.write(1).forEach([&](int index) {
            auto& block = audioBlocks[(size_t)index];
            block.frame = start;
            block.processingMicros = micros;
            if (const auto* context = session.edit->getTransport().getCurrentPlaybackContext()) {
                block.timelineSample = (juce::int64)std::llround(context->getPosition().inSeconds() * 48000.0);
                block.latency = context->getLatencySamples();
                block.playing = context->isPlaying() ? 1 : 0;
            }
            for (int i = 0; i < 480; ++i)
                for (int channel = 0; channel < 2; ++channel)
                    block.samples[(size_t)(i * 2 + channel)] = buffer.getSample(channel, i);
            if (multiAudioCapture) {
                auto& mblock = multiAudioBlocks[(size_t)index];
                mblock.frame = block.frame;
                mblock.timelineSample = block.timelineSample;
                mblock.latency = block.latency;
                mblock.playing = block.playing;
                mblock.channels = configuredOutputChannels;
                for (int i = 0; i < 480; ++i)
                    for (int channel = 0; channel < configuredOutputChannels; ++channel)
                        mblock.samples[(size_t)(i * configuredOutputChannels + channel)] = buffer.getSample(channel, i);
            }
        });
    }
    if (captureOutput)
        for (const auto event : midi) outputQueue.write(1).forEach([&](int i) {
            outputEvents[(size_t)i] = {start + event.samplePosition, event.numBytes, event.data[0],
                event.numBytes > 1 ? event.data[1] : 0, event.numBytes > 2 ? event.data[2] : 0};
        });
    const std::array magnitudes{buffer.getMagnitude(0, 0, buffer.getNumSamples()), buffer.getMagnitude(1, 0, buffer.getNumSamples())};
    const auto measured = std::max(magnitudes[0], magnitudes[1]);
    auto old = peak.load();
    while (measured > old && !peak.compare_exchange_weak(old, measured)) {}
    // Track the onset and level of each short output pulse for click tests.
    if (measured > 0.005f) {
        if (currentPulse.frame < 0) currentPulse.frame = start;
        currentPulse.peak = std::max(currentPulse.peak, measured);
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel) {
            auto& first = currentPulse.channelFrames[(size_t)channel];
            const auto magnitude = magnitudes[(size_t)channel];
            currentPulse.channelPeaks[(size_t)channel] = std::max(currentPulse.channelPeaks[(size_t)channel], magnitude);
            if (first < 0 && magnitude > 0.005f) {
                const auto* samples = buffer.getReadPointer(channel);
                const auto* end = samples + buffer.getNumSamples();
                first = start + (std::find_if(samples, end, [](float sample) { return std::abs(sample) > 0.005f; }) - samples);
            }
        }
    } else if (currentPulse.frame >= 0) {
        pulseQueue.write(1).forEach([&](int index) { pulses[(size_t)index] = currentPulse; });
        currentPulse = {};
    }
    frames += buffer.getNumSamples();
}
void RecordingTestDevice::timerCallback() {
    if (session.isRequestActive() || !session.edit) return;
    const juce::MessageManager::ScopedTaskObservation task("test.metrics_snapshot");
    juce::String nextTrigger, route;
    {
        const juce::ScopedLock guard(publicationLock);
        nextTrigger = pendingTrigger; route = pendingRoute;
    }
    if (scriptedMidi && scriptClock == ScriptClock::manual) {
        if (nextTrigger.isNotEmpty() && nextTrigger != trigger) {
            trigger = nextTrigger;
            midiOrigin.store(frames.load() + 480);
        }
    } else if (scriptedMidi) {
        auto& transport = session.edit->getTransport();
        const bool playingClock = scriptClock == ScriptClock::playing;
        const bool active = playingClock ? transport.isPlaying() : transport.isRecording();
        if (const auto* context = transport.getCurrentPlaybackContext(); active && !wasScriptActive && context) {
            const auto start = playingClock ? session.edit->tempoSequence.toTime(te::BeatPosition::fromBeats(scriptStartBeat))
                : transport.midiPunchRange ? transport.midiPunchRange->getStart() : transport.getLoopRange().getStart();
            const auto offset = context->getUnloopedPosition() - start;
            midiOrigin.store(frames.load() - (juce::int64)std::llround(offset.inSeconds() * 48000.0));
        } else if (!active && wasScriptActive) midiOrigin.store(-1);
        wasScriptActive = active;
    }
    juce::Array<juce::var> routes;
    for (auto* input : session.edit->getAllInputDevices()) for (auto id : input->getTargets()) {
        auto* track = te::findAudioTrackForID(*session.edit, id);
        routes.add(object({{"inputId", input->getInputDevice().getDeviceID()}, {"trackId", id.toString()},
            {"recordEnabled", input->isRecordingEnabled(id)}, {"live", track && input->isLivePlayEnabled(*track)}}));
    }
    pulseQueue.read(pulseQueue.getNumReady()).forEach([&](int index) {
        const auto pulse = pulses[(size_t)index];
        if (recentPulses.size() >= (int)pulses.size()) recentPulses.remove(0);
        recentPulses.add(object({{"frame", pulse.frame}, {"peak", pulse.peak},
            {"leftFrame", pulse.channelFrames[0]}, {"rightFrame", pulse.channelFrames[1]},
            {"leftPeak", pulse.channelPeaks[0]}, {"rightPeak", pulse.channelPeaks[1]}}));
    });
    auto data = object({{"frames", frames.load()}, {"peak", peak.exchange(0)}, {"routes", routes}, {"pulses", recentPulses},
        {"midiOrigin", midiOrigin.load()}});
    juce::int64 observedFrame = 0, observedTicks = 0;
    for (;;) {
        const auto sequence = clockSequence.load(std::memory_order_acquire);
        if (sequence & 1) continue;
        observedFrame = clockFrame.load(std::memory_order_relaxed);
        observedTicks = clockTicks.load(std::memory_order_relaxed);
        if (clockSequence.load(std::memory_order_acquire) == sequence) break;
    }
    data.getDynamicObject()->setProperty("audioClockFrame", observedFrame);
    data.getDynamicObject()->setProperty("audioClockTicks", observedTicks);
    data.getDynamicObject()->setProperty("audioClockFrequency", juce::Time::getHighResolutionTicksPerSecond());
    data.getDynamicObject()->setProperty("callbackOverruns", callbackOverruns.load());
    data.getDynamicObject()->setProperty("maxProcessingMicros", maxProcessingMicros.load());
    data.getDynamicObject()->setProperty("totalProcessingMicros", totalProcessingMicros.load());
    data.getDynamicObject()->setProperty("processingCallbacks", processingCallbacks.load());
    if (audioCapture) {
        auto* fields = data.getDynamicObject();
        fields->setProperty("captureOverflows", captureOverflows.load());
        fields->setProperty("callbackOverruns", callbackOverruns.load());
        fields->setProperty("maxProcessingMicros", maxProcessingMicros.load());
        fields->setProperty("inputLatencySamples", inputLatency);
        fields->setProperty("outputLatencySamples", outputLatency);
        fields->setProperty("vcaGainInitialisations", vcaGainInitialisations(*session.edit));
        if (const auto* context = session.edit->getTransport().getCurrentPlaybackContext())
            fields->setProperty("graphLatencySamples", context->getLatencySamples());
    }
    if (captureOutput) {
        const auto deviceName = te::DeviceManager::getDefaultMidiOutDeviceName(false);
        for (auto* track : te::getAudioTracks(*session.edit)) {
            if (track->itemID.toString() != route) continue;
            auto state = track->getOutput().state.getChildWithName(te::IDs::DEVICE);
            if (state[te::IDs::name].toString() != deviceName) state.setProperty(te::IDs::name, deviceName, nullptr);
            data.getDynamicObject()->setProperty("midiOutputTrack", route);
        }
        outputQueue.read(outputQueue.getNumReady()).forEach([&](int index) {
            const auto& event = outputEvents[(size_t)index];
            if (recentOutput.size() >= (int)outputEvents.size()) recentOutput.remove(0);
            recentOutput.add(object({{"frame", event.frame}, {"size", event.size}, {"status", event.status},
                {"number", event.number}, {"value", event.value}}));
        });
        data.getDynamicObject()->setProperty("midiOutput", recentOutput);
    }
    {
        const juce::ScopedLock guard(publicationLock);
        pendingMetrics = std::move(data);
    }
    notify();
}
void RecordingTestDevice::run() {
    static_assert(std::endian::native == std::endian::little);
    static_assert(offsetof(AudioBlock, samples) == 24 && offsetof(AudioBlock, processingMicros) == 24 + 960*sizeof(float));
    double maximumPublicationMicros = 0;
    do {
        if (audioCapture) audioQueue.read(audioQueue.getNumReady()).forEach([&](int index) {
            const auto& block = audioBlocks[(size_t)index];
            audioCapture->write(reinterpret_cast<const char*>(&block), offsetof(AudioBlock, processingMicros));
            if (timingCapture) {
                timingCapture->write(reinterpret_cast<const char*>(&block.frame), sizeof(block.frame));
                timingCapture->write(reinterpret_cast<const char*>(&block.processingMicros), sizeof(block.processingMicros));
            }
            if (multiAudioCapture) {
                const auto& mblock = multiAudioBlocks[(size_t)index];
                const auto bytes = 32 + (size_t)(480 * configuredOutputChannels) * sizeof(float);
                multiAudioCapture->write(reinterpret_cast<const char*>(&mblock), (std::streamsize)bytes);
            }
            capturedFrames = block.frame + 480;
        });
        juce::var data;
        {
            const juce::ScopedLock guard(publicationLock);
            data.swapWith(pendingMetrics);
        }
        if (data.isObject()) {
            const auto began = juce::Time::getMillisecondCounterHiRes();
            // Publish only after capture bytes are flushed. Python's capture
            // readers may deny delete sharing and make TemporaryFile retry for
            // hundreds of milliseconds; that must never stall the message loop.
            if (audioCapture) {
                audioCapture->flush();
                if (timingCapture) timingCapture->flush();
                if (multiAudioCapture) multiAudioCapture->flush();
                data.getDynamicObject()->setProperty("capturedFrames", capturedFrames);
            }
            data.getDynamicObject()->setProperty("metricsWriterMaxMicros", maximumPublicationMicros);
            juce::TemporaryFile file(metricsFile);
            const auto json = juce::JSON::toString(data);
            bool written = false;
            {
                std::ofstream output(file.getFile().getFullPathName().toWideCharPointer(), std::ios::binary);
                output.write(json.toRawUTF8(), (std::streamsize)json.getNumBytesAsUTF8());
                output.close(); written = !output.fail();
            }
            if (written) file.overwriteTargetFileWithTemporary();
            maximumPublicationMicros = std::max(maximumPublicationMicros,
                (juce::Time::getMillisecondCounterHiRes()-began)*1000);
        }
        const auto nextTrigger = scriptedMidi && scriptClock == ScriptClock::manual
            ? triggerFile.loadFileAsString().trim() : juce::String();
        const auto nextRoute = captureOutput ? routeFile.loadFileAsString().trim() : juce::String();
        {
            const juce::ScopedLock guard(publicationLock);
            pendingTrigger = nextTrigger; pendingRoute = nextRoute;
        }
        if (!threadShouldExit()) wait(20);
    } while (!threadShouldExit() || audioQueue.getNumReady() > 0);
    // All producers stop before shutdown joins us. Close/flush here too, rather
    // than deferring a final filesystem barrier to the message-thread destructor.
    audioCapture.reset();
    multiAudioCapture.reset();
}
}
