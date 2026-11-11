#pragma once
#include "Session.h"

namespace afm {
struct AutomationTarget;
inline constexpr auto vcaEnvelopeType = "afm_vca_envelope";
inline constexpr auto vcaGainType = "afm_vca_gain";
void registerVcaEnvelopes(te::Engine&);
void refreshVcaControls(te::Edit&);
void syncVcaMuteSolo(te::Edit&);
void removeVcaReferences(te::AudioTrack&);
void describeVca(te::AudioTrack&, var&);
void addVcaAutomationTargets(te::AudioTrack&, std::vector<AutomationTarget>&);
void releaseVcaEnvelopeReadModes(te::AudioTrack&);
var vcaEffectiveGains(te::Edit&);
var vcaGainLimits(te::Edit&);
int vcaGainInitialisations(te::Edit&);
}
