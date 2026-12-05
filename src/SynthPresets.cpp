// Factory sounds for afm_synth. Each sound lists only what differs from the
// default patch (saw on oscillator A, open 24 dB low-pass, organ-style
// amplitude envelope) plus its modulation-matrix routes, so every value here
// is a parameter an AI agent can read back and change by name.
#include "SynthDSP.h"

namespace afm::synth {
namespace {
struct Route { int source, target; float amount; int via = srcNone; };
struct Change { const char* id; float value; Change(const char* i, double v) : id(i), value((float)v) {} };
using Changes = std::initializer_list<Change>;

std::vector<std::string>& problems() { static std::vector<std::string> list; return list; }

FactorySound make(const char* name, const char* category, Changes changes, std::initializer_list<Route> routes = {}) {
    FactorySound sound{name, category, defaultSettings()};
    const auto specs = parameterSpecs();
    for (const auto& [id, value] : changes) {
        const auto index = parameterIndex(id);
        if (index < 0) { problems().push_back(std::string(name) + ": unknown " + id); continue; }
        const auto& spec = specs[(size_t)index];
        if (!(value >= spec.minimum && value <= spec.maximum)) { problems().push_back(std::string(name) + ": out of range " + id); continue; }
        sound.values[(size_t)index] = value;
    }
    int next = 0;
    for (const auto& route : routes) {
        if (next >= slots) { problems().push_back(std::string(name) + ": too many routes"); break; }
        sound.values[(size_t)slot(next, slotSource)] = (float)route.source;
        sound.values[(size_t)slot(next, slotVia)] = (float)route.via;
        sound.values[(size_t)slot(next, slotTarget)] = (float)route.target;
        sound.values[(size_t)slot(next, slotAmount)] = route.amount;
        ++next;
    }
    return sound;
}
constexpr float saw = 2.0f / 3, triangle = 1.0f / 3;
// Table indices (see the "波表" choices).
enum { basic, pwm, analogSaw, harmonics, squareSweep, vowel, organ, fmTable, syncTable, digital };
// Filter types.
enum { lp12, lp24, hp12, hp24, bp, notch, peak, ladder, combPlus, combMinus, formantFilter };
}

const std::vector<std::string>& factorySoundProblems() { factorySounds(); return problems(); }

const std::vector<FactorySound>& factorySounds() {
    static const std::vector<FactorySound> sounds = [] {
        std::vector<FactorySound> s;
        s.push_back(make("初始化", "基础", {}));
        // ---------------- bass ----------------
        s.push_back(make("次低音", "贝斯", {{"a.position", 0}, {"a.level", .9f}, {"f1.on", 0}, {"voiceMode", 2}, {"glide", 30},
            {"env1.release", 80}}));
        s.push_back(make("Reese 贝斯", "贝斯", {{"a.table", analogSaw}, {"a.position", .85f}, {"a.unison", 4}, {"a.detune", .4f},
            {"a.blend", .8f}, {"a.width", .5f}, {"b.on", 1}, {"b.table", analogSaw}, {"b.position", .85f}, {"b.octave", -1}, {"b.level", .5f},
            {"f1.type", lp24}, {"f1.cutoff", 900}, {"f1.resonance", .25f}, {"f1.drive", 6}, {"voiceMode", 2}, {"glide", 40},
            {"dist.on", 1}, {"dist.drive", 8}, {"dist.mix", .4f}, {"env1.release", 120}, {"lfo1.rate", .35f}, {"lfo1.mode", 0}},
            {{srcLfo1, tgtF1Cutoff, .1f}}));
        s.push_back(make("酸性 303", "贝斯", {{"f1.type", ladder}, {"f1.cutoff", 320}, {"f1.resonance", .8f}, {"f1.envAmount", 48},
            {"f1.keytrack", .3f}, {"env2.attack", 0}, {"env2.decay", 220}, {"env2.sustain", 0}, {"env2.release", 120},
            {"voiceMode", 2}, {"glide", 70}, {"env1.release", 60}, {"dist.on", 1}, {"dist.type", 3}, {"dist.drive", 10}, {"dist.mix", .6f}},
            {{srcVelocity, tgtF1Cutoff, .12f}}));
        s.push_back(make("摇摆贝斯", "贝斯", {{"a.unison", 3}, {"a.detune", .3f}, {"b.on", 1}, {"b.position", 1}, {"b.octave", -1},
            {"b.level", .6f}, {"f1.cutoff", 280}, {"f1.resonance", .45f}, {"lfo1.sync", 1}, {"lfo1.division", 9}, {"lfo1.mode", 1},
            {"dist.on", 1}, {"dist.drive", 14}, {"dist.mix", .7f}, {"voiceMode", 2}}, {{srcLfo1, tgtF1Cutoff, .4f}}));
        s.push_back(make("FM 贝斯", "贝斯", {{"a.table", fmTable}, {"a.position", .25f}, {"f1.type", lp12}, {"f1.cutoff", 2500},
            {"f1.resonance", .15f}, {"env2.attack", 0}, {"env2.decay", 260}, {"env2.sustain", 0}, {"voiceMode", 1}, {"env1.release", 90}},
            {{srcEnv2, tgtAPosition, .45f}}));
        s.push_back(make("拨弦贝斯", "贝斯", {{"a.table", analogSaw}, {"a.position", .8f}, {"b.on", 1}, {"b.position", 1}, {"b.octave", -1},
            {"b.level", .35f}, {"f1.cutoff", 160}, {"f1.resonance", .3f}, {"f1.envAmount", 54}, {"env2.attack", 0}, {"env2.decay", 180},
            {"env2.sustain", 0}, {"env1.decay", 700}, {"env1.sustain", .45f}, {"env1.release", 90}, {"voiceMode", 1}}));
        s.push_back(make("808 长音", "贝斯", {{"a.position", 0}, {"a.level", .9f}, {"f1.on", 0}, {"env1.attack", 0}, {"env1.decay", 1800},
            {"env1.sustain", 0}, {"env1.release", 250}, {"env1.curve", .7f}, {"env2.attack", 0}, {"env2.decay", 70}, {"env2.sustain", 0},
            {"dist.on", 1}, {"dist.drive", 9}, {"dist.mix", .45f}, {"voiceMode", 1}}, {{srcEnv2, tgtPitch, .5f}}));
        // ---------------- lead ----------------
        s.push_back(make("超级锯齿", "主音", {{"a.table", analogSaw}, {"a.position", 1}, {"a.unison", 7}, {"a.detune", .32f}, {"a.blend", .78f},
            {"b.on", 1}, {"b.table", analogSaw}, {"b.position", 1}, {"b.octave", 1}, {"b.unison", 5}, {"b.detune", .25f}, {"b.level", .35f},
            {"f1.type", lp12}, {"f1.cutoff", 9000}, {"env1.attack", 5}, {"env1.release", 300}, {"polyphony", 8},
            {"delay.on", 1}, {"delay.mix", .18f}, {"reverb.on", 1}, {"reverb.mix", .18f}}));
        s.push_back(make("方波主音", "主音", {{"a.position", 1}, {"b.on", 1}, {"b.position", 1}, {"b.fine", 8}, {"b.level", .5f},
            {"f1.cutoff", 3800}, {"f1.resonance", .2f}, {"voiceMode", 2}, {"glide", 45}, {"lfo1.rate", 5.5f}, {"lfo1.fade", 450},
            {"delay.on", 1}, {"delay.mix", .2f}}, {{srcLfo1, tgtPitch, .012f}}));
        s.push_back(make("同步主音", "主音", {{"a.table", syncTable}, {"a.position", .2f}, {"b.on", 1}, {"b.table", analogSaw},
            {"b.position", .7f}, {"b.octave", -1}, {"b.level", .4f}, {"f1.type", lp12}, {"f1.cutoff", 7000}, {"env2.attack", 0},
            {"env2.decay", 450}, {"env2.sustain", .25f}, {"voiceMode", 2}, {"glide", 30}, {"dist.on", 1}, {"dist.drive", 6},
            {"dist.mix", .3f}, {"delay.on", 1}, {"delay.mix", .2f}}, {{srcEnv2, tgtAPosition, .55f}}));
        s.push_back(make("8bit 芯片", "主音", {{"a.table", pwm}, {"a.position", .5f}, {"f1.on", 0}, {"env1.attack", 0}, {"env1.decay", 200},
            {"env1.sustain", .7f}, {"env1.release", 40}, {"lfo1.rate", 6}, {"lfo1.shape", 1}, {"dist.on", 1}, {"dist.type", 4},
            {"dist.drive", 26}, {"dist.mix", 1}, {"voiceMode", 1}}, {{srcLfo1, tgtAPosition, .2f}}));
        s.push_back(make("温暖单音", "主音", {{"a.table", analogSaw}, {"a.position", .8f}, {"b.on", 1}, {"b.table", analogSaw},
            {"b.position", .8f}, {"b.fine", -8}, {"f1.type", ladder}, {"f1.cutoff", 1800}, {"f1.resonance", .35f}, {"f1.envAmount", 24},
            {"env2.decay", 600}, {"env2.sustain", .3f}, {"voiceMode", 2}, {"glide", 80}, {"lfo1.rate", 5}, {"lfo1.mode", 0},
            {"reverb.on", 1}, {"reverb.mix", .15f}}, {{srcLfo1, tgtPitch, .02f, srcModWheel}}));
        // ---------------- pad ----------------
        s.push_back(make("温暖铺底", "铺底", {{"a.table", analogSaw}, {"a.position", .6f}, {"a.unison", 5}, {"a.detune", .2f}, {"a.width", .8f},
            {"b.on", 1}, {"b.position", triangle}, {"b.octave", 1}, {"b.level", .4f}, {"f1.cutoff", 1600}, {"f1.resonance", .15f},
            {"env1.attack", 600}, {"env1.decay", 1000}, {"env1.sustain", .85f}, {"env1.release", 1200}, {"lfo1.rate", .15f}, {"lfo1.mode", 0},
            {"chorus.on", 1}, {"chorus.mix", .4f}, {"reverb.on", 1}, {"reverb.decay", 4}, {"reverb.mix", .35f}}, {{srcLfo1, tgtF1Cutoff, .08f}}));
        s.push_back(make("玻璃铺底", "铺底", {{"a.table", harmonics}, {"a.position", .25f}, {"b.on", 1}, {"b.table", fmTable},
            {"b.position", .2f}, {"b.octave", 1}, {"b.level", .35f}, {"lfo1.rate", .2f}, {"lfo1.mode", 0}, {"lfo1.shape", 1},
            {"f1.type", lp12}, {"f1.cutoff", 6000}, {"env1.attack", 900}, {"env1.release", 2000}, {"reverb.on", 1}, {"reverb.decay", 6},
            {"reverb.mix", .4f}, {"chorus.on", 1}, {"chorus.mix", .3f}}, {{srcLfo1, tgtAPosition, .25f}}));
        s.push_back(make("弦乐群", "铺底", {{"a.table", analogSaw}, {"a.position", .85f}, {"a.unison", 6}, {"a.detune", .22f}, {"a.blend", .8f},
            {"b.on", 1}, {"b.table", pwm}, {"b.position", .3f}, {"b.level", .4f}, {"b.unison", 3}, {"f1.cutoff", 3500}, {"f1.keytrack", .4f},
            {"env1.attack", 350}, {"env1.decay", 500}, {"env1.sustain", .9f}, {"env1.release", 700}, {"lfo1.rate", 5}, {"lfo1.fade", 600},
            {"chorus.on", 1}, {"chorus.mix", .35f}, {"reverb.on", 1}, {"reverb.decay", 3}, {"reverb.mix", .3f}}, {{srcLfo1, tgtPitch, .006f}}));
        s.push_back(make("人声合唱", "铺底", {{"a.table", vowel}, {"a.position", .1f}, {"a.unison", 5}, {"a.detune", .15f}, {"b.on", 1},
            {"b.table", vowel}, {"b.position", .6f}, {"b.fine", 6}, {"b.level", .4f}, {"lfo1.rate", .12f}, {"lfo1.mode", 0},
            {"f1.type", lp12}, {"f1.cutoff", 5000}, {"env1.attack", 500}, {"env1.release", 1500}, {"reverb.on", 1}, {"reverb.decay", 5},
            {"reverb.mix", .45f}, {"chorus.on", 1}, {"chorus.mix", .3f}}, {{srcLfo1, tgtAPosition, .3f}}));
        s.push_back(make("演变氛围", "铺底", {{"a.table", digital}, {"a.position", 0}, {"a.unison", 4}, {"b.on", 1}, {"b.table", harmonics},
            {"b.position", .5f}, {"b.level", .5f}, {"lfo1.shape", 6}, {"lfo1.rate", .07f}, {"lfo1.mode", 0}, {"lfo2.rate", .11f}, {"lfo2.mode", 0},
            {"f1.cutoff", 2500}, {"f1.resonance", .3f}, {"env1.attack", 1500}, {"env1.release", 3000}, {"reverb.on", 1}, {"reverb.decay", 9},
            {"reverb.mix", .5f}, {"delay.on", 1}, {"delay.division", 3}, {"delay.mix", .25f}},
            {{srcLfo1, tgtAPosition, .5f}, {srcLfo2, tgtF1Cutoff, .2f}}));
        s.push_back(make("暗色铺底", "铺底", {{"a.table", squareSweep}, {"a.position", .3f}, {"a.unison", 4}, {"sub.on", 1}, {"sub.level", .3f},
            {"f1.type", ladder}, {"f1.cutoff", 700}, {"f1.resonance", .3f}, {"env1.attack", 800}, {"env1.release", 1600},
            {"phaser.on", 1}, {"phaser.rate", .15f}, {"phaser.mix", .5f}, {"reverb.on", 1}, {"reverb.decay", 5}, {"reverb.mix", .35f}}));
        // ---------------- pluck / keys ----------------
        s.push_back(make("拨弦", "拨奏", {{"a.table", analogSaw}, {"a.position", 1}, {"a.unison", 3}, {"a.detune", .15f}, {"f1.cutoff", 300},
            {"f1.resonance", .25f}, {"f1.envAmount", 60}, {"env2.attack", 0}, {"env2.decay", 250}, {"env2.sustain", 0}, {"env2.release", 200},
            {"env1.attack", 0}, {"env1.decay", 450}, {"env1.sustain", 0}, {"env1.release", 300}, {"delay.on", 1}, {"delay.mix", .25f},
            {"reverb.on", 1}, {"reverb.mix", .2f}}));
        s.push_back(make("FM 钟声", "拨奏", {{"a.position", 0}, {"a.warp", 7}, {"a.warpAmount", .1f}, {"b.on", 1}, {"b.position", 0},
            {"b.octave", 1}, {"b.semi", 6}, {"b.level", 0}, {"f1.on", 0}, {"env1.attack", 0}, {"env1.decay", 2500}, {"env1.sustain", 0},
            {"env1.release", 1500}, {"env2.attack", 0}, {"env2.decay", 1500}, {"env2.sustain", 0}, {"reverb.on", 1}, {"reverb.decay", 3},
            {"reverb.mix", .3f}}, {{srcEnv2, tgtAWarp, .45f}}));
        s.push_back(make("电钢琴", "拨奏", {{"a.position", 0}, {"a.warp", 7}, {"a.warpAmount", .12f}, {"b.on", 1}, {"b.position", 0},
            {"b.level", 0}, {"c.on", 1}, {"c.position", 0}, {"c.octave", 2}, {"c.level", .06f}, {"env1.attack", 1}, {"env1.decay", 2200},
            {"env1.sustain", .2f}, {"env1.release", 400}, {"env2.attack", 0}, {"env2.decay", 900}, {"env2.sustain", .1f}, {"velocity", .8f},
            {"f1.on", 0}, {"chorus.on", 1}, {"chorus.rate", 3.5f}, {"chorus.depth", .2f}, {"chorus.mix", .25f}, {"reverb.on", 1},
            {"reverb.mix", .15f}}, {{srcEnv2, tgtAWarp, .2f}, {srcVelocity, tgtAWarp, .15f}}));
        s.push_back(make("风琴", "拨奏", {{"a.table", organ}, {"a.position", .75f}, {"a.randomPhase", 0}, {"f1.on", 0}, {"env1.attack", 3},
            {"env1.decay", 10}, {"env1.release", 40}, {"chorus.on", 1}, {"chorus.rate", 5}, {"chorus.depth", .3f}, {"chorus.mix", .4f},
            {"dist.on", 1}, {"dist.type", 3}, {"dist.drive", 6}, {"dist.mix", .4f}}));
        s.push_back(make("竖琴", "拨奏", {{"a.position", triangle}, {"b.on", 1}, {"b.table", analogSaw}, {"b.position", .3f}, {"b.octave", 1},
            {"b.level", .3f}, {"f1.type", lp12}, {"f1.cutoff", 1200}, {"f1.envAmount", 36}, {"env2.attack", 0}, {"env2.decay", 300},
            {"env2.sustain", 0}, {"env1.attack", 0}, {"env1.decay", 1200}, {"env1.sustain", 0}, {"env1.release", 1000},
            {"reverb.on", 1}, {"reverb.decay", 3}, {"reverb.mix", .35f}}));
        s.push_back(make("马林巴", "拨奏", {{"a.position", 0}, {"c.on", 1}, {"c.position", triangle}, {"c.octave", 2}, {"c.level", 0},
            {"env2.attack", 0}, {"env2.decay", 60}, {"env2.sustain", 0}, {"env1.attack", 0}, {"env1.decay", 600}, {"env1.sustain", 0},
            {"env1.release", 300}, {"f1.on", 0}, {"reverb.on", 1}, {"reverb.mix", .2f}}, {{srcEnv2, tgtCLevel, .5f}}));
        // ---------------- sequence / FX ----------------
        s.push_back(make("琶音锯齿", "音序", {{"a.position", saw}, {"a.unison", 2}, {"a.detune", .15f}, {"f1.cutoff", 600},
            {"f1.resonance", .4f}, {"f1.envAmount", 40}, {"env2.attack", 0}, {"env2.decay", 150}, {"env2.sustain", 0},
            {"env1.decay", 250}, {"env1.sustain", 0}, {"env1.release", 100}, {"delay.on", 1}, {"delay.mix", .3f}}));
        s.push_back(make("门限铺底", "音序", {{"a.table", analogSaw}, {"a.position", .9f}, {"a.unison", 5}, {"f1.cutoff", 4000},
            {"lfo1.shape", 4}, {"lfo1.sync", 1}, {"lfo1.division", 11}, {"lfo1.mode", 1}, {"env1.attack", 10}, {"env1.release", 300},
            {"reverb.on", 1}, {"reverb.mix", .2f}}, {{srcLfo1, tgtAmp, .9f}}));
        s.push_back(make("上升音效", "音效", {{"noise.on", 1}, {"noise.level", .6f}, {"a.unison", 7}, {"a.detune", .4f}, {"f1.type", lp12},
            {"f1.cutoff", 300}, {"f1.resonance", .5f}, {"env3.attack", 4000}, {"env3.sustain", 1}, {"env1.attack", 2000},
            {"env1.release", 1500}, {"reverb.on", 1}, {"reverb.decay", 6}, {"reverb.mix", .4f}},
            {{srcEnv3, tgtF1Cutoff, .6f}, {srcEnv3, tgtPitch, .5f}}));
        s.push_back(make("噪声扫频", "音效", {{"a.on", 0}, {"noise.on", 1}, {"noise.level", .8f}, {"f1.type", bp}, {"f1.cutoff", 500},
            {"f1.resonance", .6f}, {"lfo1.rate", .25f}, {"lfo1.mode", 0}, {"lfo1.shape", 1}, {"env1.attack", 200}, {"env1.release", 800},
            {"reverb.on", 1}, {"reverb.mix", .4f}}, {{srcLfo1, tgtF1Cutoff, .35f}}));
        s.push_back(make("元音主音", "主音", {{"a.table", analogSaw}, {"a.position", 1}, {"f1.type", formantFilter}, {"f1.cutoff", 400},
            {"f1.resonance", .6f}, {"lfo1.sync", 1}, {"lfo1.division", 6}, {"lfo1.mode", 1}, {"voiceMode", 2}, {"glide", 40}},
            {{srcLfo1, tgtF1Cutoff, .3f}}));
        s.push_back(make("梳状拨弦", "拨奏", {{"a.on", 0}, {"noise.on", 1}, {"noise.level", 0}, {"noise.color", .3f}, {"env2.attack", 0},
            {"env2.decay", 40}, {"env2.sustain", 0}, {"f1.type", combPlus}, {"f1.cutoff", 261.63f}, {"f1.resonance", .93f},
            {"f1.keytrack", 1}, {"env1.attack", 0}, {"env1.decay", 2500}, {"env1.sustain", 0}, {"env1.release", 800},
            {"reverb.on", 1}, {"reverb.mix", .2f}}, {{srcEnv2, tgtNoiseLevel, 1}}));
        s.push_back(make("咆哮贝斯", "贝斯", {{"a.table", digital}, {"a.position", .4f}, {"a.warp", 2}, {"a.warpAmount", .5f},
            {"lfo1.sync", 1}, {"lfo1.division", 9}, {"lfo1.mode", 1}, {"f1.cutoff", 700}, {"f1.resonance", .5f}, {"dist.on", 1},
            {"dist.type", 2}, {"dist.drive", 18}, {"dist.mix", .6f}, {"voiceMode", 2}},
            {{srcLfo1, tgtAPosition, .3f}, {srcLfo1, tgtF1Cutoff, .3f}}));
        // ---------------- second bank: OTT compressor, EQ, high quality, more instruments ----------------
        s.push_back(make("OTT 中音贝斯", "贝斯", {{"a.table", analogSaw}, {"a.position", .9f}, {"a.unison", 3}, {"a.detune", .2f},
            {"b.on", 1}, {"b.position", 1}, {"b.octave", -1}, {"b.level", .5f}, {"f1.type", lp24}, {"f1.cutoff", 1400}, {"f1.resonance", .3f},
            {"f1.envAmount", 24}, {"env2.attack", 0}, {"env2.decay", 300}, {"env2.sustain", .3f}, {"env1.release", 90}, {"voiceMode", 1},
            {"comp.on", 1}, {"comp.depth", .8f}, {"dist.on", 1}, {"dist.type", 3}, {"dist.drive", 8}, {"dist.mix", .4f}}));
        s.push_back(make("颗粒贝斯", "贝斯", {{"a.table", digital}, {"a.position", .6f}, {"a.warp", 2}, {"a.warpAmount", .4f},
            {"lfo1.sync", 1}, {"lfo1.division", 9}, {"lfo1.mode", 1}, {"f1.type", ladder}, {"f1.cutoff", 900}, {"f1.resonance", .45f},
            {"comp.on", 1}, {"comp.depth", .7f}, {"dist.on", 1}, {"dist.type", 2}, {"dist.drive", 12}, {"dist.mix", .5f}, {"voiceMode", 2},
            {"quality", 1}}, {{srcLfo1, tgtAPosition, .35f}}));
        s.push_back(make("深海次低", "贝斯", {{"a.position", triangle}, {"a.level", .5f}, {"sub.on", 1}, {"sub.level", .8f},
            {"f1.type", lp12}, {"f1.cutoff", 400}, {"env1.attack", 2}, {"env1.decay", 900}, {"env1.sustain", .8f}, {"env1.release", 120},
            {"eq.on", 1}, {"eq.lowFreq", 80}, {"eq.lowGain", 4}, {"voiceMode", 2}, {"glide", 25}}));
        s.push_back(make("80 年代合成贝斯", "贝斯", {{"a.table", pwm}, {"a.position", .4f}, {"b.on", 1}, {"b.table", analogSaw}, {"b.position", .8f},
            {"b.fine", 7}, {"b.level", .6f}, {"f1.type", lp24}, {"f1.cutoff", 700}, {"f1.resonance", .35f}, {"f1.envAmount", 30},
            {"env2.attack", 0}, {"env2.decay", 220}, {"env2.sustain", .1f}, {"env1.release", 70}, {"lfo1.rate", .4f}, {"lfo1.mode", 0},
            {"chorus.on", 1}, {"chorus.mix", .2f}, {"voiceMode", 1}}, {{srcLfo1, tgtAPosition, .15f}}));
        s.push_back(make("失真方波贝斯", "贝斯", {{"a.position", 1}, {"f1.type", ladder}, {"f1.cutoff", 1200}, {"f1.resonance", .2f},
            {"f1.drive", 18}, {"dist.on", 1}, {"dist.type", 1}, {"dist.drive", 12}, {"dist.mix", .5f}, {"eq.on", 1}, {"eq.highFreq", 5000},
            {"eq.highGain", -6}, {"voiceMode", 2}, {"env1.release", 60}, {"quality", 1}}));
        s.push_back(make("橡皮贝斯", "贝斯", {{"a.position", 0}, {"a.warp", 7}, {"a.warpAmount", .35f}, {"b.on", 1}, {"b.position", 0},
            {"b.octave", 1}, {"b.level", 0}, {"f1.on", 0}, {"env2.attack", 0}, {"env2.decay", 350}, {"env2.sustain", .1f},
            {"env1.release", 80}, {"voiceMode", 2}, {"glide", 40}}, {{srcEnv2, tgtAWarp, .4f}}));
        s.push_back(make("尖叫主音", "主音", {{"a.table", analogSaw}, {"a.position", 1}, {"a.unison", 5}, {"a.detune", .25f}, {"f1.type", ladder},
            {"f1.cutoff", 2600}, {"f1.resonance", .6f}, {"f1.drive", 12}, {"dist.on", 1}, {"dist.type", 3}, {"dist.drive", 10}, {"dist.mix", .5f},
            {"delay.on", 1}, {"delay.mix", .2f}, {"reverb.on", 1}, {"reverb.mix", .15f}, {"voiceMode", 2}, {"glide", 60}, {"quality", 1}},
            {{srcModWheel, tgtF1Cutoff, .3f}}));
        s.push_back(make("长笛主音", "主音", {{"a.position", .15f}, {"noise.on", 1}, {"noise.type", 1}, {"noise.level", .08f}, {"noise.color", .5f},
            {"f1.type", lp12}, {"f1.cutoff", 3500}, {"env1.attack", 60}, {"env1.release", 180}, {"lfo1.rate", 5}, {"lfo1.fade", 500},
            {"reverb.on", 1}, {"reverb.mix", .25f}, {"voiceMode", 2}, {"glide", 20}}, {{srcLfo1, tgtPitch, .008f}, {srcVelocity, tgtNoiseLevel, .1f}}));
        s.push_back(make("铜管主音", "主音", {{"a.table", analogSaw}, {"a.position", .9f}, {"b.on", 1}, {"b.table", analogSaw}, {"b.position", .9f},
            {"b.fine", 6}, {"f1.type", lp24}, {"f1.cutoff", 900}, {"f1.envAmount", 36}, {"env2.attack", 60}, {"env2.decay", 400},
            {"env2.sustain", .5f}, {"env1.attack", 40}, {"env1.release", 200}, {"voiceMode", 2}, {"glide", 30}, {"reverb.on", 1},
            {"reverb.mix", .15f}}, {{srcVelocity, tgtF1Cutoff, .15f}}));
        s.push_back(make("Hoover", "主音", {{"a.table", analogSaw}, {"a.position", .9f}, {"a.unison", 9}, {"a.detune", .55f}, {"b.on", 1},
            {"b.table", pwm}, {"b.position", .5f}, {"b.octave", -1}, {"b.level", .5f}, {"f1.type", lp24}, {"f1.cutoff", 4000},
            {"env2.attack", 0}, {"env2.decay", 180}, {"env2.sustain", 0}, {"chorus.on", 1}, {"chorus.mix", .4f}, {"voiceMode", 2},
            {"glide", 150}}, {{srcEnv2, tgtPitch, -.08f}}));
        s.push_back(make("口哨", "主音", {{"a.position", 0}, {"a.octave", 1}, {"f1.on", 0}, {"env1.attack", 30}, {"env1.release", 200},
            {"lfo1.rate", 5.5f}, {"lfo1.fade", 300}, {"delay.on", 1}, {"delay.mix", .3f}, {"reverb.on", 1}, {"reverb.mix", .3f},
            {"voiceMode", 2}, {"glide", 50}}, {{srcLfo1, tgtPitch, .006f}}));
        s.push_back(make("相位主音", "主音", {{"a.table", squareSweep}, {"a.position", .5f}, {"lfo2.rate", .3f}, {"lfo2.mode", 0},
            {"f1.type", lp12}, {"f1.cutoff", 5000}, {"phaser.on", 1}, {"phaser.rate", .3f}, {"phaser.mix", .6f}, {"delay.on", 1},
            {"delay.mix", .2f}, {"voiceMode", 2}}, {{srcLfo2, tgtAPosition, .3f}}));
        s.push_back(make("日出铺底", "铺底", {{"a.table", analogSaw}, {"a.position", .8f}, {"a.unison", 7}, {"a.detune", .25f}, {"b.on", 1},
            {"b.table", harmonics}, {"b.position", .6f}, {"b.octave", 1}, {"b.level", .3f}, {"f1.type", lp12}, {"f1.cutoff", 900},
            {"f1.resonance", .2f}, {"env3.attack", 6000}, {"env3.sustain", 1}, {"env1.attack", 1200}, {"env1.release", 2500},
            {"reverb.on", 1}, {"reverb.decay", 7}, {"reverb.mix", .45f}, {"chorus.on", 1}, {"chorus.mix", .3f}, {"eq.on", 1},
            {"eq.highGain", 3}}, {{srcEnv3, tgtF1Cutoff, .45f}}));
        s.push_back(make("冰晶铺底", "铺底", {{"a.table", fmTable}, {"a.position", .4f}, {"a.warp", 5}, {"a.warpAmount", .3f}, {"b.on", 1},
            {"b.table", vowel}, {"b.position", .2f}, {"b.octave", 1}, {"b.level", .25f}, {"lfo1.rate", .1f}, {"lfo1.mode", 0},
            {"f1.type", lp12}, {"f1.cutoff", 7000}, {"env1.attack", 900}, {"env1.release", 3000}, {"delay.on", 1}, {"delay.division", 2},
            {"delay.mix", .25f}, {"reverb.on", 1}, {"reverb.decay", 8}, {"reverb.mix", .5f}, {"eq.on", 1}, {"eq.lowFreq", 200},
            {"eq.lowGain", -8}}, {{srcLfo1, tgtAPosition, .3f}}));
        s.push_back(make("宽广弦乐", "铺底", {{"a.table", analogSaw}, {"a.position", .85f}, {"a.unison", 9}, {"a.detune", .18f}, {"b.on", 1},
            {"b.table", analogSaw}, {"b.position", .85f}, {"b.octave", -1}, {"b.unison", 3}, {"b.level", .4f}, {"f1.type", lp24},
            {"f1.cutoff", 2800}, {"f1.keytrack", .5f}, {"env1.attack", 500}, {"env1.release", 1200}, {"lfo1.rate", 5}, {"lfo1.fade", 800},
            {"chorus.on", 1}, {"chorus.mix", .35f}, {"reverb.on", 1}, {"reverb.decay", 4}, {"reverb.mix", .35f}, {"comp.on", 1},
            {"comp.depth", .4f}}, {{srcLfo1, tgtPitch, .005f}}));
        s.push_back(make("低语铺底", "铺底", {{"noise.on", 1}, {"noise.type", 1}, {"noise.level", .25f}, {"noise.color", -.3f},
            {"a.table", vowel}, {"a.position", .5f}, {"a.unison", 4}, {"f1.type", bp}, {"f1.cutoff", 900}, {"f1.resonance", .3f},
            {"lfo1.shape", 6}, {"lfo1.rate", .2f}, {"lfo1.mode", 0}, {"env1.attack", 1500}, {"env1.release", 3000}, {"reverb.on", 1},
            {"reverb.decay", 10}, {"reverb.mix", .55f}}, {{srcLfo1, tgtF1Cutoff, .2f}}));
        s.push_back(make("Juno 合唱铺底", "铺底", {{"a.table", pwm}, {"a.position", .5f}, {"lfo1.rate", .6f}, {"lfo1.mode", 0}, {"sub.on", 1},
            {"sub.shape", 3}, {"sub.level", .3f}, {"f1.type", lp24}, {"f1.cutoff", 2200}, {"f1.resonance", .2f}, {"env1.attack", 200},
            {"env1.release", 900}, {"chorus.on", 1}, {"chorus.rate", .5f}, {"chorus.depth", .8f}, {"chorus.mix", .5f}, {"reverb.on", 1},
            {"reverb.mix", .25f}}, {{srcLfo1, tgtAPosition, .25f}}));
        s.push_back(make("暗涌", "铺底", {{"a.table", digital}, {"a.position", .3f}, {"a.unison", 5}, {"b.on", 1}, {"b.table", digital},
            {"b.position", .7f}, {"b.semi", 7}, {"b.level", .8f}, {"lfo1.rate", .05f}, {"lfo1.mode", 0}, {"lfo2.rate", .08f}, {"lfo2.mode", 0},
            {"a.level", 1}, {"f1.type", ladder}, {"f1.cutoff", 1100}, {"f1.resonance", .3f}, {"env1.attack", 900}, {"env1.release", 4000},
            {"phaser.on", 1}, {"phaser.mix", .4f}, {"reverb.on", 1}, {"reverb.decay", 9}, {"reverb.mix", .5f}},
            {{srcLfo1, tgtAPosition, .4f}, {srcLfo2, tgtBPosition, .4f}}));
        s.push_back(make("House 风琴", "键盘", {{"a.table", organ}, {"a.position", .45f}, {"a.randomPhase", 0}, {"f1.type", lp12},
            {"f1.cutoff", 3000}, {"env1.attack", 1}, {"env1.decay", 350}, {"env1.sustain", .5f}, {"env1.release", 80}, {"comp.on", 1},
            {"comp.depth", .5f}, {"reverb.on", 1}, {"reverb.mix", .15f}}));
        s.push_back(make("钟琴", "键盘", {{"a.position", 0}, {"a.warp", 7}, {"a.warpAmount", .25f}, {"a.fmSource", 3}, {"c.on", 1},
            {"c.position", 0}, {"c.octave", 2}, {"c.semi", 4}, {"c.level", 0}, {"f1.on", 0}, {"env1.attack", 0}, {"env1.decay", 1800},
            {"env1.sustain", 0}, {"env1.release", 1200}, {"env2.attack", 0}, {"env2.decay", 600}, {"env2.sustain", 0}, {"reverb.on", 1},
            {"reverb.decay", 3}, {"reverb.mix", .3f}}, {{srcEnv2, tgtAWarp, .3f}}));
        s.push_back(make("Stab 和弦", "拨奏", {{"a.table", analogSaw}, {"a.position", .95f}, {"a.unison", 5}, {"a.detune", .2f}, {"b.on", 1},
            {"b.table", analogSaw}, {"b.position", .95f}, {"b.semi", 7}, {"b.level", .6f}, {"c.on", 1}, {"c.table", analogSaw},
            {"c.position", .95f}, {"c.octave", 1}, {"c.level", .4f}, {"f1.type", lp24}, {"f1.cutoff", 1800}, {"f1.envAmount", 30},
            {"env2.attack", 0}, {"env2.decay", 350}, {"env2.sustain", 0}, {"env1.attack", 0}, {"env1.decay", 550}, {"env1.sustain", 0},
            {"env1.release", 250}, {"comp.on", 1}, {"comp.depth", .6f}, {"reverb.on", 1}, {"reverb.mix", .25f}}));
        s.push_back(make("Future 拨弦", "拨奏", {{"a.table", analogSaw}, {"a.position", 1}, {"a.unison", 7}, {"a.detune", .3f}, {"f1.type", lp24},
            {"f1.cutoff", 400}, {"f1.envAmount", 60}, {"env2.attack", 0}, {"env2.decay", 200}, {"env2.sustain", 0}, {"env1.attack", 0},
            {"env1.decay", 500}, {"env1.sustain", 0}, {"env1.release", 250}, {"comp.on", 1}, {"comp.depth", .8f}, {"delay.on", 1},
            {"delay.division", 6}, {"delay.mix", .25f}, {"reverb.on", 1}, {"reverb.mix", .25f}, {"eq.on", 1}, {"eq.highGain", 3}}));
        s.push_back(make("卡林巴", "拨奏", {{"a.position", 0}, {"b.on", 1}, {"b.position", 0}, {"b.octave", 2}, {"b.semi", 5}, {"b.level", .15f},
            {"noise.on", 1}, {"noise.level", 0}, {"noise.color", .4f}, {"f1.on", 0}, {"env1.attack", 0}, {"env1.decay", 900},
            {"env1.sustain", 0}, {"env1.release", 500}, {"env2.attack", 0}, {"env2.decay", 40}, {"env2.sustain", 0}, {"reverb.on", 1},
            {"reverb.mix", .25f}}, {{srcEnv2, tgtNoiseLevel, .3f}, {srcEnv2, tgtBLevel, .3f}}));
        s.push_back(make("FM 古钢琴", "键盘", {{"a.position", 0}, {"a.warp", 7}, {"a.warpAmount", .2f}, {"b.on", 1}, {"b.position", 0},
            {"b.octave", 1}, {"b.level", 0}, {"f1.on", 0}, {"env1.attack", 0}, {"env1.decay", 2500}, {"env1.sustain", .1f},
            {"env1.release", 500}, {"env2.attack", 0}, {"env2.decay", 700}, {"env2.sustain", .05f}, {"velocity", .8f}, {"comp.on", 1},
            {"comp.depth", .3f}, {"reverb.on", 1}, {"reverb.mix", .2f}}, {{srcEnv2, tgtAWarp, .3f}, {srcVelocity, tgtAWarp, .2f}}));
        s.push_back(make("梳状吉他", "拨奏", {{"a.on", 0}, {"noise.on", 1}, {"noise.level", 0}, {"noise.color", .3f}, {"env2.attack", 0},
            {"env2.decay", 45}, {"env2.sustain", 0}, {"f1.type", combPlus}, {"f1.cutoff", 261.63f}, {"f1.resonance", .95f}, {"f1.keytrack", 1},
            {"f2.on", 1}, {"f2.type", lp12}, {"f2.cutoff", 5000}, {"filterRouting", 1}, {"env1.attack", 0}, {"env1.decay", 3000},
            {"env1.sustain", 0}, {"env1.release", 600}, {"dist.on", 1}, {"dist.type", 3}, {"dist.drive", 12}, {"dist.mix", .5f},
            {"comp.on", 1}, {"comp.depth", .8f}, {"comp.gain", 6}, {"reverb.on", 1}, {"reverb.mix", .2f}}, {{srcEnv2, tgtNoiseLevel, 1}}));
        s.push_back(make("Lo-fi 键盘", "键盘", {{"a.table", pwm}, {"a.position", .3f}, {"b.on", 1}, {"b.position", 0}, {"b.level", .5f},
            {"f1.type", lp12}, {"f1.cutoff", 2200}, {"env1.attack", 2}, {"env1.decay", 1200}, {"env1.sustain", .4f}, {"env1.release", 300},
            {"dist.on", 1}, {"dist.type", 4}, {"dist.drive", 14}, {"dist.mix", .3f}, {"chorus.on", 1}, {"chorus.rate", .3f},
            {"chorus.depth", .7f}, {"chorus.mix", .4f}, {"eq.on", 1}, {"eq.lowGain", -3}, {"eq.highFreq", 5000}, {"eq.highGain", -6}}));
        s.push_back(make("Trance 门限", "音序", {{"a.table", analogSaw}, {"a.position", 1}, {"a.unison", 7}, {"a.detune", .3f},
            {"f1.type", lp12}, {"f1.cutoff", 6000}, {"lfo1.shape", 4}, {"lfo1.sync", 1}, {"lfo1.division", 11}, {"lfo1.mode", 1},
            {"env1.attack", 5}, {"env1.release", 300}, {"comp.on", 1}, {"comp.depth", .5f}, {"delay.on", 1}, {"delay.mix", .2f},
            {"reverb.on", 1}, {"reverb.mix", .2f}}, {{srcLfo1, tgtAmp, .9f}}));
        s.push_back(make("TB 序列", "音序", {{"f1.type", ladder}, {"f1.cutoff", 400}, {"f1.resonance", .75f}, {"f1.envAmount", 54},
            {"env2.attack", 0}, {"env2.decay", 180}, {"env2.sustain", 0}, {"env1.decay", 300}, {"env1.sustain", .6f}, {"env1.release", 50},
            {"dist.on", 1}, {"dist.type", 3}, {"dist.drive", 12}, {"dist.mix", .5f}, {"voiceMode", 2}, {"glide", 60}, {"quality", 1},
            {"delay.on", 1}, {"delay.division", 5}, {"delay.mix", .15f}}, {{srcVelocity, tgtF1Cutoff, .15f}}));
        s.push_back(make("弹跳琶音", "音序", {{"a.table", squareSweep}, {"a.position", .5f}, {"env2.attack", 0}, {"env2.decay", 150},
            {"env2.sustain", 0}, {"f1.type", lp24}, {"f1.cutoff", 1200}, {"f1.envAmount", 30}, {"env1.decay", 300}, {"env1.sustain", .1f},
            {"env1.release", 150}, {"delay.on", 1}, {"delay.division", 5}, {"delay.mix", .3f}}, {{srcEnv2, tgtAPosition, .5f}}));
        s.push_back(make("下降音效", "音效", {{"noise.on", 1}, {"noise.level", .4f}, {"a.table", analogSaw}, {"a.unison", 5}, {"a.detune", .4f},
            {"f1.type", lp12}, {"f1.cutoff", 8000}, {"f1.resonance", .4f}, {"env3.attack", 0}, {"env3.decay", 3000}, {"env3.sustain", 0},
            {"env1.attack", 5}, {"env1.release", 1500}, {"reverb.on", 1}, {"reverb.decay", 5}, {"reverb.mix", .4f}},
            {{srcEnv3, tgtPitch, .5f}, {srcEnv3, tgtF1Cutoff, .3f}}));
        s.push_back(make("激光", "音效", {{"a.position", 0}, {"f1.on", 0}, {"env2.attack", 0}, {"env2.decay", 120}, {"env2.sustain", 0},
            {"env1.attack", 0}, {"env1.decay", 250}, {"env1.sustain", 0}, {"env1.release", 100}, {"dist.on", 1}, {"dist.type", 2},
            {"dist.drive", 14}, {"dist.mix", .6f}, {"delay.on", 1}, {"delay.mix", .25f}, {"quality", 1}}, {{srcEnv2, tgtPitch, .8f}}));
        s.push_back(make("风声", "音效", {{"a.on", 0}, {"noise.on", 1}, {"noise.type", 0}, {"noise.level", 1}, {"noise.route", 2},
            {"f1.type", bp}, {"f1.cutoff", 700}, {"f1.resonance", .4f}, {"f2.on", 1}, {"f2.type", bp}, {"f2.cutoff", 2400}, {"f2.resonance", .35f},
            {"lfo1.shape", 6}, {"lfo1.rate", .2f}, {"lfo1.mode", 0}, {"lfo2.shape", 6}, {"lfo2.rate", .13f}, {"lfo2.mode", 0},
            {"env1.attack", 800}, {"env1.release", 2000}, {"reverb.on", 1}, {"reverb.mix", .5f}},
            {{srcLfo1, tgtF1Cutoff, .4f}, {srcLfo2, tgtF2Cutoff, .3f}}));
        // Output levels balanced by measurement (tests/test_builtin_synth.py, presets group): bass and lead
        // notes or a C major triad peak around -6 dBFS.
        struct Level { const char* name; float value; };
        const Level masters[]{{"次低音", -1}, {"Reese 贝斯", -2}, {"酸性 303", -3}, {"摇摆贝斯", -4},
            {"FM 贝斯", 1}, {"拨弦贝斯", -3}, {"808 长音", 0}, {"超级锯齿", -7}, {"方波主音", -3}, {"同步主音", 1}, {"8bit 芯片", 1},
            {"温暖单音", -1}, {"温暖铺底", -4}, {"玻璃铺底", 0}, {"弦乐群", -5}, {"人声合唱", -4}, {"演变氛围", 1}, {"暗色铺底", -3},
            {"拨弦", -2}, {"FM 钟声", -5}, {"电钢琴", -4}, {"风琴", -5}, {"竖琴", -3}, {"琶音锯齿", -4}, {"门限铺底", -12},
            {"上升音效", -3}, {"噪声扫频", 1}, {"元音主音", -2}, {"梳状拨弦", 12}, {"咆哮贝斯", 0},
            {"OTT 中音贝斯", -3}, {"颗粒贝斯", 0}, {"深海次低", -4}, {"80 年代合成贝斯", -2}, {"失真方波贝斯", 5}, {"橡皮贝斯", 4},
            {"尖叫主音", 5}, {"长笛主音", 5}, {"铜管主音", -2}, {"Hoover", -3}, {"口哨", 5}, {"相位主音", 0},
            {"日出铺底", -1}, {"冰晶铺底", -1}, {"宽广弦乐", -1}, {"低语铺底", 1}, {"Juno 合唱铺底", -4}, {"暗涌", 3},
            {"House 风琴", -2}, {"钟琴", -2}, {"Stab 和弦", -5}, {"Future 拨弦", 2}, {"卡林巴", -5}, {"FM 古钢琴", -4},
            {"梳状吉他", 2}, {"Lo-fi 键盘", -3}, {"Trance 门限", -5}, {"TB 序列", 1}, {"弹跳琶音", -2}, {"下降音效", -6},
            {"激光", 2}, {"风声", 2}};
        for (const auto& [name, level] : masters) {
            auto found = std::find_if(s.begin(), s.end(), [&](const auto& sound) { return std::string_view(sound.name) == name; });
            if (found == s.end()) problems().push_back(std::string("level for unknown preset ") + name);
            else found->values[master] = level;
        }
        return s;
    }();
    return sounds;
}
}
