#pragma once
#include "AiPlayers.h"

namespace afm {
struct PlayerInput {
    std::vector<players::Bar> bars;
    String harmonySource;
    String warning;
};
PlayerInput playerInput(Session&, const PlayerSettings&, double first, double last,
    std::map<String, std::pair<String, players::Groove>>& referenceGrooves);
void validatePlayerReferences(Session&, const PlayerSettings&, const String& ownerId = {}, const String& clipId = {});
std::vector<te::MidiClip*> orderedPlayerClips(Session&);
}
