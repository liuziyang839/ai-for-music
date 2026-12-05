// SFZ and SF2 parsing and sample loading for afm_multisample (see MultisampleDSP.h).
#include "MultisampleDSP.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <stdexcept>
#include <thread>

namespace afm::multisample {
using namespace juce;
namespace {
[[noreturn]] void fail(const String& message) { throw std::runtime_error(message.toStdString()); }

// ---------------- SFZ text expansion ----------------
// The text stage works on UTF-8 bytes in std::string: every delimiter is ASCII, and juce::String indexing and
// appending are linear per call (UTF-8 walk, exact-size reallocation), which made large libraries quadratic.
bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
bool identifierChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$' || (unsigned char)c >= 0x80;
}
std::string trimmed(const std::string& text, size_t begin, size_t end) {
    while (begin < end && space(text[begin])) ++begin;
    while (end > begin && space(text[end - 1])) --end;
    return text.substr(begin, end - begin);
}
String fromBytes(const std::string& text) { return String::fromUTF8(text.data(), (int)text.size()); }

std::string stripComments(const std::string& text) {
    std::string result;
    result.reserve(text.size());
    for (size_t p = 0, n = text.size(); p < n;) {
        const auto c = text[p];
        if (c == '/' && p + 1 < n && text[p + 1] == '/') { while (p < n && text[p] != '\n') ++p; continue; }
        if (c == '/' && p + 1 < n && text[p + 1] == '*') {
            const auto close = text.find("*/", p + 2);
            p = close == std::string::npos ? n : close + 2;
            result += ' ';
            continue;
        }
        result += c;
        ++p;
    }
    return result;
}

class SfzExpander {
public:
    SfzExpander(File base, Instrument& target) : folder(std::move(base)), instrument(target) {}
    std::string expand(const File& file, int depth) {
        if (depth > 16) { instrument.problems.add("#include nested too deeply: " + file.getFileName()); return {}; }
        if (!file.existsAsFile()) { instrument.problems.add("missing include: " + file.getFullPathName()); return {}; }
        const auto key = file.getFullPathName();
        auto cached = files.find(key);  // libraries include the same region list many times
        if (cached == files.end()) cached = files.emplace(key, stripComments(file.loadFileAsString().toStdString())).first;
        std::string output;
        expandText(cached->second, depth, output);
        return output;
    }
private:
    void substitute(const std::string& text, size_t begin, size_t end, std::string& out) const {
        if (defines.empty() || text.find('$', begin) >= end) { out.append(text, begin, end - begin); return; }
        for (size_t i = begin; i < end;) {
            if (text[i] != '$') { out += text[i++]; continue; }
            size_t j = i + 1;
            while (j < end && identifierChar(text[j]) && text[j] != '$') ++j;
            // Maximal munch first, then shorter prefixes ($VEL.$EXT, $NAME01 with only $NAME defined).
            bool replaced = false;
            for (size_t k = j; k > i + 1 && !replaced; --k)
                if (const auto found = defines.find(text.substr(i, k - i)); found != defines.end()) {
                    out += found->second; i = k; replaced = true;
                }
            if (!replaced) { out += '$'; ++i; }
        }
    }
    std::string substituted(const std::string& text, size_t begin, size_t end) const {
        std::string out;
        substitute(text, begin, end, out);
        return out;
    }
    void expandText(const std::string& text, int depth, std::string& output) {
        for (size_t lineStart = 0, n = text.size(); lineStart < n;) {
            auto end = text.find_first_of("\r\n", lineStart);  // \n, \r\n and lone \r, like StringArray::fromLines
            if (end == std::string::npos) end = n;
            const auto next = end + (end + 1 < n && text[end] == '\r' && text[end + 1] == '\n' ? 2 : 1);
            auto position = lineStart;
            while (position < end) {
                auto define = text.find("#define", position), include = text.find("#include", position);
                if (define >= end) define = std::string::npos;
                if (include >= end) include = std::string::npos;
                const auto directive = std::min(define, include);
                if (directive == std::string::npos) { substitute(text, position, end, output); break; }
                substitute(text, position, directive, output);
                output += ' ';
                if (directive == define) {
                    auto nameStart = directive + 7;
                    while (nameStart < end && space(text[nameStart])) ++nameStart;
                    auto nameEnd = nameStart;
                    while (nameEnd < end && identifierChar(text[nameEnd])) ++nameEnd;
                    if (nameEnd > nameStart && text[nameStart] == '$') {
                        const auto value = trimmed(text, nameEnd, end);
                        defines[text.substr(nameStart, nameEnd - nameStart)] = substituted(value, 0, value.size());
                    }
                    position = end;
                } else {
                    const auto open = text.find('"', directive + 8);
                    const auto close = open >= end ? std::string::npos : text.find('"', open + 1);
                    if (close >= end) {
                        instrument.problems.add("malformed #include: " + fromBytes(trimmed(text, lineStart, end)));
                        position = end;
                        continue;
                    }
                    auto path = substituted(text, open + 1, close);
                    std::replace(path.begin(), path.end(), '\\', '/');
                    output += '\n';
                    output += expand(folder.getChildFile(fromBytes(path)), depth + 1);
                    output += '\n';
                    position = close + 1;
                }
            }
            output += '\n';
            lineStart = next;
        }
    }
    File folder;
    Instrument& instrument;
    std::map<std::string, std::string> defines;
    std::map<String, std::string> files;
};

// ---------------- SFZ tokens ----------------
struct Token { bool header; String name, value; };
std::vector<Token> tokenize(const std::string& text) {
    std::vector<Token> tokens;
    const size_t length = text.size();
    size_t i = 0;
    while (i < length) {
        const auto c = text[i];
        if (space(c)) { ++i; continue; }
        if (c == '<') {
            const auto close = text.find('>', i);
            if (close == std::string::npos) break;
            tokens.push_back({true, fromBytes(trimmed(text, i + 1, close)).toLowerCase(), {}});
            i = close + 1;
            continue;
        }
        size_t j = i;
        while (j < length && identifierChar(text[j])) ++j;
        if (j == i || j >= length || text[j] != '=') {  // stray text: skip to the next whitespace
            while (i < length && !space(text[i]) && text[i] != '<') ++i;
            if (i == j) ++i;
            continue;
        }
        const auto name = fromBytes(text.substr(i, j - i));
        size_t k = j + 1, end = k;
        while (k < length) {
            const auto v = text[k];
            if (v == '\n' || v == '\r' || v == '<') break;
            if (space(v)) {
                size_t m = k;
                while (m < length && (text[m] == ' ' || text[m] == '\t')) ++m;
                size_t n = m;
                while (n < length && identifierChar(text[n])) ++n;
                if (n > m && n < length && text[n] == '=') break;
                k = m;
                continue;
            }
            end = ++k;
        }
        tokens.push_back({false, name, fromBytes(trimmed(text, j + 1, end))});
        i = k;
    }
    return tokens;
}

bool ccSuffix(const String& name, const String& prefix, int& number) {
    if (!name.startsWith(prefix)) return false;
    const auto rest = name.substring(prefix.length());
    if (rest.isEmpty() || !rest.containsOnly("0123456789")) return false;
    number = rest.getIntValue();
    return number >= 0 && number < 128;
}

struct ModName { const char* prefix; CcTarget target; float scale; };
// Both the v2 "_onccN" form and the v1 "ccN" forms.
const ModName modNames[]{
    {"amplitude_oncc", CcTarget::amplitude, 1}, {"amplitude_cc", CcTarget::amplitude, 1},
    {"volume_oncc", CcTarget::volume, 1}, {"gain_oncc", CcTarget::volume, 1}, {"gain_cc", CcTarget::volume, 1}, {"volume_cc", CcTarget::volume, 1},
    {"pan_oncc", CcTarget::pan, 1}, {"pan_cc", CcTarget::pan, 1},
    {"amp_veltrack_oncc", CcTarget::ampVeltrack, 1}, {"amp_veltrack_cc", CcTarget::ampVeltrack, 1},
    {"ampeg_delay_oncc", CcTarget::delay, 1}, {"ampeg_delaycc", CcTarget::delay, 1},
    {"ampeg_attack_oncc", CcTarget::attack, 1}, {"ampeg_attackcc", CcTarget::attack, 1},
    {"ampeg_hold_oncc", CcTarget::hold, 1}, {"ampeg_holdcc", CcTarget::hold, 1},
    {"ampeg_decay_oncc", CcTarget::decay, 1}, {"ampeg_decaycc", CcTarget::decay, 1},
    {"ampeg_sustain_oncc", CcTarget::sustain, 1}, {"ampeg_sustaincc", CcTarget::sustain, 1},
    {"ampeg_release_oncc", CcTarget::release, 1}, {"ampeg_releasecc", CcTarget::release, 1},
    {"offset_oncc", CcTarget::offset, 1}, {"offset_cc", CcTarget::offset, 1},
    {"pitch_oncc", CcTarget::pitch, 1}, {"tune_oncc", CcTarget::pitch, 1}, {"pitch_cc", CcTarget::pitch, 1},
    {"cutoff_oncc", CcTarget::cutoff, 1}, {"cutoff_cc", CcTarget::cutoff, 1},
    {"resonance_oncc", CcTarget::resonance, 1}, {"resonance_cc", CcTarget::resonance, 1},
};
bool modulationTarget(const String& base, CcTarget& target) {
    for (const auto& mod : modNames) {
        String prefix(mod.prefix);
        if (prefix.endsWith("_oncc")) prefix = prefix.dropLastCharacters(5);
        else if (prefix.endsWith("_cc")) prefix = prefix.dropLastCharacters(3);
        else prefix = prefix.dropLastCharacters(2);
        if (base == prefix) { target = mod.target; return true; }
    }
    return false;
}

FilterType filterType(const String& value, bool& known) {
    known = true;
    if (value == "lpf_1p") return FilterType::lpf1;
    if (value == "lpf_2p" || value == "lpf_2p_sv") return FilterType::lpf2;
    if (value == "lpf_4p" || value == "lpf_6p") return FilterType::lpf4;
    if (value == "hpf_1p") return FilterType::hpf1;
    if (value == "hpf_2p" || value == "hpf_2p_sv") return FilterType::hpf2;
    if (value == "hpf_4p" || value == "hpf_6p") return FilterType::hpf4;
    if (value == "bpf_1p" || value == "bpf_2p" || value == "bpf_2p_sv") return FilterType::bpf2;
    if (value == "brf_1p" || value == "brf_2p" || value == "brf_2p_sv") return FilterType::brf2;
    known = false;
    return FilterType::lpf2;
}

struct RegionBuild {
    Region region;
    String sample;
    std::vector<std::pair<std::pair<CcTarget, int>, int>> curves;
    String keyswitchLabel;
};

class SfzBuilder {
public:
    SfzBuilder(Instrument& target, File base) : instrument(target), folder(std::move(base)) {}
    void control(const String& name, const String& value) {
        int number = 0;
        if (name == "default_path") defaultPath = value.replaceCharacter('\\', '/');
        else if (name == "note_offset") instrument.noteOffset += value.getIntValue();
        else if (name == "octave_offset") instrument.noteOffset += 12 * value.getIntValue();
        else if (ccSuffix(name, "set_cc", number)) instrument.initialCc[(size_t)number] = jlimit(0.0f, 1.0f, value.getFloatValue() / 127);
        else if (ccSuffix(name, "set_hdcc", number)) instrument.initialCc[(size_t)number] = jlimit(0.0f, 1.0f, value.getFloatValue());
        else if (ccSuffix(name, "label_cc", number)) instrument.ccLabels[number] = value;
        else if (name.startsWith("label_key") || name == "hint_ram_based" || name.startsWith("hint_")) {}
        else unsupported(name);
    }
    void apply(RegionBuild& build, const String& name, const String& value) {
        auto& r = build.region;
        const auto number = value.getFloatValue();
        int cc = 0;
        if (name == "sample") build.sample = value;
        else if (name == "key") { const auto key = noteNumber(value); r.loKey = r.hiKey = key; r.keycenter = key; }
        else if (name == "lokey") r.loKey = noteNumber(value);
        else if (name == "hikey") r.hiKey = noteNumber(value);
        else if (name == "pitch_keycenter") r.keycenter = value.equalsIgnoreCase("sample") ? -1 : noteNumber(value);
        else if (name == "pitch_keytrack") r.keytrack = number;
        else if (name == "tune" || name == "pitch") r.tune = number;
        else if (name == "transpose") r.transpose = value.getIntValue();
        else if (name == "bend_up" || name == "bendup") r.bendUp = number;
        else if (name == "bend_down" || name == "benddown") r.bendDown = number;
        else if (name == "lovel") r.loVel = value.getIntValue();
        else if (name == "hivel") r.hiVel = value.getIntValue();
        else if (name == "volume" || name == "gain") r.volume = number;
        else if (name == "amplitude") r.amplitude = number;
        else if (name == "pan") r.pan = number;
        else if (name == "width") r.width = number;
        else if (name == "amp_veltrack") r.ampVeltrack = number;
        else if (ccSuffix(name, "amp_velcurve_", cc)) {
            r.velocityCurve.erase(std::remove_if(r.velocityCurve.begin(), r.velocityCurve.end(), [cc](auto& p) { return p.first == cc; }),
                r.velocityCurve.end());
            r.velocityCurve.push_back({cc, number});
            std::sort(r.velocityCurve.begin(), r.velocityCurve.end());
        }
        else if (name.startsWith("ampeg_") && envelope(r.amp, name.substring(6), number)) {}
        else if (name.startsWith("fileg_") && envelope(r.filterEnvelope, name.substring(6), number)) {}
        else if (name == "fileg_depth") r.filterEnvelopeDepth = number;
        else if (name.startsWith("pitcheg_") && envelope(r.pitchEnvelope, name.substring(8), number)) {}
        else if (name == "pitcheg_depth") r.pitchEnvelopeDepth = number;
        else if (lfo(r, name, number)) {}
        else if (name == "fil_type" || name == "filtype") {
            bool known = false;
            r.filter = filterType(value.toLowerCase(), known);
            if (!known) unsupported("fil_type=" + value);
        }
        else if (name == "cutoff") { r.cutoff = number; if (r.filter == FilterType::none) r.filter = FilterType::lpf2; }
        else if (name == "resonance") r.resonance = number;
        else if (name == "fil_keytrack") r.filterKeytrack = number;
        else if (name == "fil_keycenter") r.filterKeycenter = noteNumber(value);
        else if (name == "fil_veltrack") r.filterVeltrack = number;
        else if (name == "trigger") {
            const auto t = value.toLowerCase();
            r.trigger = t == "release" ? Trigger::release : t == "release_key" ? Trigger::releaseKey
                : t == "first" ? Trigger::first : t == "legato" ? Trigger::legato : Trigger::attack;
        }
        else if (name == "rt_decay") r.rtDecay = number;
        else if (name == "offset") r.offset = std::max<int64_t>(0, value.getLargeIntValue());
        else if (name == "end") r.end = value.getLargeIntValue();
        else if (name == "loop_mode" || name == "loopmode") {
            const auto mode = value.toLowerCase();
            r.loopMode = mode == "one_shot" ? LoopMode::oneShot : mode == "loop_continuous" ? LoopMode::continuous
                : mode == "loop_sustain" ? LoopMode::sustain : LoopMode::none;
        }
        else if (name == "loop_start" || name == "loopstart") r.loopStart = value.getLargeIntValue();
        else if (name == "loop_end" || name == "loopend") r.loopEnd = value.getLargeIntValue();
        else if (name == "delay") r.delay = number;
        else if (name == "seq_length") r.seqLength = std::max(1, value.getIntValue());
        else if (name == "seq_position") r.seqPosition = std::max(1, value.getIntValue());
        else if (name == "lorand") r.loRand = number;
        else if (name == "hirand") r.hiRand = number;
        else if (name == "group") r.group = value.getLargeIntValue();
        else if (name == "off_by" || name == "offby") { r.offBy = value.getLargeIntValue(); r.hasOffBy = true; }
        else if (name == "off_mode") {
            const auto mode = value.toLowerCase();
            r.offMode = mode == "normal" ? OffMode::normal : mode == "time" ? OffMode::time : OffMode::fast;
        }
        else if (name == "off_time") { r.offTime = std::max(0.0f, number); r.offMode = OffMode::time; }
        else if (name == "polyphony") r.polyphony = value.getIntValue();
        else if (name == "note_polyphony") r.notePolyphony = value.getIntValue();
        else if (ccSuffix(name, "locc", cc)) condition(r.conditions, cc, number / 127, true);
        else if (ccSuffix(name, "hicc", cc)) condition(r.conditions, cc, number / 127, false);
        else if (ccSuffix(name, "lohdcc", cc)) condition(r.conditions, cc, number, true);
        else if (ccSuffix(name, "hihdcc", cc)) condition(r.conditions, cc, number, false);
        else if (ccSuffix(name, "on_locc", cc)) condition(r.ccTriggers, cc, number / 127, true);
        else if (ccSuffix(name, "on_hicc", cc)) condition(r.ccTriggers, cc, number / 127, false);
        else if (ccSuffix(name, "on_lohdcc", cc)) condition(r.ccTriggers, cc, number, true);
        else if (ccSuffix(name, "on_hihdcc", cc)) condition(r.ccTriggers, cc, number, false);
        else if (name == "sw_lokey") instrument.keyswitchLow = instrument.keyswitchLow < 0 ? noteNumber(value) : std::min(instrument.keyswitchLow, noteNumber(value));
        else if (name == "sw_hikey") instrument.keyswitchHigh = std::max(instrument.keyswitchHigh, noteNumber(value));
        else if (name == "sw_default") instrument.keyswitchDefault = noteNumber(value);
        else if (name == "sw_last") r.swLast = noteNumber(value);
        else if (name == "sw_label") build.keyswitchLabel = value;
        else if (name.contains("_curvecc")) {
            CcTarget target{};
            const auto base = name.upToLastOccurrenceOf("_curvecc", false, false);
            if (modulationTarget(base, target) && ccSuffix(name, base + "_curvecc", cc)) build.curves.push_back({{target, cc}, value.getIntValue()});
            else unsupported(name.upToLastOccurrenceOf("cc", true, false) + "N");
        }
        else if (modulation(r, name, number)) {}
        else if (name.endsWith("_label") || name == "note_selfmask" || name == "ampeg_dynamic" || name.startsWith("hint_")
                 || name == "rt_dead" || name == "sw_vel" || name == "count") {}
        else unsupported(name.trimCharactersAtEnd("0123456789"));
    }
    void finish(RegionBuild& build, std::map<String, int>& sampleIndex) {
        auto& r = build.region;
        for (const auto& [key, curve] : build.curves)
            for (auto& mod : r.modulations) if (mod.target == key.first && mod.cc == key.second) mod.curve = curve;
        if (build.sample.isEmpty()) { ++instrument.missingSamples; return; }
        if (build.sample.startsWithChar('*')) { unsupported("sample=" + build.sample); return; }
        const auto relative = (defaultPath + build.sample.replaceCharacter('\\', '/')).trimCharactersAtStart("/");
        const auto file = File::isAbsolutePath(relative) ? File(relative) : folder.getChildFile(relative);
        const auto key = file.getFullPathName().toLowerCase();
        auto found = sampleIndex.find(key);
        if (found == sampleIndex.end()) {
            auto data = std::make_unique<SampleData>();
            data->path = file.getFullPathName();
            found = sampleIndex.emplace(key, (int)instrument.samples.size()).first;
            instrument.samples.push_back(std::move(data));
        }
        r.sample = found->second;
        if (r.swLast >= 0 && build.keyswitchLabel.isNotEmpty()) instrument.keyswitchLabels[r.swLast] = build.keyswitchLabel;
        instrument.regions.push_back(r);
    }
    void unsupported(const String& name) { ++instrument.unsupported[name]; }
private:
    static bool envelope(Envelope& e, const String& stage, float value) {
        if (stage == "delay") e.delay = value; else if (stage == "start") e.start = value; else if (stage == "attack") e.attack = value;
        else if (stage == "hold") e.hold = value; else if (stage == "decay") e.decay = value; else if (stage == "sustain") e.sustain = value;
        else if (stage == "release") e.release = value; else return false;
        return true;
    }
    // SFZ v1 LFOs: amplfo_* (depth in dB), pitchlfo_* and fillfo_* (depth in cents).
    static bool lfo(Region& r, const String& name, float value) {
        static const char* const prefixes[]{"amplfo_", "pitchlfo_", "fillfo_"};
        for (size_t i = 0; i < 3; ++i) {
            if (!name.startsWith(prefixes[i])) continue;
            auto& o = r.lfos[i];
            const auto stage = name.fromFirstOccurrenceOf("_", false, false);
            if (stage == "delay") o.delay = std::max(0.0f, value);
            else if (stage == "fade") o.fade = std::max(0.0f, value);
            else if (stage == "freq") o.freq = jlimit(0.0f, 100.0f, value);
            else if (stage == "depth") (i == 0 ? o.volume : i == 1 ? o.pitch : o.cutoff) = i == 0 ? jlimit(-48.0f, 48.0f, value) : jlimit(-9600.0f, 9600.0f, value);
            else return false;
            return true;
        }
        return false;
    }
    static void condition(std::vector<CcRange>& list, int cc, float value, bool low) {
        auto found = std::find_if(list.begin(), list.end(), [cc](const auto& c) { return c.cc == cc; });
        if (found == list.end()) { list.push_back({cc, 0, 1}); found = list.end() - 1; }
        (low ? found->low : found->high) = value;
    }
    static bool modulation(Region& r, const String& name, float value) {
        for (const auto& mod : modNames) {
            int cc = 0;
            if (!ccSuffix(name, mod.prefix, cc)) continue;
            auto found = std::find_if(r.modulations.begin(), r.modulations.end(), [&](const auto& m) { return m.target == mod.target && m.cc == cc; });
            if (found == r.modulations.end()) r.modulations.push_back({mod.target, cc, value * mod.scale, mod.target == CcTarget::pan ? 1 : 0});
            else found->amount = value * mod.scale;
            return true;
        }
        return false;
    }
    Instrument& instrument;
    File folder;
    String defaultPath;
};

std::shared_ptr<Instrument> parseSfz(const File& file) {
    auto instrument = std::make_shared<Instrument>();
    instrument->format = "sfz";
    instrument->name = file.getFileNameWithoutExtension();
    instrument->path = file.getFullPathName();
    SfzExpander expander(file.getParentDirectory(), *instrument);
    const auto tokens = tokenize(expander.expand(file, 0));
    SfzBuilder builder(*instrument, file.getParentDirectory());
    std::vector<std::pair<String, String>> global, master, group, region;
    std::map<String, int> sampleIndex;
    String header;
    Curve curve;
    int curveIndex = -1;
    const auto flush = [&] {
        if (header == "region") {
            RegionBuild build;
            for (const auto* list : {&global, &master, &group, &region})
                for (const auto& [name, value] : *list) builder.apply(build, name, value);
            builder.finish(build, sampleIndex);
        } else if (header == "curve" && curveIndex >= 0) {
            // Interpolate between the defined points; undefined ends default to 0 and 1.
            std::vector<std::pair<int, float>> points;
            for (int i = 0; i < 128; ++i) if (!std::isnan(curve.values[(size_t)i])) points.push_back({i, curve.values[(size_t)i]});
            if (points.empty() || points.front().first != 0) points.insert(points.begin(), {0, 0.0f});
            if (points.back().first != 127) points.push_back({127, 1.0f});
            Curve result;
            for (size_t p = 0; p + 1 < points.size(); ++p)
                for (int i = points[p].first; i <= points[p + 1].first; ++i)
                    result.values[(size_t)i] = points[p].second + (points[p + 1].second - points[p].second)
                        * (float)(i - points[p].first) / (float)std::max(1, points[p + 1].first - points[p].first);
            instrument->curves[curveIndex] = result;
        }
        region.clear();
    };
    for (const auto& token : tokens) {
        if (token.header) {
            flush();
            header = token.name;
            if (header == "global") { global.clear(); master.clear(); group.clear(); }
            else if (header == "master") { master.clear(); group.clear(); }
            else if (header == "group") group.clear();
            else if (header == "curve") { curve.values.fill(std::numeric_limits<float>::quiet_NaN()); curveIndex = -1; }
            else if (header != "region" && header != "control") builder.unsupported("<" + header + ">");
            continue;
        }
        const auto name = token.name.toLowerCase();
        if (header == "control") builder.control(name, token.value);
        else if (header == "global") global.push_back({name, token.value});
        else if (header == "master") master.push_back({name, token.value});
        else if (header == "group") group.push_back({name, token.value});
        else if (header == "region") region.push_back({name, token.value});
        else if (header == "curve") {
            if (name == "curve_index") curveIndex = token.value.getIntValue();
            else if (name.length() == 4 && name[0] == 'v' && name.substring(1).containsOnly("0123456789"))
                curve.values[(size_t)jlimit(0, 127, name.substring(1).getIntValue())] = token.value.getFloatValue();
        }
        else if (header.isEmpty()) region.push_back({name, token.value});  // opcodes before any header act as a region
    }
    if (header.isEmpty() && !region.empty()) header = "region";
    flush();
    return instrument;
}

// ---------------- SF2 ----------------
struct Chunk { int64 offset = 0, size = 0; };
struct Sf2Header { String name; uint16 preset = 0, bank = 0, bag = 0; };
struct Sf2Bag { uint16 generator = 0, modulator = 0; };
struct Sf2Generator { uint16 operation = 0; int16 amount = 0; uint8 low = 0, high = 0; };
struct Sf2Instrument { String name; uint16 bag = 0; };
struct Sf2Sample { String name; uint32 start = 0, end = 0, loopStart = 0, loopEnd = 0, rate = 0; uint8 pitch = 60; int8 correction = 0; uint16 link = 0, type = 0; };
struct Sf2 {
    String name;
    Chunk samples, samples24;
    std::vector<Sf2Header> presets;
    std::vector<Sf2Bag> presetBags, instrumentBags;
    std::vector<Sf2Generator> presetGenerators, instrumentGenerators;
    std::vector<Sf2Instrument> instruments;
    std::vector<Sf2Sample> sampleHeaders;
};
uint32 u32(const uint8* p) { return (uint32)p[0] | (uint32)p[1] << 8 | (uint32)p[2] << 16 | (uint32)p[3] << 24; }
uint16 u16(const uint8* p) { return (uint16)(p[0] | p[1] << 8); }
String fixedName(const uint8* p) {
    int length = 0;
    while (length < 20 && p[length]) ++length;
    return String::fromUTF8((const char*)p, length).trim();
}

Sf2 readSf2(const File& file) {
    FileInputStream input(file);
    if (!input.openedOk()) fail("Cannot open " + file.getFullPathName());
    uint8 head[12];
    if (input.read(head, 12) != 12 || std::memcmp(head, "RIFF", 4) != 0 || std::memcmp(head + 8, "sfbk", 4) != 0)
        fail(file.getFileName() + " is not a SoundFont 2 file");
    const int64 riffEnd = std::min<int64>(input.getTotalLength(), 8 + (int64)u32(head + 4));
    Sf2 sf;
    std::map<String, MemoryBlock> hydra;
    while (input.getPosition() + 8 <= riffEnd) {
        uint8 chunk[8];
        if (input.read(chunk, 8) != 8) break;
        const auto id = String((const char*)chunk, 4);
        const int64 size = u32(chunk + 4), start = input.getPosition();
        if (id == "LIST") {
            uint8 kind[4];
            if (input.read(kind, 4) != 4) break;
            const auto list = String((const char*)kind, 4);
            const int64 listEnd = std::min(riffEnd, start + size);
            while (input.getPosition() + 8 <= listEnd) {
                uint8 sub[8];
                if (input.read(sub, 8) != 8) break;
                const auto subId = String((const char*)sub, 4);
                const int64 subSize = u32(sub + 4), subStart = input.getPosition();
                if (list == "sdta" && subId == "smpl") sf.samples = {subStart, subSize};
                else if (list == "sdta" && subId == "sm24") sf.samples24 = {subStart, subSize};
                else if ((list == "pdta" || (list == "INFO" && subId == "INAM")) && subSize < 64 * 1024 * 1024) {
                    MemoryBlock block;
                    if (input.readIntoMemoryBlock(block, (ssize_t)subSize) != (size_t)subSize) fail("Truncated SoundFont chunk " + subId);
                    hydra[subId] = std::move(block);
                }
                input.setPosition(subStart + subSize + (subSize & 1));
            }
            input.setPosition(listEnd);
        } else input.setPosition(start + size + (size & 1));
    }
    if (hydra.count("INAM")) sf.name = String::fromUTF8((const char*)hydra["INAM"].getData(), (int)hydra["INAM"].getSize()).trim();
    const auto records = [&](const char* id, size_t size) -> std::pair<const uint8*, size_t> {
        const auto found = hydra.find(id);
        if (found == hydra.end() || found->second.getSize() < size * 2 || found->second.getSize() % size != 0)
            fail(String("SoundFont is missing or has a malformed ") + id + " chunk");
        return {(const uint8*)found->second.getData(), found->second.getSize() / size};
    };
    {
        auto [p, n] = records("phdr", 38);
        for (size_t i = 0; i < n; ++i) sf.presets.push_back({fixedName(p + i * 38), u16(p + i * 38 + 20), u16(p + i * 38 + 22), u16(p + i * 38 + 24)});
    }
    const auto bags = [&](const char* id, std::vector<Sf2Bag>& out) {
        auto [p, n] = records(id, 4);
        for (size_t i = 0; i < n; ++i) out.push_back({u16(p + i * 4), u16(p + i * 4 + 2)});
    };
    const auto generators = [&](const char* id, std::vector<Sf2Generator>& out) {
        auto [p, n] = records(id, 4);
        for (size_t i = 0; i < n; ++i) out.push_back({u16(p + i * 4), (int16)u16(p + i * 4 + 2), p[i * 4 + 2], p[i * 4 + 3]});
    };
    bags("pbag", sf.presetBags); bags("ibag", sf.instrumentBags);
    generators("pgen", sf.presetGenerators); generators("igen", sf.instrumentGenerators);
    {
        auto [p, n] = records("inst", 22);
        for (size_t i = 0; i < n; ++i) sf.instruments.push_back({fixedName(p + i * 22), u16(p + i * 22 + 20)});
    }
    {
        auto [p, n] = records("shdr", 46);
        for (size_t i = 0; i < n; ++i) {
            const auto* r = p + i * 46;
            sf.sampleHeaders.push_back({fixedName(r), u32(r + 20), u32(r + 24), u32(r + 28), u32(r + 32), u32(r + 36), r[40], (int8)r[41], u16(r + 42), u16(r + 44)});
        }
    }
    if (sf.samples.size <= 0) fail("SoundFont has no sample data");
    return sf;
}

enum Gen { startOffset = 0, endOffset = 1, loopStartOffset = 2, loopEndOffset = 3, startCoarse = 4, modLfoToPitch = 5, vibLfoToPitch = 6,
    modEnvToPitch = 7, filterFc = 8, filterQ = 9, modLfoToFilterFc = 10, modEnvToFilterFc = 11, endCoarse = 12, modLfoToVolume = 13,
    panGen = 17, delayModLfo = 21, freqModLfo = 22, delayVibLfo = 23, freqVibLfo = 24, delayModEnv = 25, attackModEnv = 26, holdModEnv = 27, decayModEnv = 28, sustainModEnv = 29, releaseModEnv = 30,
    keyToModEnvHold = 31, keyToModEnvDecay = 32, delayVolEnv = 33, attackVolEnv = 34, holdVolEnv = 35, decayVolEnv = 36,
    sustainVolEnv = 37, releaseVolEnv = 38, keyToVolEnvHold = 39, keyToVolEnvDecay = 40, instrumentGen = 41, keyRange = 43,
    velRange = 44, loopStartCoarse = 45, keynum = 46, velocityGen = 47, attenuation = 48, loopEndCoarse = 50, coarseTune = 51,
    fineTune = 52, sampleId = 53, sampleModes = 54, scaleTuning = 56, exclusiveClass = 57, rootKey = 58, generatorCount = 61 };
using GenValues = std::array<int, generatorCount>;
GenValues defaultGenerators() {
    GenValues g{};
    g[filterFc] = 13500;
    for (auto i : {delayModEnv, attackModEnv, holdModEnv, decayModEnv, releaseModEnv, delayVolEnv, attackVolEnv, holdVolEnv, decayVolEnv, releaseVolEnv})
        g[(size_t)i] = -12000;
    g[delayModLfo] = g[delayVibLfo] = -12000; g[freqModLfo] = g[freqVibLfo] = 0;
    g[scaleTuning] = 100; g[keynum] = g[velocityGen] = g[rootKey] = -1;
    return g;
}
struct Zone { GenValues values{}; std::array<bool, generatorCount> set{}; int keyLow = 0, keyHigh = 127, velLow = 0, velHigh = 127; bool hasKey = false, hasVel = false; };
Zone readZone(const std::vector<Sf2Generator>& gens, size_t first, size_t last) {
    Zone zone;
    for (size_t i = first; i < last && i < gens.size(); ++i) {
        const auto& g = gens[i];
        if (g.operation == keyRange) { zone.keyLow = g.low; zone.keyHigh = g.high; zone.hasKey = true; }
        else if (g.operation == velRange) { zone.velLow = g.low; zone.velHigh = g.high; zone.hasVel = true; }
        else if (g.operation < generatorCount) {
            zone.values[g.operation] = g.operation == instrumentGen || g.operation == sampleId ? (int)(uint16)g.amount : g.amount;
            zone.set[g.operation] = true;
        }
    }
    return zone;
}
float timecents(int value) { return value <= -12000 ? 0.0f : (float)std::exp2(value / 1200.0); }
bool presetLevelAllowed(int g) {
    return !(g <= startCoarse || g == endCoarse || g == loopStartCoarse || g == keynum || g == velocityGen || g == loopEndCoarse
             || g == sampleModes || g == exclusiveClass || g == rootKey || g == sampleId || g == instrumentGen);
}

std::vector<int> sortedPresets(const Sf2& sf) {
    std::vector<int> order;
    for (int i = 0; i + 1 < (int)sf.presets.size(); ++i) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return std::tie(sf.presets[(size_t)a].bank, sf.presets[(size_t)a].preset) < std::tie(sf.presets[(size_t)b].bank, sf.presets[(size_t)b].preset);
    });
    return order;
}

