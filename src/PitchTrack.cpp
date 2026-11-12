#include "AnalysisTypes.h"
#include <array>
#include <numeric>

namespace afm::analysis {
std::vector<PitchFrame> trackPitch(const Audio& audio, const Progress& progress) {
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
    auto smooth=path;for(int f=2;f+2<frames;++f){std::array<int,5>w;for(int k=0;k<5;++k)w[(size_t)k]=path[(size_t)(f+k-2)];std::sort(w.begin(),w.end());smooth[(size_t)f]=w[2];}
    std::vector<PitchFrame> result;
    result.reserve((size_t)frames);
    for (int f = 0; f < frames; ++f) {
        const int s = smooth[(size_t)f];
        result.push_back({f * hop / audio.rate, pitch[(size_t)f][(size_t)s],
            s == unvoiced ? 0. : probability[(size_t)f][(size_t)s], rms[(size_t)f],
            s == unvoiced ? -1 : s + lo});
    }
    return result;
}
}
