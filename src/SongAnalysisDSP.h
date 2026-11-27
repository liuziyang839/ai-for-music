#pragma once
#include "AnalysisTypes.h"

namespace afm::analysis {
inline constexpr auto defaultSongChordModel = "chordino";
var song(const Audio& rhythm, const Audio& pitched, const Audio& nativeChordAudio, double first,
         int numerator, int denominator, const File& application, const String& beatModel,
         const String& chordModel, const Progress&);
juce::Array<var> chordinoChords(const Audio&, double first, const Progress&);
var beatThisCurve(const Audio&, const File&, int numerator, int denominator, const Progress&);
}
