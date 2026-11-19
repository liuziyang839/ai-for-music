#include "ProjectRecovery.h"
#include "Session.h"
#include "ProjectLibrary.h"
#include "ProjectHistory.h"

namespace afm {
using namespace juce;
ProjectRecovery::ProjectRecovery(const File& project)
    : snapshot(project.getChildFile(".autosave/recovery.tracktionedit")),
      marker(project.getChildFile(".autosave/active")),
      lock(projectHub::lockName(project)) {
    // JUCE uses an existence check for enter(0). A short wait also lets the
    // Windows message thread acquire a mutex it already holds during publication.
    require(lock.enter(1), "This project is already open in another host");
    require(marker.getParentDirectory().createDirectory().wasOk(), "Cannot create recovery directory");
    crashed = marker.existsAsFile();
    pending = crashed && snapshot.existsAsFile()
        && snapshot.getLastModificationTime() > project.getChildFile("session.tracktionedit").getLastModificationTime()
        && snapshot.getLastModificationTime() > project.getChildFile("project.aimusic").getLastModificationTime();
    require(marker.replaceWithText(String(Time::currentTimeMillis())), "Cannot write project crash marker");
}
ProjectRecovery::~ProjectRecovery() {
    wait();
    // Keep the marker if the user has not chosen a version, including a normal quit.
    if (!pending) marker.deleteFile();
    lock.exit();
}
void ProjectRecovery::poll() {
    if (writing && worker.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        error = worker.get();
        writing = false;
        if (error.isNotEmpty()) lastSnapshot = {};
    }
}
void ProjectRecovery::wait() {
    if (writing) { error = worker.get(); writing = false; if (error.isNotEmpty()) lastSnapshot = {}; }
}
void ProjectRecovery::write(ValueTree state, int historyLimit) {
    require(!writing && !pending, "Recovery snapshot is busy");
    // flushState can schedule a delayed change notification even when no
    // musical data changed. Ignore that bookkeeping timestamp when deduplicating.
    state.removeProperty("lastSignificantChange", nullptr);
    if (lastSnapshot.isValid() && state.isEquivalentTo(lastSnapshot)) return;
    lastSnapshot = state;
    writing = true;
    worker = std::async(std::launch::async, [state = std::move(state), destination = snapshot, historyLimit] {
        try {
            TemporaryFile temporary(destination);
            auto xml = state.createXml();
            if (!xml || !xml->writeTo(temporary.getFile()) || !temporary.overwriteTargetFileWithTemporary())
                return String("Cannot write autosave. Check free disk space and project permissions.");
            projectHub::saveVersion(destination.getParentDirectory().getParentDirectory(), destination, true, historyLimit);
            return String();
        } catch (const std::exception& e) { return String::fromUTF8(e.what()); }
    });
}
void ProjectRecovery::saved() {
    wait();
    edited = false;
    lastSnapshot = {};
    // Saving is the explicit confirmation after a recovery choice. Until then
    // even the unselected version stays on disk.
    snapshot.deleteFile();
    snapshot.getSiblingFile("offered.tracktionedit").deleteFile();
}
}
