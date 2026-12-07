#pragma once
#include "Session.h"

namespace afm {
// Audio clip edits the arranger offers beside split / trim / fades (as Logic and Cubase do):
//  clip.slip {clipId, deltaBeats}             moves the audio inside the clip's window (the clip stays put; fades stay
//                                              at its edges). Not for warped clips.
//  clip.stretch {clipId, startBeat, lengthBeats} time-stretches the whole clip to a new length (pitch kept): the speed,
//                                              fades and gain envelope scale with it. Not for warped / tempo-following clips.
//  clip.repeat {clipId, count}                copies the clip count times (1..64) straight after itself; one undo step.
//  audio.silence_detect {clipId, thresholdDb, minSilenceMs, preMs, postMs, minRegionMs}
//                                              read-only: the clip's sounding regions [[startBeat, endBeat]] (timeline beats).
//  clip.strip_silence {... same, fadeMs}       splits the clip around those regions and removes the silent pieces;
//                                              new cut edges get short fades. One undo step.
bool handlesAudioClipEdit(const String& method);
var executeAudioClipEdit(Session&, const String& method, const var& params);
}
