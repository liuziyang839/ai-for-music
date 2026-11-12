// Native adaptation of Spotify Basic Pitch v0.4.0 note creation, Apache-2.0.
// See third_party/inference/Basic-Pitch-NOTICE.txt and docs/audio-analysis.md.
#include "AnalysisTypes.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace afm::analysis {
namespace {
constexpr int pitches=88,energyTolerance=11;
double frameTime(int frame) {
    constexpr double hop=256./22050.;
    constexpr double correction=hop*(172.-43844./256.)+.0018;
    return frame*hop-correction*std::floor(frame/172.);
}
}
PolyphonyOptions polyphonyOptions(double sensitivity) {
    need(std::isfinite(sensitivity)&&sensitivity>=0&&sensitivity<=1,"Sensitivity must be 0..1");
    PolyphonyOptions options;
    const auto delta=(float)(sensitivity-.5);
    options.onsetThreshold-=delta*.4f;
    options.frameThreshold-=delta*.3f;
    options.minimumNoteFrames=std::max(3,(int)std::lround(options.minimumNoteFrames-delta*12));
    return options;
}
var polyphony(const ModelOutput& model,const Progress& progress,const PolyphonyOptions& options) {
    const auto onsetThreshold=options.onsetThreshold,frameThreshold=options.frameThreshold;
    const auto minLength=options.minimumNoteFrames;
    const int count=model.frames;
    need(model.notes.size()==(size_t)count*pitches&&model.onsets.size()==model.notes.size(),"Invalid note activations");
    std::vector<float> onsets=model.onsets,remaining=model.notes,difference(model.notes.size());
    float maximumDifference=0,maximumOnset=0;
    for(int f=0;f<count;++f)for(int p=0;p<pitches;++p) {
        const auto i=(size_t)f*pitches+p;maximumOnset=std::max(maximumOnset,onsets[i]);
        if(f>=2) {
            difference[i]=std::max(0.f,std::min(model.notes[i]-model.notes[i-pitches],model.notes[i]-model.notes[i-2*pitches]));
            maximumDifference=std::max(maximumDifference,difference[i]);
        }
    }
    if(maximumDifference>0)for(size_t i=0;i<onsets.size();++i)
        onsets[i]=std::max(onsets[i],maximumOnset*difference[i]/maximumDifference);
    const auto clear=[&](int frame,int pitch) {
        for(int p=std::max(0,pitch-1);p<=std::min(pitches-1,pitch+1);++p)
            remaining[(size_t)frame*pitches+p]=0;
    };
    std::vector<Note> notes;
    struct Evidence {int begin,end;double amplitude;};
    std::vector<Evidence> evidence;
    const auto emit=[&](int begin,int end,int pitch) {
        if(end-begin<=minLength)return;
        double amplitude=0;
        for(int f=begin;f<end;++f)amplitude+=model.notes[(size_t)f*pitches+pitch];
        amplitude/=end-begin;
        notes.push_back({std::max(0.,frameTime(begin)),frameTime(end),pitch+21,
            std::clamp((int)std::nearbyint(127*amplitude),1,127)});
        evidence.push_back({begin,end,amplitude});
    };
    // Process strict onset peaks backwards, including repeated notes. Clearing
    // adjacent pitch bins prevents residual tuning energy creating extra notes.
    for(int f=count-2;f>=1;--f) {
        if(f%128==0)progress(.86+.07*(count-f)/std::max(1,count),"Decoding polyphonic onsets");
        for(int p=pitches-1;p>=0;--p) {
            const auto at=(size_t)f*pitches+p;
            if(onsets[at]<onsetThreshold||onsets[at]<=onsets[at-pitches]||onsets[at]<=onsets[at+pitches])continue;
            int end=f+1,quiet=0;
            while(end<count-1&&quiet<energyTolerance) {
                quiet=remaining[(size_t)end*pitches+p]<frameThreshold?quiet+1:0;++end;
            }
            end-=quiet;
            if(end-f<=minLength)continue;
            for(int j=f;j<end;++j)clear(j,p);
            emit(f,end,p);
        }
    }
    // Official residual-energy (Melodia) pass also recovers notes whose onset
    // activation is weak. Keep its endpoint/quiet-frame conventions unchanged.
    int iteration=0;
    while(!remaining.empty()) {
        const auto maximum=std::max_element(remaining.begin(),remaining.end());
        if(*maximum<=frameThreshold)break;
        if(++iteration%16==1)progress(.96,"Decoding residual polyphonic energy");
        const auto at=(int)(maximum-remaining.begin());const int mid=at/pitches,p=at%pitches;
        *maximum=0;
        int f=mid+1,quiet=0;
        while(f<count-1&&quiet<energyTolerance) {
            quiet=remaining[(size_t)f*pitches+p]<frameThreshold?quiet+1:0;clear(f,p);++f;
        }
        const int end=f-1-quiet;
        f=mid-1;quiet=0;
        while(f>0&&quiet<energyTolerance) {
            quiet=remaining[(size_t)f*pitches+p]<frameThreshold?quiet+1:0;clear(f,p);--f;
        }
        emit(f+1+quiet,end,p);
    }
    const auto order=[](const auto&a,const auto&b){return a.start==b.start?(a.pitch==b.pitch?a.end<b.end:a.pitch<b.pitch):a.start<b.start;};
    auto rawNotes=notes;
    int suppressed=0;
    if(options.suppressHarmonics) {
        std::vector<size_t> strongest(notes.size());std::iota(strongest.begin(),strongest.end(),0);
        std::stable_sort(strongest.begin(),strongest.end(),[&](size_t a,size_t b){return evidence[a].amplitude>evidence[b].amplitude;});
        std::vector<size_t> retained;
        for(const auto candidate:strongest) {
            if(retained.size()%32==0)progress(.98,"Suppressing unsupported harmonics");
            const auto& event=notes[candidate];const auto& support=evidence[candidate];
            float attack=0;
            // Only the model's onset head counts here. The frame-difference
            // onsets above can rise for every partial of the same source note.
            for(int f=std::max(0,support.begin-3);f<std::min(count,support.begin+4);++f)
                attack=std::max(attack,model.onsets[(size_t)f*pitches+event.pitch-21]);
            bool harmonic=false;
            if(attack<options.independentOnsetThreshold)for(const auto lower:retained) {
                const auto& fundamental=notes[lower];const int interval=event.pitch-fundamental.pitch;
                if(interval!=12&&interval!=19&&interval!=24&&interval!=28&&interval!=31&&interval!=34&&interval!=36)continue;
                const int begin=std::max(support.begin,evidence[lower].begin),end=std::min(support.end,evidence[lower].end);
                if(end-begin<.7*(support.end-support.begin))continue;
                double upperEnergy=0,lowerEnergy=0;
                for(int f=begin;f<end;++f) {
                    upperEnergy+=model.notes[(size_t)f*pitches+event.pitch-21];
                    lowerEnergy+=model.notes[(size_t)f*pitches+fundamental.pitch-21];
                }
                if(upperEnergy<lowerEnergy*options.harmonicRatio){harmonic=true;break;}
            }
            if(harmonic)++suppressed;else retained.push_back(candidate);
        }
        std::vector<Note> filtered;filtered.reserve(retained.size());
        for(const auto index:retained)filtered.push_back(notes[index]);
        notes=std::move(filtered);
    }
    std::sort(notes.begin(),notes.end(),order);
    progress(.99,"Polyphonic transcription complete");
    auto result=notesResult(notes);
    result.getDynamicObject()->setProperty("pitchBends",juce::Array<var>{});
    result.getDynamicObject()->setProperty("decoder","basic-pitch-0.4.0/onsets+melodia/harmonic-filter-1");
    result.getDynamicObject()->setProperty("suppressedHarmonics",suppressed);
    result.getDynamicObject()->setProperty("decoderSettings",record({{"onsetThreshold",onsetThreshold},
        {"frameThreshold",frameThreshold},{"minimumNoteFrames",minLength},
        {"minimumNoteMilliseconds",minLength*256000./22050.},{"independentOnsetThreshold",options.independentOnsetThreshold},
        {"harmonicRatio",options.harmonicRatio},{"harmonicOverlap",.7}}));
    if(options.captureRawNotes) {
        std::sort(rawNotes.begin(),rawNotes.end(),order);
        result.getDynamicObject()->setProperty("rawNotes",notesResult(rawNotes)["notes"]);
    }
    return result;
}
}