std::shared_ptr<Instrument> parseSf2(const File& file, int presetIndex) {
    const auto sf = readSf2(file);
    auto instrument = std::make_shared<Instrument>();
    instrument->format = "sf2";
    instrument->path = file.getFullPathName();
    const auto order = sortedPresets(sf);
    if (order.empty()) fail("SoundFont has no presets");
    for (const auto i : order) instrument->presets.push_back({sf.presets[(size_t)i].name, sf.presets[(size_t)i].bank, sf.presets[(size_t)i].preset});
    instrument->preset = jlimit(0, (int)order.size() - 1, presetIndex);
    const auto& header = sf.presets[(size_t)order[(size_t)instrument->preset]];
    instrument->name = header.name;
    const auto bagEnd = sf.presets[(size_t)order[(size_t)instrument->preset] + 1].bag;
    const int64 totalFrames = sf.samples.size / 2;
    std::map<int, int> sampleMap;
    const auto unsupported = [&](const char* name) { ++instrument->unsupported[name]; };

    Zone presetGlobal;
    bool presetGlobalSeen = false;
    for (int pb = header.bag; pb < bagEnd && pb + 1 < (int)sf.presetBags.size(); ++pb) {
        auto presetZone = readZone(sf.presetGenerators, sf.presetBags[(size_t)pb].generator, sf.presetBags[(size_t)pb + 1].generator);
        if (!presetZone.set[instrumentGen]) {
            if (pb == header.bag && !presetGlobalSeen) { presetGlobal = presetZone; presetGlobalSeen = true; }
            continue;
        }
        const auto instrumentIndex = presetZone.values[instrumentGen];
        if (instrumentIndex + 1 >= (int)sf.instruments.size()) { instrument->problems.add("preset zone references a missing instrument"); continue; }
        const auto& inst = sf.instruments[(size_t)instrumentIndex];
        const auto instEnd = sf.instruments[(size_t)instrumentIndex + 1].bag;
        Zone instGlobal;
        instGlobal.values = defaultGenerators();
        bool instGlobalSeen = false;
        for (int ib = inst.bag; ib < instEnd && ib + 1 < (int)sf.instrumentBags.size(); ++ib) {
            auto zone = readZone(sf.instrumentGenerators, sf.instrumentBags[(size_t)ib].generator, sf.instrumentBags[(size_t)ib + 1].generator);
            if (!zone.set[sampleId]) {
                if (ib == inst.bag && !instGlobalSeen) {
                    auto merged = instGlobal;
                    for (int g = 0; g < generatorCount; ++g) if (zone.set[(size_t)g]) merged.values[(size_t)g] = zone.values[(size_t)g];
                    if (zone.hasKey) { merged.keyLow = zone.keyLow; merged.keyHigh = zone.keyHigh; }
                    if (zone.hasVel) { merged.velLow = zone.velLow; merged.velHigh = zone.velHigh; }
                    instGlobal = merged; instGlobalSeen = true;
                }
                continue;
            }
            // Instrument level: absolute values (global zone overridden by the local zone).
            auto g = instGlobal.values;
            for (int i = 0; i < generatorCount; ++i) if (zone.set[(size_t)i]) g[(size_t)i] = zone.values[(size_t)i];
            const auto& keys = zone.hasKey ? zone : instGlobal;
            const auto& vels = zone.hasVel ? zone : instGlobal;
            int keyLow = keys.keyLow, keyHigh = keys.keyHigh, velLow = vels.velLow, velHigh = vels.velHigh;
            // Preset level: relative values added (global preset zone overridden by the local one).
            for (int i = 0; i < generatorCount; ++i) {
                if (!presetLevelAllowed(i)) continue;
                if (presetZone.set[(size_t)i]) g[(size_t)i] += presetZone.values[(size_t)i];
                else if (presetGlobal.set[(size_t)i]) g[(size_t)i] += presetGlobal.values[(size_t)i];
            }
            const auto& presetKeys = presetZone.hasKey ? presetZone : presetGlobal;
            const auto& presetVels = presetZone.hasVel ? presetZone : presetGlobal;
            const auto pKeyLow = presetKeys.keyLow, pKeyHigh = presetKeys.keyHigh, pVelLow = presetVels.velLow, pVelHigh = presetVels.velHigh;
            keyLow = std::max(keyLow, pKeyLow); keyHigh = std::min(keyHigh, pKeyHigh);
            velLow = std::max(velLow, pVelLow); velHigh = std::min(velHigh, pVelHigh);
            if (keyLow > keyHigh || velLow > velHigh) continue;
            const auto sampleIndex = g[sampleId];
            if (sampleIndex < 0 || sampleIndex + 1 >= (int)sf.sampleHeaders.size()) { instrument->problems.add("zone references a missing sample"); continue; }
            const auto& sh = sf.sampleHeaders[(size_t)sampleIndex];
            if (sh.type & 0x10) { unsupported("compressed (SF3) samples"); continue; }
            if (sh.type & 0x8000) { unsupported("ROM samples"); continue; }
            if (sh.end <= sh.start || (int64)sh.end > totalFrames || sh.rate < 400) { instrument->problems.add("invalid sample header " + sh.name); continue; }
            Region r;
            r.loKey = keyLow; r.hiKey = keyHigh; r.loVel = std::max(1, velLow); r.hiVel = velHigh;
            auto mapped = sampleMap.find(sampleIndex);
            if (mapped == sampleMap.end()) {
                auto data = std::make_unique<SampleData>();
                data->rate = sh.rate; data->channels = 1; data->frames = (int64)sh.end - sh.start;
                data->rootKey = sh.pitch <= 127 ? sh.pitch : 60;
                data->pitchCorrection = sh.correction;
                data->loopStart = (int64)sh.loopStart - sh.start; data->loopEnd = (int64)sh.loopEnd - sh.start - 1;
                data->path = String(sampleIndex);  // index into the sample chunk, read below
                mapped = sampleMap.emplace(sampleIndex, (int)instrument->samples.size()).first;
                instrument->samples.push_back(std::move(data));
            }
            r.sample = mapped->second;
            const auto& data = *instrument->samples[(size_t)r.sample];
            const int64 startShift = g[startOffset] + 32768LL * g[startCoarse];
            const int64 endShift = g[endOffset] + 32768LL * g[endCoarse];
            r.offset = std::max<int64>(0, startShift);
            r.end = std::clamp<int64>(data.frames - 1 + endShift, 0, data.frames - 1);
            r.loopStart = data.loopStart + g[loopStartOffset] + 32768LL * g[loopStartCoarse];
            r.loopEnd = data.loopEnd + g[loopEndOffset] + 32768LL * g[loopEndCoarse];
            const auto mode = g[sampleModes] & 3;
            r.loopMode = mode == 1 ? LoopMode::continuous : mode == 3 ? LoopMode::sustain : LoopMode::none;
            if (r.loopMode != LoopMode::none && (r.loopStart < 0 || r.loopEnd <= r.loopStart || r.loopEnd > r.end)) r.loopMode = LoopMode::none;
            r.keycenter = g[rootKey] >= 0 ? g[rootKey] : data.rootKey;
            r.keytrack = (float)g[scaleTuning];
            r.tune = (float)(g[coarseTune] * 100 + g[fineTune]) + data.pitchCorrection;
            if (g[keynum] >= 0) { r.tune += (g[keynum] - r.keycenter) * r.keytrack; r.keytrack = 0; r.keycenter = 60; }
            r.fixedVelocity = g[velocityGen];
            r.volume = -(float)std::max(0, g[attenuation]) / 10.0f;
            r.pan = jlimit(-100.0f, 100.0f, g[panGen] / 5.0f);
            r.amp = {timecents(g[delayVolEnv]), 0, timecents(g[attackVolEnv]), timecents(g[holdVolEnv]), timecents(g[decayVolEnv]),
                100.0f * std::pow(10.0f, -jlimit(0, 1440, g[sustainVolEnv]) / 200.0f), timecents(g[releaseVolEnv])};
            r.keyToHold = (float)g[keyToVolEnvHold]; r.keyToDecay = (float)g[keyToVolEnvDecay];
            // Modulation envelope (linear segments, sustain in 0.1 % below full scale) drives filter and pitch.
            const Envelope modEnv{timecents(g[delayModEnv]), 0, timecents(g[attackModEnv]), timecents(g[holdModEnv]), timecents(g[decayModEnv]),
                100.0f * (1.0f - jlimit(0, 1000, g[sustainModEnv]) / 1000.0f), timecents(g[releaseModEnv]), true};
            if (g[filterFc] < 13500 || g[modEnvToFilterFc] != 0 || g[modLfoToFilterFc] != 0) {
                r.filter = FilterType::lpf2;
                r.cutoff = 8.176f * (float)std::exp2(jlimit(1500, 13500, g[filterFc]) / 1200.0);
                r.resonance = jlimit(0, 960, g[filterQ]) / 10.0f;
                r.filterEnvelopeDepth = (float)jlimit(-12000, 12000, g[modEnvToFilterFc]);
                r.filterEnvelope = modEnv;
            }
            if (g[modEnvToPitch] != 0) { r.pitchEnvelope = modEnv; r.pitchEnvelopeDepth = (float)jlimit(-12000, 12000, g[modEnvToPitch]); }
            // LFOs: frequency in absolute cents (8.176 Hz at 0), delay in timecents; volume depth in centibels.
            const auto lfoHz = [](int cents) { return 8.176f * (float)std::exp2(jlimit(-16000, 4500, cents) / 1200.0); };
            if (g[modLfoToVolume] != 0 || g[modLfoToPitch] != 0 || g[modLfoToFilterFc] != 0)
                r.lfos[0] = {timecents(g[delayModLfo]), 0, lfoHz(g[freqModLfo]), jlimit(-960, 960, g[modLfoToVolume]) / 10.0f,
                             (float)jlimit(-12000, 12000, g[modLfoToPitch]), (float)jlimit(-12000, 12000, g[modLfoToFilterFc])};
            if (g[vibLfoToPitch] != 0)
                r.lfos[1] = {timecents(g[delayVibLfo]), 0, lfoHz(g[freqVibLfo]), 0, (float)jlimit(-12000, 12000, g[vibLfoToPitch]), 0};
            if (g[exclusiveClass] > 0) { r.group = 1000000 + g[exclusiveClass]; r.offBy = r.group; r.hasOffBy = true; r.offMode = OffMode::fast; }
            // Default SF2 modulators: CC7 -> attenuation (concave), CC10 -> pan.
            r.modulations.push_back({CcTarget::amplitude, 7, 100, 4});
            r.modulations.push_back({CcTarget::pan, 10, 100, 1});
            instrument->regions.push_back(r);
        }
    }
    // Sample data: 16-bit words (plus the optional sm24 low byte), only for this preset.
    FileInputStream input(file);
    if (!input.openedOk()) fail("Cannot reopen " + file.getFullPathName());
    const bool has24 = sf.samples24.size >= sf.samples.size / 2;
    for (auto& data : instrument->samples) {
        const auto& sh = sf.sampleHeaders[(size_t)data->path.getIntValue()];
        const auto frames = data->frames;
        std::vector<int16> words((size_t)frames);
        input.setPosition(sf.samples.offset + (int64)sh.start * 2);
        if (input.read(words.data(), (int)(frames * 2)) != (int)(frames * 2)) fail("Truncated SoundFont sample data");
        std::vector<uint8> low;
        if (has24) {
            low.resize((size_t)frames);
            input.setPosition(sf.samples24.offset + sh.start);
            if (input.read(low.data(), (int)frames) != (int)frames) low.clear();
        }
        data->data[0].resize((size_t)frames);
        for (int64 i = 0; i < frames; ++i) {
            const auto value = (int)ByteOrder::swapIfBigEndian((uint16)words[(size_t)i]);
            const auto word = (int16)value;
            data->data[0][(size_t)i] = low.empty() ? word / 32768.0f : (word * 256 + low[(size_t)i]) / 8388608.0f;
        }
        data->resident = frames;
        data->path = {};
        instrument->residentBytes += frames * (int64)sizeof(float);
    }
    if (instrument->regions.empty()) instrument->problems.add("preset " + header.name + " has no playable zones");
    return instrument;
}

