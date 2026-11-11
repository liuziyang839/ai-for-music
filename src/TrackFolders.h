#pragma once
#include "Session.h"
namespace afm {
String folderParent(const te::AudioTrack&);
juce::Array<te::AudioTrack*> folderMembers(te::AudioTrack&, bool recursive = true);
void syncFolderControls(te::Edit&);
void setFolderMuteSolo(te::AudioTrack&, bool enabled, bool solo);
void setFolderColour(te::AudioTrack&, juce::Colour);
void describeFolder(te::AudioTrack&, var&);
bool insideSummingFolder(te::AudioTrack&);
}
