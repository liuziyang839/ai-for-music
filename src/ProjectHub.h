#pragma once

#include "Session.h"

namespace afm::projectHub {

juce::File manifestAt(const juce::File&);
juce::File absolutePath(const var&, const char* field);
var readManifest(const juce::File&);
juce::ValueTree readEdit(const juce::File&);
void writeJson(const juce::File&, const var&);
juce::String lockName(const juce::File& folder);
juce::File lastProject(const juce::File& workspace);
void recordOpen(const juce::File& workspace, const juce::File& manifest, const String& error = {});
void writeMetadata(const juce::File&, const te::Edit&);
var metadata(const juce::File&);
bool handles(const String&);
var command(Session&, const String&, const var&);

struct UnsavedChanges : std::runtime_error {
    explicit UnsavedChanges(String name) : std::runtime_error("unsaved_changes"), projectName(std::move(name)) {}
    String projectName;
};

} // namespace afm::projectHub
