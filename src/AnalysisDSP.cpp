#include "AnalysisTypes.h"
#include "AudioTransients.h"
#include "SyntheticDrums.h"
#include <array>
#include <numeric>
#include <complex>
#include <map>

namespace afm::analysis {
namespace {
constexpr double pi = juce::MathConstants<double>::pi;
double energy(const Audio& a, double from, double seconds) {
    const int first = std::clamp((int)(from*a.rate),0,(int)a.samples.size());
    const int end = std::clamp((int)((from+seconds)*a.rate),first,(int)a.samples.size());
    double sum=0; for(int i=first;i<end;++i) sum+=a.samples[(size_t)i]*a.samples[(size_t)i];
    return sum/std::max(1,end-first);
}
std::vector<float> spectrum(const Audio& a, int first, int order) {
    const int n=1<<order; std::vector<float> values((size_t)n*2,0);
    for(int i=0;i<n;++i) if(first+i>=0 && first+i<(int)a.samples.size())
        values[(size_t)i]=a.samples[(size_t)(first+i)]*(float)(.5-.5*std::cos(2*pi*i/(n-1)));
    juce::dsp::FFT fft(order); fft.performFrequencyOnlyForwardTransform(values.data());
    values.resize((size_t)n/2+1); return values;
}
double median(std::vector<double> values) {
    if(values.empty()) return 0;
    std::sort(values.begin(),values.end()); return values[values.size()/2];
}
}
Audio readAudio(const File& file, double first, double end, const Progress& progress) {
    juce::AudioFormatManager formats; formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    need(reader && reader->numChannels>0 && reader->numChannels<=8,"Cannot decode analysis audio");
    if(end<0) end=reader->lengthInSamples/reader->sampleRate;
    need(std::isfinite(first)&&std::isfinite(end)&&first>=0&&end>first&&end<=reader->lengthInSamples/reader->sampleRate+.0001&&end-first<=600,
        "Analysis range must contain 0..600 seconds of available audio");
    const auto start=(juce::int64)std::llround(first*reader->sampleRate);
    const int count=(int)std::min<juce::int64>(reader->lengthInSamples-start,(juce::int64)std::llround((end-first)*reader->sampleRate));
    // Decode in bounded blocks; CPU and allocations belong to the worker only.
    std::vector<float> mono((size_t)count); juce::AudioBuffer<float> block((int)reader->numChannels,16384);
    for(int pos=0;pos<count;pos+=block.getNumSamples()) {
        progress(.01+.07*pos/std::max(1,count),"Decoding audio");
        const int n=std::min(count-pos,block.getNumSamples());
        need(reader->read(&block,0,n,start+pos,true,true),"Cannot read analysis audio");
        for(int i=0;i<n;++i) { double x=0; for(int ch=0;ch<block.getNumChannels();++ch)x+=block.getSample(ch,i);
            need(std::isfinite(x),"Audio contains non-finite samples"); mono[(size_t)(pos+i)]=(float)(x/block.getNumChannels()); }
    }
    Audio result; const auto ratio=reader->sampleRate/result.rate;
    result.samples.resize((size_t)std::llround(count/ratio));
    // Windowed sinc, with an anti-alias cutoff when downsampling.
    constexpr int radius=24; const double cutoff=std::min(1.,1./ratio)*.94;
    for(size_t i=0;i<result.samples.size();++i) {
        if((i&16383)==0)progress(.08+.07*i/std::max<size_t>(1,result.samples.size()),"Resampling audio");
        const double position=i*ratio; const int center=(int)position; double sum=0,weight=0;
        for(int j=center-radius+1;j<=center+radius;++j) if(j>=0&&j<count) {
            const double d=position-j,z=pi*d*cutoff;
            const double w=(std::abs(z)<1e-10?1:std::sin(z)/z)*(.5+.5*std::cos(pi*d/radius))*cutoff;
            sum+=mono[(size_t)j]*w;weight+=w;
        }
        result.samples[i]=(float)(sum/std::max(1e-12,weight));
    }
    need(!result.samples.empty(),"Analysis audio is empty"); return result;
}
std::vector<Onset> transients(const File& file,double first,double end,double rate,const Progress& progress) {
    TransientAnalysis detector; std::vector<Onset> result;
    for(double from=first;from<end;from+=8) {
        var state;
        do { progress(.15+.12*(from-first)/std::max(.001,end-first),"Detecting transients");
            state=detector.inspect(file,rate,(juce::int64)std::llround(from*rate),(juce::int64)std::llround(std::min(end,from+8)*rate),.7,45);
            if(state["status"].toString()!="ready") juce::Thread::sleep(3);
        }while(state["status"].toString()!="ready");
        if(auto* list=state["markers"].getArray())for(const auto& row:*list) {
            const double at=(double)row["sourceSeconds"]-first;
            if(result.empty()||at-result.back().seconds>.03)result.push_back({at,(double)row["strength"]});
        }
    }
    return result;
}
var notesResult(const std::vector<Note>& notes) {
    juce::Array<var> rows; for(const auto& n:notes) rows.add(record({{"startSeconds",n.start},{"endSeconds",n.end},{"pitch",n.pitch},{"velocity",n.velocity}}));
    return record({{"notes",rows}});
}
var melody(const Audio& audio,const std::vector<Onset>& attacks,bool bends,const Progress& progress) {
    // pYIN: CMNDF troughs, beta(2,18) threshold integration and a bounded
    // voiced/unvoiced Viterbi path. Continuous trough estimates are kept for bends.
    constexpr int n=2048,hop=220,minLag=22,maxLag=500,lo=36,hi=96,states=hi-lo+2,unvoiced=states-1;
    const int frames=1+(int)audio.samples.size()/hop;
    std::vector<std::array<float,states>> probability((size_t)frames),pitch((size_t)frames);
    std::vector<double> rms((size_t)frames),thresholds(100);
    for(int k=0;k<100;++k) {const double x=(k+.5)/100.;thresholds[(size_t)k]=x*std::pow(1-x,17);}
    const double betaSum=std::accumulate(thresholds.begin(),thresholds.end(),0.);
    juce::dsp::FFT fft(12); std::vector<float> data(8192),inverse(8192); std::vector<double> sums(n+1),difference(maxLag+1);
    double maxRms=0;
    for(int f=0;f<frames;++f) {
        if(f%16==0)progress(.28+.42*f/frames,"Tracking probabilistic pitch");
        const int first=f*hop-n/2; std::fill(data.begin(),data.end(),0); sums[0]=0;
        for(int j=0;j<n;++j) {const int at=first+j; const float v=at>=0&&at<(int)audio.samples.size()?audio.samples[(size_t)at]:0;
            data[(size_t)j*2]=v;sums[(size_t)j+1]=sums[(size_t)j]+v*v;}
        rms[(size_t)f]=std::sqrt(sums[n]/n);maxRms=std::max(maxRms,rms[(size_t)f]);
        fft.perform(reinterpret_cast<juce::dsp::Complex<float>*>(data.data()),reinterpret_cast<juce::dsp::Complex<float>*>(inverse.data()),false);
        for(int j=0;j<4096;++j){data[(size_t)j*2]=inverse[(size_t)j*2]*inverse[(size_t)j*2]+inverse[(size_t)j*2+1]*inverse[(size_t)j*2+1];data[(size_t)j*2+1]=0;}
        fft.perform(reinterpret_cast<juce::dsp::Complex<float>*>(data.data()),reinterpret_cast<juce::dsp::Complex<float>*>(inverse.data()),true);
        double cumulative=0;difference[0]=1;
        for(int lag=1;lag<=maxLag;++lag){const double d=std::max(0.,(sums[n-lag]+sums[n]-sums[lag]-2*inverse[(size_t)lag*2])/(n-lag));cumulative+=d;difference[(size_t)lag]=cumulative>1e-16?d*lag/cumulative:1;}
        std::vector<int> troughs;for(int lag=minLag;lag<maxLag;++lag)if(difference[(size_t)lag]<difference[(size_t)lag-1]&&difference[(size_t)lag]<=difference[(size_t)lag+1])troughs.push_back(lag);
        std::array<double,states> weights{},weightedPitch{};double voiced=0;
        for(int k=0;k<100;++k){int chosen=0;for(int lag:troughs)if(difference[(size_t)lag]<(k+.5)/100.){chosen=lag;break;}if(!chosen)continue;
            const double denominator=difference[(size_t)chosen-1]-2*difference[(size_t)chosen]+difference[(size_t)chosen+1];
            const double delta=std::abs(denominator)>1e-12?.5*(difference[(size_t)chosen-1]-difference[(size_t)chosen+1])/denominator:0;
            const double value=69+12*std::log2(audio.rate/(chosen+std::clamp(delta,-.5,.5))/440);
            const int state=(int)std::llround(value)-lo;if(state<0||state>=unvoiced)continue;
            const double w=thresholds[(size_t)k]/betaSum;weights[(size_t)state]+=w;weightedPitch[(size_t)state]+=w*value;voiced+=w;}
        for(int s=0;s<unvoiced;++s){probability[(size_t)f][(size_t)s]=(float)std::max(1e-8,weights[(size_t)s]);pitch[(size_t)f][(size_t)s]=(float)(weights[(size_t)s]>0?weightedPitch[(size_t)s]/weights[(size_t)s]:s+lo);}
        probability[(size_t)f][unvoiced]=(float)std::max(.002,1-voiced);
    }
    std::array<double,states> prev{},next{};prev.fill(1e9);prev[unvoiced]=0;
    std::vector<std::array<unsigned char,states>> back((size_t)frames);
    for(int f=0;f<frames;++f){
        const bool quiet=rms[(size_t)f]<std::max(.0003,maxRms*.055);
        for(int s=0;s<states;++s){double best=1e100;int from=unvoiced;
            for(int p=0;p<states;++p){if(s!=unvoiced&&p!=unvoiced&&std::abs(s-p)>12)continue;
                const double transition=s==p?0:(s==unvoiced||p==unvoiced?2.5:1.6+.28*std::abs(s-p));
                if(prev[(size_t)p]+transition<best){best=prev[(size_t)p]+transition;from=p;}}
            const double likelihood=quiet?(s==unvoiced?.999:1e-8):probability[(size_t)f][(size_t)s];
            next[(size_t)s]=best-std::log(std::max(1e-12,likelihood));back[(size_t)f][(size_t)s]=(unsigned char)from;}
        prev=next;
    }
    std::vector<int> path((size_t)frames);int state=(int)(std::min_element(prev.begin(),prev.end())-prev.begin());
    for(int f=frames-1;f>=0;--f){path[(size_t)f]=state;state=back[(size_t)f][(size_t)state];}
    // Median stable pitch removes +/- one-bin vibrato, while transients preserve
    // repeated attacks. Short isolated excursions never create extra notes.
    auto smooth=path;for(int f=2;f+2<frames;++f){std::array<int,5>w;for(int k=0;k<5;++k)w[(size_t)k]=path[(size_t)(f+k-2)];std::sort(w.begin(),w.end());smooth[(size_t)f]=w[2];}
    std::vector<Note> notes;juce::Array<var>bendRows;
    for(int f=0;f<frames;) {
        const int start=f,s=smooth[(size_t)f];while(f<frames&&smooth[(size_t)f]==s)++f;
        if(s==unvoiced||(f-start)*hop/audio.rate<.065)continue;
        double begin=start*hop/audio.rate,end=std::min(audio.seconds(),f*hop/audio.rate);
        for(const auto& onset:attacks)if(std::abs(onset.seconds-begin)<.060){begin=onset.seconds;break;}
        std::vector<double> cuts{begin};for(const auto& onset:attacks)if(onset.seconds>begin+.10&&onset.seconds<end-.07&&onset.strength>.18)cuts.push_back(onset.seconds);
        cuts.push_back(end);
        for(size_t k=1;k<cuts.size();++k)notes.push_back({cuts[k-1],cuts[k],s+lo,std::clamp((int)(100*std::sqrt(energy(audio,cuts[k-1],.08)/std::max(1e-12,maxRms*maxRms))),30,127)});
        if(bends)for(int j=start;j<f;j+=2){const double offset=pitch[(size_t)j][(size_t)s]-(s+lo);bendRows.add(record({{"seconds",j*hop/audio.rate},{"value",std::clamp((int)std::llround(8192+offset*4096),0,16383)}}));}
    }
    progress(.99,"Melody complete");auto result=notesResult(notes);result.getDynamicObject()->setProperty("pitchBends",bendRows);result.getDynamicObject()->setProperty("bendRangeSemitones",2);return result;
}
namespace {
using Features=std::array<double,120>;
Features bands(const Audio& a,double time,int order=10) {
    // Centre the first window on the attack: starting a Hann window at the
    // onset almost erases a short closed hat underneath a long kick.
    const int n=1<<order;
    Features result{};for(int frame=0;frame<3;++frame){const auto bins=spectrum(a,(int)((time+(order==9?.004:.008)+frame*(order==9?.012:.020))*a.rate)-n/2,order);
        for(size_t i=1;i<bins.size();++i){const double hz=i*a.rate/n;int band=(int)(std::log2(std::max(35.,hz)/35)*5);band=std::clamp(band,0,39);result[(size_t)band+frame*40]+=bins[i]*bins[i]/3.;}}
    return result;
}
Features attackBands(const Audio& a,double time,int order=10) {
    auto result=bands(a,time,order);auto background=bands(a,time-.060,order);
    if(order==9)for(double lag:{.04,.08}) {
        const auto previous=bands(a,time-lag,order);
        for(size_t b=0;b<result.size();++b)background[b]=std::max(background[b],previous[b]);
    }
    for(size_t b=0;b<result.size();++b)result[b]=std::max(0.,result[b]-background[b]);
    return result;
}
int drumClass(int note){return note==36?0:note==38||note==40?1:note==42||note==44||note==46?2:3;}
std::vector<Onset> bandOnsets(const Audio& audio,const std::vector<Onset>& existing,const Progress& progress) {
    // Independent spectral novelty prevents a low-frequency kick from setting
    // the threshold for a quiet simultaneous hat. Suppression is per band.
    constexpr int hop=44,n=512;
    const int count=1+(int)audio.samples.size()/hop;
    std::array<std::vector<double>,7> flux;
    for(auto& band:flux)band.resize((size_t)count);
    std::vector<float> previous(n/2+1);
    for(int f=0;f<count;++f) {
        if(f%256==0)progress(.28+.06*f/count,"Detecting multiband spectral onsets");
        const auto bins=spectrum(audio,f*hop-n/2,9);
        for(size_t k=1;k<bins.size();++k) {
            const double hz=k*audio.rate/n;
            if(hz>10000)continue;
            const int band=hz<150?0:hz<350?1:hz<700?2:hz<1400?3:hz<2800?4:hz<5600?5:6;
            const double rise=std::max(0.,(double)bins[k]-previous[k]);
            flux[(size_t)band][(size_t)f]+=rise*rise;
        }
        previous=bins;
    }
    std::vector<Onset> result=existing;
    for(size_t bandIndex=0;bandIndex<flux.size();++bandIndex) {
        auto& band=flux[bandIndex];
        for(auto& value:band)value=std::sqrt(value);
        const double maximum=*std::max_element(band.begin(),band.end());
        int last=-10000;
        for(int f=2;f+2<count;++f) {
            if(band[(size_t)f]<=band[(size_t)f-1]||band[(size_t)f]<band[(size_t)f+1])continue;
            std::vector<double> local;
            for(int j=std::max(0,f-50);j<std::min(count,f+51);++j)local.push_back(band[(size_t)j]);
            const double relative=bandIndex<2?.15:.08;
            const double contrast=bandIndex<2?7.:bandIndex<4?4.:4.5;
            if(band[(size_t)f]<std::max(maximum*relative,median(local)*contrast)||f-last<(bandIndex<2?40:20))continue;
            last=f;
            const double time=std::max(0.,f*hop/audio.rate-.003);
            auto near=std::find_if(result.begin(),result.end(),[&](const auto&o){return std::abs(o.seconds-time)<(bandIndex<2?.08:.04);});
            if(near==result.end())result.push_back({time,band[(size_t)f]/std::max(1e-12,maximum)});
        }
    }
    std::sort(result.begin(),result.end(),[](const auto&a,const auto&b){return a.seconds<b.seconds;});
    return result;
}
}
var drums(const Audio& audio,const std::vector<Onset>& attacks,const File& scratch,const Progress& progress) {
    const auto onsets=bandOnsets(audio,attacks,progress);
    std::vector<double> gaps;
    for(size_t i=1;i<onsets.size();++i)gaps.push_back(onsets[i].seconds-onsets[i-1].seconds);
    // Shorter windows avoid incorporating the next sixteenth-note attack;
    // isolated hits retain extra frequency resolution for low drum bodies.
    const int order=median(gaps)<.15?9:10;
    std::vector<Features> templates;std::vector<int>classes,families;
    for(int style:{808,909})for(const auto& sound:generateSyntheticKit(scratch.getChildFile(String(style)),style)) {
        const auto a=readAudio(sound.file,0,-1,[](double,const String&){});templates.push_back(attackBands(a,0,order));classes.push_back(drumClass(sound.note));families.push_back(style);}
    Features scale{};for(const auto&t:templates)for(size_t b=0;b<scale.size();++b)scale[b]+=t[b];
    for(auto&v:scale)v=1/std::sqrt(std::max(1.,v));
    for(auto&t:templates)for(size_t b=0;b<t.size();++b)t[b]*=scale[b];
    std::vector<Note>notes;juce::Array<var> classified;
    for(size_t i=0;i<onsets.size();++i){progress(.35+.6*i/std::max<size_t>(1,onsets.size()),"Classifying drum attacks");
        int chosenFirst=-1,chosenSecond=-1;double chosenGain1=0,chosenGain2=0,chosenError=1e100;
        // Refine the feature window below the onset detector's 2 ms hop. This
        // avoids a noise attack's window phase looking like a different drum.
        const int shifts=order==9?8:0;
        for(int shift=-shifts;shift<=shifts;++shift) {
        auto residual=attackBands(audio,onsets[i].seconds+shift*.00025,order);for(size_t b=0;b<residual.size();++b)residual[b]*=scale[b];
        const auto dot=[](const Features&a,const Features&b){return std::inner_product(a.begin(),a.end(),b.begin(),0.);};
        const double initial=dot(residual,residual);
        if(initial<1e-12)continue;
        double bestError=initial;int first=-1,second=-1;double gain1=0,gain2=0;
        for(size_t j=0;j<templates.size();++j) {
            const double aa=dot(templates[j],templates[j]),ay=dot(templates[j],residual);
            const double gain=ay/std::max(1e-12,aa),error=initial-gain*ay;
            if(error<bestError){bestError=error;first=(int)j;gain1=gain;}
        }
        const double singleError=bestError;
        for(size_t j=0;j<templates.size();++j)for(size_t k=0;k<j;++k) {
            if(classes[j]==classes[k])continue;
            const double aa=dot(templates[j],templates[j]),bb=dot(templates[k],templates[k]),ab=dot(templates[j],templates[k]);
            if(order==9&&(families[j]!=families[k]||ab>.88*std::sqrt(aa*bb)))continue;
            const double ay=dot(templates[j],residual),by=dot(templates[k],residual),det=aa*bb-ab*ab;
            if(det<=1e-12)continue;
            const double a=(ay*bb-by*ab)/det,b=(by*aa-ay*ab)/det;
            // A relative physical gain floor rejects residual noise without
            // comparing a quiet hat's energy to the kick's much larger energy.
            if(std::min(a,b)<.12*std::max(a,b)||std::min(a,b)<=0)continue;
            const double error=std::max(0.,initial-a*ay-b*by);
            if(error<bestError&&error<singleError*.999){bestError=error;first=(int)j;second=(int)k;gain1=a;gain2=b;}
        }
        if(bestError/initial<chosenError){chosenError=bestError/initial;chosenFirst=first;chosenSecond=second;chosenGain1=gain1;chosenGain2=gain2;}
        }
        const int first=chosenFirst,second=chosenSecond;const double gain1=chosenGain1,gain2=chosenGain2;
        for(int hit=0;hit<(second<0?1:2);++hit) {
            const int best=hit==0?first:second;if(best<0)continue;
            const double gain=hit==0?gain1:gain2;
            const int category=classes[(size_t)best],gm[]={36,38,42,39};
            const int velocity=std::clamp((int)std::llround(110*std::pow(std::max(0.,gain),.25)),20,127);
            notes.push_back({onsets[i].seconds,std::min(audio.seconds(),onsets[i].seconds+.08),gm[category],velocity});
            classified.add(record({{"seconds",onsets[i].seconds},{"class",juce::StringArray{"kick","snare","hat","other"}[category]},{"pitch",gm[category]},{"velocity",velocity}}));
        }
    }
    auto result=notesResult(notes);result.getDynamicObject()->setProperty("attacks",classified);
    juce::Array<var> candidates;for(const auto&o:onsets)candidates.add(record({{"seconds",o.seconds},{"strength",o.strength}}));
    result.getDynamicObject()->setProperty("onsetCandidates",candidates);return result;
}
var tempo(const Audio& audio,const std::vector<Onset>& attacks,const Progress& progress) {
    need(attacks.size()>=4,"Tempo detection needs at least four distinct attacks");
    struct Candidate{double bpm,score,phase;};std::vector<Candidate>candidates;
    std::vector<double> weights,kicks,snares;double total=0;
    for(const auto&o:attacks){const auto spec=spectrum(audio,(int)(o.seconds*audio.rate),10);double low=0,high=0;
        double kick=0,snare=0;
        for(size_t k=1;k<spec.size();++k){const auto hz=k*audio.rate/1024;const double e=spec[k]*spec[k];if(hz<1200)low+=e;else high+=e;if(hz<180)kick+=e;if(hz>700&&hz<3500)snare+=e;}
        kicks.push_back(std::sqrt(kick));snares.push_back(std::sqrt(snare));
        const double w=std::sqrt(std::max(1e-10,energy(audio,o.seconds,.04)))*(.3+.7*low/std::max(1e-12,low+high));weights.push_back(w);total+=w;}
    // Pairwise onset tempogram provides periods; dynamic programming then scores
    // a consistent beat path, allowing missed beats and rejecting offbeat hats.
    for(double bpm=60;bpm<=200;bpm+=.25){
        if(((int)(bpm*4)%64)==0)progress(.3+.55*(bpm-60)/140,"Tracking beats");
        const double period=60/bpm;std::vector<double> dp(attacks.size());std::vector<int> previous(attacks.size(),-1);int last=0;
        for(size_t i=0;i<attacks.size();++i){dp[i]=weights[i];for(int j=(int)i-1;j>=0;--j){const double delta=attacks[i].seconds-attacks[(size_t)j].seconds;if(delta>period*4.1)break;
                const int beats=std::clamp((int)std::llround(delta/period),1,4);const double error=(delta/period-beats);
                const double score=dp[(size_t)j]+weights[i]-total/attacks.size()*4*error*error-.08*weights[i]*(beats-1);
                if(score>dp[i]){dp[i]=score;previous[i]=j;}}if(dp[i]>dp[(size_t)last])last=(int)i;}
        std::vector<int> path;for(int i=last;i>=0;i=previous[(size_t)i])path.push_back(i);std::reverse(path.begin(),path.end());
        double explained=0;const double phase=attacks[(size_t)path.front()].seconds;
        for(size_t i=0;i<attacks.size();++i){const double distance=std::abs(std::remainder(attacks[i].seconds-phase,period));explained+=weights[i]*std::exp(-.5*std::pow(distance/.018,2));}
        // Kick downbeats and snare backbeats distinguish the pulse from its
        // half/double levels. The broad prior only breaks weak metric evidence.
        double kickEven=0,kickOdd=0,snareEven=0,snareOdd=0;
        for(size_t i=0;i<attacks.size();++i) {
            const double beat=(attacks[i].seconds-phase)/period;
            const double even=std::exp(-.5*std::pow(std::remainder(beat,2.)*period/.025,2));
            const double odd=std::exp(-.5*std::pow(std::remainder(beat-1.,2.)*period/.025,2));
            kickEven+=kicks[i]*even;kickOdd+=kicks[i]*odd;
            snareEven+=snares[i]*even;snareOdd+=snares[i]*odd;
        }
        const double kickTotal=std::accumulate(kicks.begin(),kicks.end(),1e-12);
        const double snareTotal=std::accumulate(snares.begin(),snares.end(),1e-12);
        const double metric=.5*std::max(kickEven/kickTotal+snareOdd/snareTotal,kickOdd/kickTotal+snareEven/snareTotal);
        const double prior=std::exp(-.5*std::pow(std::log(bpm/120.)/.8,2));
        const double score=explained/std::sqrt(std::max(1.,audio.seconds()/period))*(.15+.85*metric)*std::pow(prior,.35);
        candidates.push_back({bpm,score,phase});
    }
    const auto best=*std::max_element(candidates.begin(),candidates.end(),[](const auto&a,const auto&b){return a.score<b.score;});
    const double period=60/best.bpm;double sx=0,sy=0,sxx=0,sxy=0,sw=0;
    for(size_t i=0;i<attacks.size();++i){const double x=std::round((attacks[i].seconds-best.phase)/period);const double err=std::abs(attacks[i].seconds-best.phase-x*period);if(err>.035)continue;
        const double w=weights[i];sw+=w;sx+=w*x;sy+=w*attacks[i].seconds;sxx+=w*x*x;sxy+=w*x*attacks[i].seconds;}
    const double refined=(sw*sxy-sx*sy)/std::max(1e-12,sw*sxx-sx*sx);const double bpm=std::clamp(60/refined,30.,400.);
    const double phase=(sy-refined*sx)/std::max(1e-12,sw);
    juce::Array<var> rows;rows.add(record({{"bpm",bpm},{"score",best.score},{"firstBeatSeconds",std::max(0.,phase)}}));
    rows.add(record({{"bpm",bpm>=120?bpm/2:bpm*2},{"score",best.score*.5},{"firstBeatSeconds",std::max(0.,phase)}}));
    return record({{"candidates",rows},{"firstBeatSeconds",std::max(0.,phase)}});
}
var key(const Audio& audio,const Progress& progress) {
    constexpr int n=8192,hop=4096;std::array<double,12> chroma{};std::vector<std::pair<double,double>> peaks;
    double tuningX=0,tuningY=0;
    for(int at=0;at<(int)audio.samples.size();at+=hop){progress(.28+.35*at/std::max<size_t>(1,audio.samples.size()),"Extracting HPCP peaks");const auto bins=spectrum(audio,at,13);
        const auto maximum=*std::max_element(bins.begin(),bins.end());
        for(int k=2;k<n/2-1;++k){const double hz=k*audio.rate/n;if(hz<90||hz>5000||bins[(size_t)k]<maximum*.025||bins[(size_t)k]<=bins[(size_t)k-1]||bins[(size_t)k]<bins[(size_t)k+1])continue;
            const double l=std::log(std::max(1e-12f,bins[(size_t)k-1])),c=std::log(std::max(1e-12f,bins[(size_t)k])),r=std::log(std::max(1e-12f,bins[(size_t)k+1]));
            const double delta=.5*(l-r)/(l-2*c+r);const double pitch=69+12*std::log2((k+std::clamp(delta,-.5,.5))*audio.rate/n/440);
            const double weight=std::pow(bins[(size_t)k],.75);peaks.push_back({pitch,weight});tuningX+=weight*std::cos(2*pi*pitch);tuningY+=weight*std::sin(2*pi*pitch);}}
    const double tuning=std::atan2(tuningY,tuningX)/(2*pi);
    for(const auto&[pitch,weight]:peaks)for(int c=0;c<12;++c){const double distance=std::abs(std::remainder(pitch-tuning-c,12.));if(distance<2./3)chroma[(size_t)c]+=weight*std::pow(std::cos(pi*distance/(4./3)),2);}
    const double major[]={6.35,2.23,3.48,2.33,4.38,4.09,2.52,5.19,2.39,3.66,2.29,2.88};
    const double minor[]={6.33,2.68,3.52,5.38,2.60,3.53,2.54,4.75,3.98,2.69,3.34,3.17};
    struct Rank{int root;bool minor;double score;};std::vector<Rank>ranks;
    const double mean=std::accumulate(chroma.begin(),chroma.end(),0.)/12;double variance=0;for(auto v:chroma)variance+=(v-mean)*(v-mean);
    need(variance>1e-10,"Key detection needs pitched audio");
    for(int mode=0;mode<2;++mode)for(int root=0;root<12;++root){const auto*profile=mode?minor:major;const double avg=std::accumulate(profile,profile+12,0.)/12;double dot=0,norm=0;
        for(int c=0;c<12;++c){const double v=profile[(c-root+12)%12]-avg;dot+=(chroma[(size_t)c]-mean)*v;norm+=v*v;}ranks.push_back({root,mode!=0,dot/std::sqrt(norm*variance)});}
    std::sort(ranks.begin(),ranks.end(),[](const auto&a,const auto&b){return a.score>b.score;});juce::Array<var>rows,hpcp;
    for(int i=0;i<3;++i)rows.add(record({{"root",ranks[(size_t)i].root},{"mode",ranks[(size_t)i].minor?"minor":"major"},{"score",ranks[(size_t)i].score}}));
    for(auto v:chroma)hpcp.add(v);return record({{"candidates",rows},{"chroma",hpcp},{"tuningSemitones",tuning},{"confidence",ranks[0].score-ranks[1].score}});
}
var inspect(const Audio& audio,const std::vector<Onset>& attacks,const Progress& progress) {
    double zc=0;for(size_t i=1;i<audio.samples.size();++i)if((audio.samples[i]>=0)!=(audio.samples[i-1]>=0))++zc;
    const double density=attacks.size()/std::max(.01,audio.seconds()),crossings=zc/std::max<size_t>(1,audio.samples.size());progress(.99,"Recommendation complete");
    return record({{"recommendedMode",density>2&&crossings>.12?"drums":"melody"},{"onsetsPerSecond",density},{"zeroCrossingRate",crossings},{"reason","Recommendation from transient density and spectral noisiness; choose a mode to analyze"}});
}
}
