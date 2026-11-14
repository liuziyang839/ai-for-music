#pragma once
#include "AiPlayerEngine.h"
#include "Session.h"

namespace afm {
inline const juce::Identifier playerType("AFM_PLAYER");
inline const juce::Identifier playerBarType("AFM_PLAYER_BAR");
inline constexpr auto playerNoteBar = "AFM_PLAYER_BAR_START";

struct PlayerSettings {
    players::Parameters engine;
    String grooveTrackId, grooveId, kickTrackId;
    double grooveAmount = 1;
};
PlayerSettings readPlayerSettings(juce::ValueTree);
var playerSettingsSnapshot(const PlayerSettings&);
var playerSnapshot(const te::Clip&);

class AiPlayers {
public:
    explicit AiPlayers(Session&);
    ~AiPlayers();
    var command(const String&, const var&);
    void refresh(juce::UndoManager*);
    bool finishGesture(bool cancel = false);
    bool hasGesture() const { return gesture.has_value(); }
    bool hasPlayers = false;
private:
    Session& session;
    struct SavedPlayer { juce::ValueTree settings, sequence; };
    using SavedPlayers = std::map<String, SavedPlayer>;
    struct Gesture { String id, clipId; SavedPlayers before; };
    std::optional<Gesture> gesture;
    std::set<String> completedGestures;
    SavedPlayers capture() const;
    void restore(const SavedPlayers&);
    var setLive(const var&);
    var list() const;
    var summary(te::MidiClip&) const;
    struct Stats { juce::Array<var> updatedBars; double generationMs = 0, publicationMs = 0; String harmonySource, warning; };
    std::map<String, Stats> statistics;
    std::map<String, std::pair<String, players::Groove>> referenceGrooves;
};
}
