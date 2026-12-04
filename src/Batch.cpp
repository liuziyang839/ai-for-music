#include "Commands.h"

// batch.apply runs an ordered list of ordinary edit commands inside the single
// undo transaction that Session::request opens for it. A failing step throws,
// and request() rolls the whole transaction back, so a batch is all-or-nothing.
//
// Later steps can reference earlier results with a string "$ref:<step>.<path>",
// for example "$ref:0.trackId" or "$ref:4.clipIds.1". A string that only
// starts with "$$ref:" is passed through with one "$" removed.

namespace afm {
using namespace juce;
namespace {
constexpr int maxBatchSteps = 20000;

bool batchAllowed(const String& method) {
    static const StringArray allowed{
        "track.add", "track.rename", "track.color", "track.gain", "track.pan", "track.mute",
        "plugin.load", "plugin.builtin", "preset.apply",
        "marker.set", "tempo.set", "project.key", "harmony.replace",
        "audio.import", "clip.duplicate", "clip.move", "clip.resize", "clip.rename", "clip.audio_set",
        "clip.delete", "clip.mute", "clip.normalize", "warp.enable",
        "midi.add", "midi.set_notes", "midi.channel_set", "midi.logical",
        "track.delete", "track.duplicate",
        "pattern.save", "pattern.lane_set", "pattern.place",
        "drum.pad_set"};
    return allowed.contains(method);
}

var lookupPath(const var& root, const StringArray& path, int first) {
    var value = root;
    for (int i = first; i < path.size(); ++i) {
        const auto& part = path[i];
        if (value.isArray()) {
            require(part.containsOnly("0123456789"), "Batch reference index must be numeric: " + part);
            const int index = part.getIntValue();
            require(index >= 0 && index < value.size(), "Batch reference index out of range: " + part);
            value = value[index];
        } else {
            require(value.isObject() && value.hasProperty(Identifier(part)), "Batch reference field missing: " + part);
            value = value[Identifier(part)];
        }
    }
    return value;
}

var resolveRefs(const var& value, const Array<var>& results) {
    if (value.isString()) {
        const auto text = value.toString();
        if (text.startsWith("$$ref:")) return text.substring(1);
        if (!text.startsWith("$ref:")) return value;
        const auto path = StringArray::fromTokens(text.substring(5), ".", "");
        require(path.size() >= 1 && path[0].containsOnly("0123456789") && path[0].isNotEmpty(),
            "Batch reference must name an earlier step: " + text);
        const int step = path[0].getIntValue();
        require(step >= 0 && step < results.size(), "Batch reference must name an earlier step: " + text);
        return lookupPath(results[step], path, 1);
    }
    if (value.isArray()) {
        Array<var> copy;
        for (const auto& item : *value.getArray()) copy.add(resolveRefs(item, results));
        return copy;
    }
    if (auto* object = value.getDynamicObject()) {
        auto copy = new DynamicObject();
        for (const auto& property : object->getProperties())
            copy->setProperty(property.name, resolveRefs(property.value, results));
        return var(copy);
    }
    return value;
}
}

var Session::executeBatch(const var& p) {
    const auto* steps = p["steps"].getArray();
    require(steps != nullptr && !steps->isEmpty() && steps->size() <= maxBatchSteps,
        "steps must be an array of 1 to 20000 commands");
    require(!edit->getTransport().isRecording(), "Stop recording before applying a batch");
    // Validate the whole list before the first mutation.
    for (int index = 0; index < steps->size(); ++index) {
        const auto& step = (*steps)[index];
        require(step.isObject() && step["method"].isString(), "Batch step " + String(index) + " needs a method");
        const auto method = step["method"].toString();
        require(batchAllowed(method), "Batch step " + String(index) + ": " + method + " is not allowed in batch.apply");
        require(!step.hasProperty("params") || step["params"].isObject(),
            "Batch step " + String(index) + ": params must be an object");
    }
    // results: true (default) returns every result, false none, and an array of
    // step indices returns {"<index>": result} for just those steps.
    const auto* selected = p["results"].getArray();
    const bool keepResults = selected == nullptr && (!p.hasProperty("results") || boolField(p, "results"));
    Array<var> results;
    for (int index = 0; index < steps->size(); ++index) {
        const auto& step = (*steps)[index];
        const auto method = step["method"].toString();
        try {
            const auto params = step.hasProperty("params") ? resolveRefs(step["params"], results) : var(new DynamicObject());
            results.add(execute(method, params));
        } catch (const std::exception& error) {
            throw std::runtime_error(("Batch step " + String(index) + " (" + method + "): ").toStdString() + error.what());
        }
    }
    auto summary = object({{"count", steps->size()}});
    if (keepResults) summary.getDynamicObject()->setProperty("results", results);
    if (selected != nullptr) {
        auto picked = new DynamicObject();
        for (const auto& item : *selected) {
            require(item.isInt() || item.isInt64(), "results must list step indices");
            const int index = (int)item;
            require(index >= 0 && index < results.size(), "results index out of range");
            picked->setProperty(Identifier(String(index)), results[index]);
        }
        summary.getDynamicObject()->setProperty("results", var(picked));
    }
    return summary;
}
}
