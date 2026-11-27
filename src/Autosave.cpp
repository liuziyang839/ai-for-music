#include "Commands.h"
#include "ProjectRecovery.h"
#include "SampleEditorDSP.h"

namespace afm {
using namespace juce;
var Session::recoveryStatus() const {
    return object({{"enabled", autosaveEnabled}, {"intervalSeconds", autosaveSeconds}, {"versions", autosaveVersions},
        {"pending", recovery && recovery->pending}, {"previousExitUnclean", recovery && recovery->crashed},
        {"writing", recovery && recovery->writing}, {"error", recovery ? recovery->error : String()},
        {"path", recovery ? recovery->snapshot.getFullPathName() : String()},
        {"savedAt", recovery && recovery->snapshot.existsAsFile() ? recovery->snapshot.getLastModificationTime().toMilliseconds() : int64(0)}});
}
void Session::updateAutosave() {
    const juce::MessageManager::ScopedTaskObservation task("autosave.poll");
    if (requestActive || !recovery || !edit) return;
    const ScopedValueSetter<bool> operation(requestActive, true);
    recovery->poll();
    if (recovery->error.isNotEmpty()) { autosavedRevision = -1; autosavedChange = -1; }
    if (!autosaveEnabled || recovery->pending || recovery->writing
        || Time::getMillisecondCounterHiRes() < nextAutosave) return;
    nextAutosave = Time::getMillisecondCounterHiRes() + autosaveSeconds * 1000;
    const auto changed = edit->getTimeOfLastChange().toMilliseconds();
    if ((!projectDirty() && !recovery->edited)
        || (autosavedRevision == revision && autosavedChange == changed)) return;
    try {
        // A plugin state request can lock the plugin's processing mutex. The
        // live path only copies engine state, including current note/parameter
        // edits. Disk I/O and XML serialisation never run on the audio thread.
        if (!edit->getTransport().isPlaying() && !edit->getTransport().isRecording() && !chainPlayback) {
            captureNativeParameterState();
            edit->flushState();
        }
        recovery->write(edit->state.createCopy(), autosaveVersions);
        autosavedRevision = revision;
        autosavedChange = edit->getTimeOfLastChange().toMilliseconds();
    } catch (const std::exception& e) { recovery->error = String::fromUTF8(e.what()); }
    // Retry a failed write on the next interval, even without another edit.
    if (recovery->error.isNotEmpty()) { autosavedRevision = -1; autosavedChange = -1; }
}
var Session::executeRecovery(const String& method, const var& p) {
    if (method == "recovery.status") return recoveryStatus();
    if (method == "autosave.set") {
        require(p.hasProperty("enabled") || p.hasProperty("intervalSeconds") || p.hasProperty("versions"), "Supply autosave settings");
        const bool enabled = p.hasProperty("enabled") ? boolField(p, "enabled") : autosaveEnabled;
        const double seconds = p.hasProperty("intervalSeconds") ? numberField(p, "intervalSeconds", 1, 3600) : autosaveSeconds;
        const auto versions = p.hasProperty("versions") ? integerField(p, "versions", 1, 50) : autosaveVersions;
        auto& preferences = engine.getPropertyStorage().getPropertiesFile();
        preferences.setValue("AFM_AUTOSAVE_ENABLED", enabled);
        preferences.setValue("AFM_AUTOSAVE_SECONDS", seconds);
        preferences.setValue("AFM_AUTOSAVE_VERSIONS", versions);
        require(preferences.saveIfNeeded(), "Cannot save autosave settings");
        autosaveEnabled = enabled; autosaveSeconds = seconds; autosaveVersions = versions;
        nextAutosave = Time::getMillisecondCounterHiRes() + seconds * 1000;
        return recoveryStatus();
    }
    require(recovery && recovery->pending, "No recovery choice is pending");
    const auto choice = stringField(p, "version");
    require(choice == "autosave" || choice == "saved", "Choose autosave or saved");
    require(recovery->snapshot.copyFileTo(recovery->snapshot.getSiblingFile("offered.tracktionedit")), "Cannot retain recovery version");
    if (choice == "autosave") {
        auto xml = XmlDocument::parse(recovery->snapshot);
        require(xml != nullptr, "Autosave is damaged. The last saved version is still available.");
        auto state = ValueTree::fromXml(*xml);
        require(state.hasType(te::IDs::EDIT), "Invalid autosave session");
        // Resolve relative Assets against the original project, not .autosave.
        const auto original = projectFolder.getChildFile("session.tracktionedit");
        sampleEditor::rebuildMissing(state, projectFolder, engine);
        te::Edit::Options options{engine, state, te::ProjectItemID{}};
        options.editFileRetriever = [original] { return original; };
        replaceEdit([&] { return te::Edit::createEdit(std::move(options)); });
        edit->playInStopEnabled = true;
        edit->initialiseAllPlugins();
        restoreNativeParameterState();
        edit->markAsChanged();
    }
    // Neither choice deletes a version. The next explicit save/normal close
    // confirms the working version and clears the recovery snapshot.
    recovery->pending = false;
    nextAutosave = Time::getMillisecondCounterHiRes() + autosaveSeconds * 1000;
    return snapshot();
}
}

#include "ProjectStorage.h"