// ---------------- SFZ sample files ----------------
void loadSamples(Instrument& instrument, const LoadOptions& options, const std::atomic<bool>* cancel, std::atomic<float>* progress) {
    const auto count = instrument.samples.size();
    std::vector<uint8> explicitLoop(count), unsetLoop(count), used(count);
    for (const auto& region : instrument.regions) {
        used[(size_t)region.sample] = 1;
        if (region.loopMode == LoopMode::continuous || region.loopMode == LoopMode::sustain) explicitLoop[(size_t)region.sample] = 1;
        if (region.loopMode == LoopMode::unset) unsetLoop[(size_t)region.sample] = 1;
    }
    std::atomic<size_t> next{0}, done{0};
    std::vector<String> errors(count);
    const auto worker = [&] {
        AudioFormatManager formats;
        formats.registerBasicFormats();
        for (;;) {
            const auto index = next.fetch_add(1);
            if (index >= count || (cancel && cancel->load())) return;
            auto& sample = *instrument.samples[index];
            const File file(sample.path);
            std::unique_ptr<AudioFormatReader> reader(file.existsAsFile() ? formats.createReaderFor(file) : nullptr);
            if (!reader) { errors[index] = file.existsAsFile() ? "unreadable: " + sample.path : "missing: " + sample.path; ++done; continue; }
            if (reader->numChannels < 1 || reader->lengthInSamples < 1 || reader->sampleRate < 1000) {
                errors[index] = "unsupported audio: " + sample.path; ++done; continue;
            }
            sample.rate = reader->sampleRate;
            sample.channels = std::min(2, (int)reader->numChannels);
            sample.frames = reader->lengthInSamples;
            const auto& meta = reader->metadataValues;
            if (meta.getValue("NumSampleLoops", "0").getIntValue() > 0) {
                sample.loopStart = meta.getValue("Loop0Start", "-1").getLargeIntValue();
                sample.loopEnd = meta.getValue("Loop0End", "-1").getLargeIntValue();
            }
            if (meta.containsKey("MidiUnityNote")) sample.rootKey = meta.getValue("MidiUnityNote", "60").getIntValue();
            const bool loops = explicitLoop[index] || (unsetLoop[index] && sample.loopEnd > sample.loopStart && sample.loopStart >= 0);
            const bool stream = options.stream && !loops && sample.frames > options.preloadFrames + 4096;
            sample.resident = stream ? options.preloadFrames : sample.frames;
            AudioBuffer<float> buffer(sample.channels, (int)sample.resident);
            reader->read(&buffer, 0, (int)sample.resident, 0, true, sample.channels > 1);
            for (int c = 0; c < sample.channels; ++c) sample.data[c].assign(buffer.getReadPointer(c), buffer.getReadPointer(c) + sample.resident);
            if (progress) progress->store((float)(++done) / (float)std::max<size_t>(1, count) * .98f);
            else ++done;
        }
    };
    const auto threads = (size_t)jlimit(1, 8, std::min(options.threads, (int)std::thread::hardware_concurrency()));
    std::vector<std::thread> pool;
    for (size_t i = 1; i < std::min(threads, std::max<size_t>(1, count)); ++i) pool.emplace_back(worker);
    worker();
    for (auto& thread : pool) thread.join();
    if (cancel && cancel->load()) fail("Loading cancelled");
    // Drop regions whose sample could not be read; report each file once.
    std::vector<uint8> bad(count);
    for (size_t i = 0; i < count; ++i) if (errors[i].isNotEmpty()) {
        bad[i] = 1; ++instrument.missingSamples;
        if (instrument.problems.size() < 200) instrument.problems.add(errors[i]);
    }
    instrument.regions.erase(std::remove_if(instrument.regions.begin(), instrument.regions.end(),
        [&](const Region& r) { return bad[(size_t)r.sample] != 0; }), instrument.regions.end());
    for (const auto& sample : instrument.samples) {
        instrument.residentBytes += sample->resident * sample->channels * (int64)sizeof(float);
        if (sample->streamed()) ++instrument.streamedSamples;
    }
}

