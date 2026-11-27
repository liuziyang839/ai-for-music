#pragma once
#include "AnalysisTypes.h"

namespace afm::analysis {
var song(const Audio& rhythm, const Audio& pitched, double first, int numerator, int denominator,
         const File& application, const String& beatModel, const Progress&);
var beatThisCurve(const Audio&, const File&, int numerator, int denominator, const Progress&);
}
