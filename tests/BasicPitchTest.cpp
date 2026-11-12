// The same decoder serves activation regressions and offline tuning requests.
#include "../src/AnalysisTypes.h"
#include <iostream>
#include <set>

using namespace afm::analysis;
namespace {
const Progress quiet=[](double,const String&){};
ModelOutput emptyModel() {
    ModelOutput model;model.frames=110;
    model.notes.resize(110*88);model.onsets.resize(110*88);
    return model;
}
void tone(ModelOutput& model,int pitch,float strength,float onset,int first=10,int end=85) {
    const int p=pitch-21;
    for(int f=first;f<end;++f)model.notes[(size_t)f*88+p]=strength;
    model.onsets[(size_t)first*88+p]=onset;
}
std::set<int> pitchesIn(const var& result) {
    std::set<int> pitches;
    for(const auto& n:*result["notes"].getArray())pitches.insert((int)n["pitch"]);
    return pitches;
}
void check(bool condition,const char* message) {need(condition,message);}
void regression() {
    for(int interval:{12,19,24,28,31,36}) {
        auto model=emptyModel();tone(model,45,.9f,.95f);tone(model,45+interval,.45f,.12f);
        auto raw=PolyphonyOptions{};raw.suppressHarmonics=false;
        check(pitchesIn(polyphony(model,quiet,raw)).size()==2,"Raw decoder must contain the harmonic false positive");
        check(pitchesIn(polyphony(model,quiet))==std::set<int>{45},"Unsupported upper harmonic must be removed");
    }
    {
        auto model=emptyModel();tone(model,45,.9f,.95f);tone(model,57,.45f,.9f);
        check(pitchesIn(polyphony(model,quiet)).size()==2,"An independently attacked octave must survive");
    }
    {
        auto model=emptyModel();tone(model,45,.9f,.95f);tone(model,64,.45f,.9f,35,95);
        check(pitchesIn(polyphony(model,quiet)).size()==2,"A later independent twelfth must survive");
    }
    {
        auto model=emptyModel();tone(model,45,.45f,.95f);tone(model,57,.9f,.1f);
        check(pitchesIn(polyphony(model,quiet)).size()==2,"A stronger upper note must survive");
    }
    {
        auto model=emptyModel();tone(model,45,.9f,.95f);tone(model,52,.45f,.1f);
        check(pitchesIn(polyphony(model,quiet)).size()==2,"Nonharmonic chord tones must survive");
    }
    {
        auto model=emptyModel();tone(model,45,.9f,.95f,5,40);tone(model,57,.45f,.1f,60,100);
        check(pitchesIn(polyphony(model,quiet)).size()==2,"Nonoverlapping notes must survive");
    }
    {
        auto model=emptyModel();tone(model,45,.9f,.95f,10,85);tone(model,57,.45f,.1f,70,100);
        check(pitchesIn(polyphony(model,quiet)).size()==2,"A briefly overlapping harmonic must survive");
    }
    {
        auto model=emptyModel();tone(model,60,.9f,.95f,10,16);
        check(polyphony(model,quiet)["notes"].size()==1,"An independently attacked short musical note must survive");
        auto legacy=PolyphonyOptions{};legacy.minimumNoteFrames=15;
        check(polyphony(model,quiet,legacy)["notes"].size()==0,"Legacy duration must reproduce the short-note loss");
    }
    {
        auto model=emptyModel();tone(model,60,.9f,.95f,10,12);
        check(polyphony(model,quiet)["notes"].size()==0,"A two-frame transient must still be rejected");
    }
    {
        auto model=emptyModel();tone(model,60,.9f,.95f,10,17);tone(model,60,.9f,.95f,26,33);
        check(polyphony(model,quiet)["notes"].size()==2,"Repeated short attacks must remain separate notes");
    }
    check(polyphony(emptyModel(),quiet)["notes"].size()==0,"Silence must remain empty");
    const auto low=polyphonyOptions(0),mid=polyphonyOptions(.5),high=polyphonyOptions(1);
    check(low.onsetThreshold>mid.onsetThreshold&&mid.onsetThreshold>high.onsetThreshold&&
          low.frameThreshold>high.frameThreshold&&low.minimumNoteFrames>high.minimumNoteFrames,
          "Sensitivity must change onset/frame/minimum-duration settings monotonically");
    std::cout<<"PASS harmonic suppression, independent attacks, strength, overlap, duration, silence, sensitivity\n";
}
ModelOutput tensors(const File& file) {
    juce::FileInputStream stream(file);check(stream.openedOk(),"Cannot open tensors");
    char magic[8];check(stream.read(magic,8)==8&&std::memcmp(magic,"AFMBP001",8)==0,"Invalid tensor header");
    ModelOutput model;model.frames=stream.readInt();
    check(model.frames>0&&model.frames<=60000,"Invalid tensor frame count");
    for(auto* data:{&model.notes,&model.onsets}) {
        data->resize((size_t)model.frames*88);
        check(stream.read(data->data(),(int)(data->size()*sizeof(float)))==(int)(data->size()*sizeof(float)),"Truncated tensors");
    }
    return model;
}
}
int main(int argc,char** argv) {
    try {
        if(argc==1){regression();return 0;}
        need(argc==2,"Expected one JSON request path");
        const auto request=juce::JSON::parse(File(String::fromUTF8(argv[1])));
        const auto model=tensors(File(request["tensorFile"].toString()));
        juce::Array<var> results;
        for(const auto& settings:*request["settings"].getArray()) {
            auto options=polyphonyOptions(settings.hasProperty("sensitivity")?(double)settings["sensitivity"]:.5);
            if(settings.hasProperty("onsetThreshold"))options.onsetThreshold=(float)settings["onsetThreshold"];
            if(settings.hasProperty("frameThreshold"))options.frameThreshold=(float)settings["frameThreshold"];
            if(settings.hasProperty("minimumNoteFrames"))options.minimumNoteFrames=(int)settings["minimumNoteFrames"];
            if(settings.hasProperty("independentOnsetThreshold"))options.independentOnsetThreshold=(float)settings["independentOnsetThreshold"];
            if(settings.hasProperty("suppressHarmonics"))options.suppressHarmonics=(bool)settings["suppressHarmonics"];
            results.add(polyphony(model,quiet,options));
        }
        need(File(request["output"].toString()).replaceWithText(juce::JSON::toString(results)),"Cannot write decoded results");
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
