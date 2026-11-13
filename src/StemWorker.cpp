#include "StemWorker.h"
#include "SCNetInference.h"
#include <numeric>
#include <chrono>
#define NOMINMAX
#include <windows.h>
#include <psapi.h>

namespace afm::stems {
using namespace juce;
static void need(bool condition, const char* message) { analysis::need(condition, String::fromUTF8(message)); }
using analysis::record;
using Channels = std::vector<std::vector<float>>;
static int reflect(int64 i, int n) {
    if (n <= 1) return 0;
    const int64 period = 2LL*(n-1);
    i = (i%period+period)%period;
    return (int)(i < n ? i : period-i);
}

// Symmetric, bandlimited rational resampling: output sample i is centered
// exactly at i*inputRate/outputRate, with no causal delay to trim or guess.
static Channels resample(const Channels& x, int inRate, int outRate, int count, const analysis::Progress& progress) {
    if (inRate == outRate && count == (int)x[0].size()) return x;
    constexpr int half = 64, taps = 2*half;
    const int phases = outRate/std::gcd(inRate,outRate), n = (int)x[0].size();
    const double cutoff = .96*std::min(1., (double)outRate/inRate);
    std::vector<std::array<double,taps>> filters((size_t)phases);
    for (int p=0; p<phases; ++p) {
        double sum=0;
        for (int k=0; k<taps; ++k) {
            const double d=k-half+1-(double)p/phases;
            const double a=MathConstants<double>::pi*d*cutoff;
            const double window=.42+.5*std::cos(MathConstants<double>::pi*d/half)+.08*std::cos(2*MathConstants<double>::pi*d/half);
            const double w=std::abs(d)<half ? (std::abs(a)<1e-12?cutoff:cutoff*std::sin(a)/a)*window : 0;
            filters[(size_t)p][(size_t)k]=w;sum+=w;
        }
        for (auto& w:filters[(size_t)p]) w/=sum;
    }
    Channels y(x.size(),std::vector<float>((size_t)count));
    const int divisor=std::gcd(inRate,outRate);
    for (int i=0; i<count; ++i) {
        if (i%8192==0) progress((double)i/std::max(1,count), String::fromUTF8("高质量重采样"));
        const int64 numerator=(int64)i*inRate;
        const int64 centre=numerator/outRate;
        const auto& weights=filters[(size_t)((numerator%outRate)/divisor)];
        for (size_t c=0;c<x.size();++c) {
            double sum=0;
            for(int k=0;k<taps;++k) sum+=x[c][(size_t)reflect(centre+k-half+1,n)]*weights[(size_t)k];
            y[c][(size_t)i]=(float)sum;
        }
    }
    return y;
}

var separateFile(const var& config, const File& application, const analysis::Progress& progress) {
    const auto began=std::chrono::steady_clock::now();
    const File input(config["path"].toString()), directory(config["outputDirectory"].toString());
    AudioFormatManager formats;formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(input));
    const int rate=(int)config["sampleRate"], channels=(int)config["channels"], count=(int)config["frames"];
    const int64 first=(int64)config["firstFrame"];
    need(reader && (channels==1||channels==2) && rate>=8000 && rate<=192000 && count>0
         && first>=0 && first+count<=reader->lengthInSamples, "无法读取完整的可见音频区域");
    AudioBuffer<float> buffer((int)reader->numChannels,count);
    need(reader->read(&buffer,0,count,first,true,true), "音频读取失败");
    Channels original((size_t)channels,std::vector<float>((size_t)count));
    for(int c=0;c<channels;++c) for(int i=0;i<count;++i) {
        const float sample=buffer.getSample(std::min(c,buffer.getNumChannels()-1),i);
        need(std::isfinite(sample), "音频包含无效样本");original[(size_t)c][(size_t)i]=sample;
    }
    reader.reset();buffer.setSize(0,0);
    const String modelId=config["quality"].toString()=="high"?"scnet-large":"scnet";
    progress(.02,String::fromUTF8("校验并加载音轨分离模型"));
    SCNet model(application,modelId);
    auto audio=resample(original,rate,sampleRate,(int)std::llround((double)count*sampleRate/rate),
        [&](double p,const String&m){progress(.03+.04*p,m);});
    const int n=(int)audio[0].size();need(n>0,"音频过短");
    Stereo normalized;
    double mean=0,squares=0;
    for(int i=0;i<n;++i) mean+=(audio[0][(size_t)i]+audio[(size_t)(channels-1)][(size_t)i])*.5;
    mean/=n;
    for(int i=0;i<n;++i) {const double d=(audio[0][(size_t)i]+audio[(size_t)(channels-1)][(size_t)i])*.5-mean;squares+=d*d;}
    const double deviation=std::sqrt(squares/std::max(1,n-1))+1e-8;
    for(int c=0;c<2;++c) {normalized[(size_t)c].resize((size_t)n);for(int i=0;i<n;++i)
        normalized[(size_t)c][(size_t)i]=(float)((audio[(size_t)std::min(c,channels-1)][(size_t)i]-mean)/deviation);}
    audio.clear();
    constexpr int step=segmentSamples/4, border=segmentSamples-step, fade=segmentSamples/10;
    const bool wide=n>2*border;
    const int length=n+(wide?2*border:0);
    std::vector<int> starts;for(int i=0;;i+=step){starts.push_back(i);if(i+segmentSamples>=length)break;}
    std::array<Channels,4> separated;
    for(auto& s:separated)s=Channels((size_t)channels,std::vector<float>((size_t)n));
    std::array<std::vector<std::vector<double>>,4> sums;
    for(auto& s:sums)s=std::vector<std::vector<double>>((size_t)channels,std::vector<double>((size_t)n));
    std::vector<double> weights((size_t)n);
    for(size_t k=0;k<starts.size();++k) {
        const double fraction=(double)k/starts.size();
        progress(.08+.79*fraction,String::fromUTF8("正在分离音轨（")+String((int)k+1)+"/"+String((int)starts.size())+String::fromUTF8("）"));
        Stereo segment;const int start=starts[k], valid=std::min(segmentSamples,length-start);
        for(int c=0;c<2;++c){auto& target=segment[(size_t)c];target.resize(segmentSamples);
            for(int j=0;j<segmentSamples;++j){int at=j;
                if(j>=valid){if(valid<=segmentSamples/2){target[(size_t)j]=0;continue;}at=reflect(j,valid);}
                const int index=wide?reflect(start+at-border,n):start+at;
                target[(size_t)j]=normalized[(size_t)c][(size_t)index];}}
        const auto output=model.segment(segment,[&](double p,const String&m){progress(.08+.79*(k+p)/starts.size(),m);});
        for(int j=0;j<valid;++j){const int dest=start+j-(wide?border:0);if(dest<0||dest>=n)continue;
            double w=1;if(k>0&&j<fade)w=(double)j/(fade-1);
            if(k+1<starts.size()&&j>=segmentSamples-fade)w=std::min(w,(double)(segmentSamples-1-j)/(fade-1));
            weights[(size_t)dest]+=w;
            for(int s=0;s<4;++s)for(int c=0;c<channels;++c){double value=output[(size_t)s][(size_t)c][(size_t)j];
                if(channels==1)value=.5*(value+output[(size_t)s][1][(size_t)j]);
                sums[(size_t)s][(size_t)c][(size_t)dest]+=value*w;}}
    }
    normalized={};
    for(int s=0;s<4;++s){for(int c=0;c<channels;++c)for(int i=0;i<n;++i){need(weights[(size_t)i]>0,"音轨分段出现空隙");
        separated[(size_t)s][(size_t)c][(size_t)i]=(float)(sums[(size_t)s][(size_t)c][(size_t)i]*deviation/weights[(size_t)i]);}
        sums[(size_t)s].clear();
        separated[(size_t)s]=resample(separated[(size_t)s],sampleRate,rate,count,
            [&](double p,const String&m){progress(.88+.06*(s+p)/4,m);});}
    double error=0,residualPower=0;
    for(int c=0;c<channels;++c)for(int i=0;i<count;++i){double sum=0;
        for(int s=0;s<4;++s)sum+=separated[(size_t)s][(size_t)c][(size_t)i];
        const double residual=original[(size_t)c][(size_t)i]-sum;residualPower+=residual*residual;
        if((bool)config["lossless"]){
            separated[2][(size_t)c][(size_t)i]=(float)((double)original[(size_t)c][(size_t)i]-separated[0][(size_t)c][(size_t)i]-separated[1][(size_t)c][(size_t)i]-separated[3][(size_t)c][(size_t)i]);
            sum=0;for(int s=0;s<4;++s)sum+=separated[(size_t)s][(size_t)c][(size_t)i];}
        error=std::max(error,std::abs(sum-original[(size_t)c][(size_t)i]));}
    if((bool)config["lossless"])need(error<=1e-6,"音轨无损重建校验失败");
    progress(.96,String::fromUTF8("正在保存音轨"));
    const String mode=config["mode"].toString();
    Array<var> files;
    const auto write=[&](String name,const Channels& samples){
        const File file=directory.getChildFile(name+".wav");
        std::unique_ptr<OutputStream> stream=file.createOutputStream();need(stream!=nullptr,"无法创建分离音轨文件");
        WavAudioFormat wav;auto writer=wav.createWriterFor(stream,AudioFormatWriterOptions{}.withSampleRate(rate)
            .withNumChannels(channels).withBitsPerSample(32).withSampleFormat(AudioFormatWriterOptions::SampleFormat::floatingPoint));
        need(writer!=nullptr,"无法写入分离音轨");std::vector<const float*> pointers;for(const auto& x:samples)pointers.push_back(x.data());
        need(writer->writeFromFloatArrays(pointers.data(),channels,count),"音轨保存失败");writer.reset();
        files.add(record({{"stem",name},{"fileName",file.getFileName()},{"frames",count},{"channels",channels},{"sampleRate",rate}}));};
    if(mode=="four") {write("vocals",separated[3]);write("drums",separated[0]);write("bass",separated[1]);write("other",separated[2]);}
    else {Channels accompaniment((size_t)channels,std::vector<float>((size_t)count));
        for(int c=0;c<channels;++c)for(int i=0;i<count;++i)accompaniment[(size_t)c][(size_t)i]=(bool)config["lossless"]
            ? original[(size_t)c][(size_t)i]-separated[3][(size_t)c][(size_t)i]
            :separated[0][(size_t)c][(size_t)i]+separated[1][(size_t)c][(size_t)i]+separated[2][(size_t)c][(size_t)i];
        if(mode=="vocals")write("vocals",separated[3]);write("instrumental",accompaniment);}
    PROCESS_MEMORY_COUNTERS memory{};memory.cb=sizeof(memory);GetProcessMemoryInfo(GetCurrentProcess(),&memory,sizeof(memory));
    return record({{"ok",true},{"files",files},{"model",modelId},{"segments",(int)starts.size()},
        {"sampleRate",rate},{"frames",count},{"channels",channels},{"lossless",config["lossless"]},
        {"maximumReconstructionError",error},{"residualRmsDbfs",20*std::log10(std::max(1e-30,std::sqrt(residualPower/(count*channels))))},
        {"inferenceSeconds",model.inferenceSeconds},{"peakWorkingSetBytes",(int64)memory.PeakWorkingSetSize},
        {"processingSeconds",std::chrono::duration<double>(std::chrono::steady_clock::now()-began).count()}});
}
}