void finalise(Instrument& instrument) {
    for (auto& region : instrument.regions) {
        const auto& sample = *instrument.samples[(size_t)region.sample];
        if (region.keycenter < 0) region.keycenter = sample.rootKey >= 0 ? sample.rootKey : 60;
        if (region.end < 0 || region.end >= sample.frames) region.end = sample.frames - 1;
        if (region.loopMode == LoopMode::unset)
            region.loopMode = sample.loopStart >= 0 && sample.loopEnd > sample.loopStart ? LoopMode::continuous : LoopMode::none;
        if (region.loopStart < 0) region.loopStart = std::max<int64>(0, sample.loopStart);
        if (region.loopEnd < 0) region.loopEnd = sample.loopEnd > 0 ? sample.loopEnd : region.end;
        region.loopEnd = std::min(region.loopEnd, region.end);
        if ((region.loopMode == LoopMode::continuous || region.loopMode == LoopMode::sustain) && region.loopEnd <= region.loopStart)
            region.loopMode = LoopMode::none;
        if (region.loopMode == LoopMode::continuous || region.loopMode == LoopMode::sustain) {
            // A loop needs every frame in memory (the streamer only reads forward).
            if (sample.streamed()) region.loopMode = LoopMode::none;
        }
        region.loVel = jlimit(0, 127, region.loVel); region.hiVel = jlimit(0, 127, region.hiVel);
        region.seqPosition = jlimit(1, region.seqLength, region.seqPosition);
    }
    if (instrument.keyswitchDefault < 0 && instrument.keyswitchLow >= 0) instrument.keyswitchDefault = instrument.keyswitchLow;
}
}

int noteNumber(const String& text) {
    const auto t = text.trim().toLowerCase();
    if (t.isEmpty()) return -1;
    if (t.containsOnly("-0123456789")) return jlimit(-1, 127, t.getIntValue());
    static const int base[]{9, 11, 0, 2, 4, 5, 7};  // a b c d e f g
    const auto letter = t[0];
    if (letter < 'a' || letter > 'g') return -1;
    int note = base[letter - 'a'], i = 1;
    if (i < t.length() && (t[i] == '#' || t[i] == 's')) { ++note; ++i; }
    else if (i < t.length() && t[i] == 'b' && i + 1 < t.length() && (t[i + 1] == '-' || CharacterFunctions::isDigit(t[i + 1]))) { --note; ++i; }
    const auto octave = t.substring(i);
    if (octave.isEmpty() || !octave.containsOnly("-0123456789")) return -1;
    const auto value = (octave.getIntValue() + 1) * 12 + note;
    return value >= 0 && value <= 127 ? value : -1;
}

float curveValue(const Instrument& instrument, int curve, float x) noexcept {
    x = jlimit(0.0f, 1.0f, x);
    if (const auto found = instrument.curves.find(curve); found != instrument.curves.end()) {
        const auto position = x * 127, floor = std::floor(position);
        const auto index = (size_t)floor, next = std::min<size_t>(127, index + 1);
        return found->second.values[index] + (position - floor) * (found->second.values[next] - found->second.values[index]);
    }
    switch (curve) {
        case 1: return x * 2 - 1;
        case 2: return 1 - x;
        case 3: return 1 - x * 2;
        case 4: return x * x;
        case 5: return std::sqrt(x);
        case 6: return std::sqrt(1 - x);
        default: return x;
    }
}

std::vector<Preset> soundFontPresets(const File& file) {
    const auto sf = readSf2(file);
    std::vector<Preset> result;
    for (const auto i : sortedPresets(sf)) result.push_back({sf.presets[(size_t)i].name, sf.presets[(size_t)i].bank, sf.presets[(size_t)i].preset});
    return result;
}

std::shared_ptr<Instrument> loadInstrument(const File& file, const LoadOptions& options, const std::atomic<bool>* cancel, std::atomic<float>* progress) {
    if (!file.existsAsFile()) fail("Instrument file not found: " + file.getFullPathName());
    const auto extension = file.getFileExtension().toLowerCase();
    std::shared_ptr<Instrument> instrument;
    if (extension == ".sf2") instrument = parseSf2(file, options.preset);
    else if (extension == ".sfz") {
        instrument = parseSfz(file);
        loadSamples(*instrument, options, cancel, progress);
    } else fail("Choose an .sfz or .sf2 instrument");
    finalise(*instrument);
    if (progress) progress->store(1);
    if (instrument->regions.empty() && instrument->problems.isEmpty()) instrument->problems.add("no playable regions");
    return instrument;
}
}
