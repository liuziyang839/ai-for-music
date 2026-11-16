#include "LogicalEditor.h"
#include "Commands.h"
#include "DrumPattern.h"
#include "Harmony.h"
#include "MidiTools.h"
#include "MultiPattern.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <random>
#include <set>
#include <unordered_map>
#include <vector>

namespace afm {
using namespace juce;

namespace {
constexpr double kTickBeats = 1.0 / 960.0;
constexpr double kBeatEps = 1.0e-9;
constexpr double kClampEps = 1.0e-12;
constexpr double kDefaultChordTolerance = 1.0 / 64.0;
constexpr int kMaxConditions = 12;
constexpr int kMaxActions = 16;
constexpr int kMaxTargets = 128;
constexpr int kMaxLogicalNotes = 200000;
constexpr int kMaxUserPresets = 200;
constexpr auto kUserPresetsSettingsKey = "AFM_LOGICAL_PRESETS";

enum class LogicalMode { Select, Transform, Delete, Copy };

enum class CondProp {
    Pitch,
    PitchClass,
    Velocity,
    Length,
    Position,
    BeatPosition,
    BarBeat,
    Chance,
    Muted,
    InScale,
    ChordRank,
    ChordSize,
    Index
};

enum class CondOp {
    Eq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge,
    Inside,
    Outside,
    In,
    Every
};

enum class ActProp {
    Pitch,
    Velocity,
    Length,
    Position,
    Chance,
    Muted
};

enum class ActOp {
    Set,
    Add,
    Mirror,
    Random,
    ToScale,
    Multiply,
    Compress,
    Limit,
    Toggle
};

struct ParsedCondition {
    CondProp property{};
    String propertyName;
    CondOp op{};
    String opName;
    double value = 0.0;
    double value2 = 0.0;
    bool boolValue = false;
    std::vector<int> values;
    bool negate = false;
    double grid = 0.0;
    double tolerance = kDefaultChordTolerance;
    int oneBasedIndex = 1;
};

struct ParsedAction {
    ActProp property{};
    String propertyName;
    ActOp op{};
    String opName;
    double value = 0.0;
    double value2 = 0.0;
    bool boolValue = false;
    int oneBasedIndex = 1;
};

struct ParsedRule {
    LogicalMode mode = LogicalMode::Transform;
    String modeName;
    std::vector<ParsedCondition> conditions;
    std::vector<ParsedAction> actions;
    bool usesInScale = false;
    bool usesToScale = false;
    bool usesIndexOrChord = false;
};

bool hasNonVoid(const var& obj, const Identifier& key) {
    return obj.isObject() && obj.hasProperty(key) && !obj[key].isVoid();
}

double strictNumber(const var& obj, const Identifier& key, double low, double high, const String& prefix) {
    require(hasNonVoid(obj, key), prefix + "missing number \"" + key.toString() + "\"");
    const auto& v = obj[key];
    require(!v.isBool() && (v.isInt() || v.isInt64() || v.isDouble()),
        prefix + "\"" + key.toString() + "\" must be a number");
    const double n = static_cast<double>(v);
    require(std::isfinite(n) && n >= low && n <= high,
        prefix + "\"" + key.toString() + "\" out of range (" + String(low) + ".." + String(high) + ")");
    return n;
}

int strictInt(const var& obj, const Identifier& key, int low, int high, const String& prefix) {
    const double n = strictNumber(obj, key, static_cast<double>(low), static_cast<double>(high), prefix);
    require(n == std::floor(n), prefix + "\"" + key.toString() + "\" must be an integer");
    return static_cast<int>(n);
}

bool strictBool(const var& obj, const Identifier& key, const String& prefix) {
    require(hasNonVoid(obj, key) && obj[key].isBool(), prefix + "\"" + key.toString() + "\" must be boolean");
    return static_cast<bool>(obj[key]);
}

String strictString(const var& obj, const Identifier& key, const String& prefix) {
    require(hasNonVoid(obj, key) && obj[key].isString() && obj[key].toString().isNotEmpty(),
        prefix + "missing string \"" + key.toString() + "\"");
    return obj[key].toString();
}

LogicalMode parseMode(const String& s, const String& prefix = {}) {
    if (s == "select") return LogicalMode::Select;
    if (s == "transform") return LogicalMode::Transform;
    if (s == "delete") return LogicalMode::Delete;
    if (s == "copy") return LogicalMode::Copy;
    throw std::runtime_error((prefix + "invalid mode \"" + s + "\" (expected select, transform, delete, or copy)").toStdString());
}

ParsedCondition parseCondition(const var& raw, int oneBased) {
    const String prefix = "Condition " + String(oneBased) + ": ";
    require(raw.isObject(), prefix + "condition must be an object");

    ParsedCondition c;
    c.oneBasedIndex = oneBased;
    c.propertyName = strictString(raw, "property", prefix);
    c.opName = strictString(raw, "op", prefix);

    if (c.propertyName == "pitch") c.property = CondProp::Pitch;
    else if (c.propertyName == "pitchClass") c.property = CondProp::PitchClass;
    else if (c.propertyName == "velocity") c.property = CondProp::Velocity;
    else if (c.propertyName == "length") c.property = CondProp::Length;
    else if (c.propertyName == "position") c.property = CondProp::Position;
    else if (c.propertyName == "beatPosition") c.property = CondProp::BeatPosition;
    else if (c.propertyName == "barBeat") c.property = CondProp::BarBeat;
    else if (c.propertyName == "chance") c.property = CondProp::Chance;
    else if (c.propertyName == "muted") c.property = CondProp::Muted;
    else if (c.propertyName == "inScale") c.property = CondProp::InScale;
    else if (c.propertyName == "chordRank") c.property = CondProp::ChordRank;
    else if (c.propertyName == "chordSize") c.property = CondProp::ChordSize;
    else if (c.propertyName == "index") c.property = CondProp::Index;
    else throw std::runtime_error((prefix + "unknown property \"" + c.propertyName + "\"").toStdString());

    if (c.opName == "eq") c.op = CondOp::Eq;
    else if (c.opName == "ne") c.op = CondOp::Ne;
    else if (c.opName == "lt") c.op = CondOp::Lt;
    else if (c.opName == "le") c.op = CondOp::Le;
    else if (c.opName == "gt") c.op = CondOp::Gt;
    else if (c.opName == "ge") c.op = CondOp::Ge;
    else if (c.opName == "inside") c.op = CondOp::Inside;
    else if (c.opName == "outside") c.op = CondOp::Outside;
    else if (c.opName == "in") c.op = CondOp::In;
    else if (c.opName == "every") c.op = CondOp::Every;
    else throw std::runtime_error((prefix + "unknown op \"" + c.opName + "\"").toStdString());

    // Validate property/op compatibility.
    const bool isBoolProp = (c.property == CondProp::Muted || c.property == CondProp::InScale);
    const bool isSetProp = (c.property == CondProp::Pitch || c.property == CondProp::PitchClass);
    const bool isIndexProp = (c.property == CondProp::Index);

    if (isBoolProp) {
        require(c.op == CondOp::Eq, prefix + "op \"" + c.opName + "\" is not valid for " + c.propertyName);
    } else if (c.op == CondOp::In) {
        require(isSetProp, prefix + "op \"in\" is not valid for " + c.propertyName);
    } else if (c.op == CondOp::Every) {
        require(isIndexProp, prefix + "op \"every\" is not valid for " + c.propertyName);
    }

    if (hasNonVoid(raw, "not"))
        c.negate = strictBool(raw, "not", prefix);

    if (c.property == CondProp::BeatPosition) {
        c.grid = strictNumber(raw, "grid", 0.001, 4096.0, prefix);
    } else {
        require(!hasNonVoid(raw, "grid"), prefix + "\"grid\" is only valid for beatPosition");
    }

    if (c.property == CondProp::ChordRank || c.property == CondProp::ChordSize) {
        if (hasNonVoid(raw, "tolerance"))
            c.tolerance = strictNumber(raw, "tolerance", 0.0, 4.0, prefix);
    } else {
        require(!hasNonVoid(raw, "tolerance"), prefix + "\"tolerance\" is only valid for chordRank and chordSize");
    }

    if (c.op == CondOp::In) {
        require(!hasNonVoid(raw, "value") && !hasNonVoid(raw, "value2"),
            prefix + "op \"in\" uses \"values\", not \"value\" or \"value2\"");
        require(hasNonVoid(raw, "values") && raw["values"].isArray(), prefix + "op \"in\" requires a \"values\" array");
        const auto* arr = raw["values"].getArray();
        const int hi = (c.property == CondProp::PitchClass) ? 11 : 127;
        const int maxCount = (c.property == CondProp::PitchClass) ? 12 : 128;
        require(!arr->isEmpty() && arr->size() <= maxCount, prefix + "\"values\" must contain 1.." + String(maxCount) + " integers");
        for (const auto& item : *arr) {
            const auto holder = object({{"item", item}});
            c.values.push_back(strictInt(holder, "item", 0, hi, prefix));
        }
        return c;
    }

    require(!hasNonVoid(raw, "values"), prefix + "\"values\" is only valid for op \"in\"");

    if (c.op == CondOp::Every) {
        const int period = strictInt(raw, "value", 1, 1024, prefix);
        const int offset = hasNonVoid(raw, "value2") ? strictInt(raw, "value2", 0, period - 1, prefix) : 0;
        c.value = static_cast<double>(period);
        c.value2 = static_cast<double>(offset);
        return c;
    }

    if (isBoolProp) {
        require(!hasNonVoid(raw, "value2"), prefix + "\"value2\" is not valid for " + c.propertyName);
        c.boolValue = strictBool(raw, "value", prefix);
        return c;
    }

    const bool twoValues = (c.op == CondOp::Inside || c.op == CondOp::Outside);
    if (!twoValues) {
        require(!hasNonVoid(raw, "value2"), prefix + "\"value2\" is only valid for inside, outside, or every");
    }

    auto readScalar = [&](const Identifier& key) -> double {
        switch (c.property) {
            case CondProp::Pitch: return static_cast<double>(strictInt(raw, key, 0, 127, prefix));
            case CondProp::PitchClass: return static_cast<double>(strictInt(raw, key, 0, 11, prefix));
            case CondProp::Velocity: return static_cast<double>(strictInt(raw, key, 0, 127, prefix));
            case CondProp::ChordRank: return static_cast<double>(strictInt(raw, key, -128, 127, prefix));
            case CondProp::ChordSize: return static_cast<double>(strictInt(raw, key, 1, 128, prefix));
            case CondProp::Index: return static_cast<double>(strictInt(raw, key, 0, kMaxLogicalNotes, prefix));
            case CondProp::Length: return strictNumber(raw, key, 0.0, 4096.0, prefix);
            case CondProp::Position: return strictNumber(raw, key, 0.0, 1000000.0, prefix);
            case CondProp::BeatPosition: return strictNumber(raw, key, 0.0, c.grid, prefix);
            case CondProp::BarBeat: return strictNumber(raw, key, 0.0, 128.0, prefix);
            case CondProp::Chance: return strictNumber(raw, key, 0.0, 1.0, prefix);
            default: return 0.0;
        }
    };

    c.value = readScalar("value");
    if (twoValues) {
        c.value2 = readScalar("value2");
        if (c.property == CondProp::ChordRank) {
            if ((c.value >= 0.0) == (c.value2 >= 0.0))
                require(c.value <= c.value2, prefix + "value must be <= value2");
            else
                require(c.value >= 0.0 && c.value2 < 0.0, prefix + "value must be <= value2");
        } else {
            require(c.value <= c.value2, prefix + "value must be <= value2");
        }
    }
    return c;
}

ParsedAction parseAction(const var& raw, int oneBased) {
    const String prefix = "Action " + String(oneBased) + ": ";
    require(raw.isObject(), prefix + "action must be an object");

    ParsedAction a;
    a.oneBasedIndex = oneBased;
    a.propertyName = strictString(raw, "property", prefix);
    a.opName = strictString(raw, "op", prefix);

    if (a.propertyName == "pitch") a.property = ActProp::Pitch;
    else if (a.propertyName == "velocity") a.property = ActProp::Velocity;
    else if (a.propertyName == "length") a.property = ActProp::Length;
    else if (a.propertyName == "position") a.property = ActProp::Position;
    else if (a.propertyName == "chance") a.property = ActProp::Chance;
    else if (a.propertyName == "muted") a.property = ActProp::Muted;
    else throw std::runtime_error((prefix + "unknown property \"" + a.propertyName + "\"").toStdString());

    if (a.opName == "set") a.op = ActOp::Set;
    else if (a.opName == "add") a.op = ActOp::Add;
    else if (a.opName == "mirror") a.op = ActOp::Mirror;
    else if (a.opName == "random") a.op = ActOp::Random;
    else if (a.opName == "toScale") a.op = ActOp::ToScale;
    else if (a.opName == "multiply") a.op = ActOp::Multiply;
    else if (a.opName == "compress") a.op = ActOp::Compress;
    else if (a.opName == "limit") a.op = ActOp::Limit;
    else if (a.opName == "toggle") a.op = ActOp::Toggle;
    else throw std::runtime_error((prefix + "unknown op \"" + a.opName + "\"").toStdString());

    const auto forbidValue2 = [&] {
        require(!hasNonVoid(raw, "value2"), prefix + "\"value2\" is not valid for " + a.propertyName + " " + a.opName);
    };
    const auto forbidBoth = [&] {
        require(!hasNonVoid(raw, "value") && !hasNonVoid(raw, "value2"),
            prefix + a.propertyName + " " + a.opName + " does not accept value or value2");
    };

    switch (a.property) {
        case ActProp::Pitch:
            if (a.op == ActOp::Set) { forbidValue2(); a.value = strictInt(raw, "value", 0, 127, prefix); }
            else if (a.op == ActOp::Add) { forbidValue2(); a.value = strictInt(raw, "value", -127, 127, prefix); }
            else if (a.op == ActOp::Mirror) { forbidValue2(); a.value = strictNumber(raw, "value", 0.0, 127.0, prefix); }
            else if (a.op == ActOp::Random) {
                a.value = strictInt(raw, "value", -127, 127, prefix);
                a.value2 = strictInt(raw, "value2", -127, 127, prefix);
                require(a.value <= a.value2, prefix + "value must be <= value2");
            } else if (a.op == ActOp::ToScale) { forbidBoth(); }
            else throw std::runtime_error((prefix + "op \"" + a.opName + "\" is not valid for pitch").toStdString());
            break;

        case ActProp::Velocity:
            if (a.op == ActOp::Set) { forbidValue2(); a.value = strictInt(raw, "value", 1, 127, prefix); }
            else if (a.op == ActOp::Add) { forbidValue2(); a.value = strictNumber(raw, "value", -127.0, 127.0, prefix); }
            else if (a.op == ActOp::Multiply) { forbidValue2(); a.value = strictNumber(raw, "value", 0.0, 1000.0, prefix); }
            else if (a.op == ActOp::Compress) {
                a.value = strictNumber(raw, "value", 1.0, 127.0, prefix);
                a.value2 = strictNumber(raw, "value2", 0.0, 10.0, prefix);
            } else if (a.op == ActOp::Limit) {
                a.value = strictInt(raw, "value", 1, 127, prefix);
                a.value2 = strictInt(raw, "value2", 1, 127, prefix);
                require(a.value <= a.value2, prefix + "value must be <= value2");
            } else if (a.op == ActOp::Random) { forbidValue2(); a.value = strictNumber(raw, "value", 0.0, 127.0, prefix); }
            else throw std::runtime_error((prefix + "op \"" + a.opName + "\" is not valid for velocity").toStdString());
            break;

        case ActProp::Length:
            if (a.op == ActOp::Set) { forbidValue2(); a.value = strictNumber(raw, "value", 0.001, 4096.0, prefix); }
            else if (a.op == ActOp::Add) { forbidValue2(); a.value = strictNumber(raw, "value", -4096.0, 4096.0, prefix); }
            else if (a.op == ActOp::Multiply) { forbidValue2(); a.value = strictNumber(raw, "value", 0.1, 1000.0, prefix); }
            else if (a.op == ActOp::Limit) {
                a.value = strictNumber(raw, "value", 0.001, 4096.0, prefix);
                a.value2 = strictNumber(raw, "value2", 0.001, 4096.0, prefix);
                require(a.value <= a.value2, prefix + "value must be <= value2");
            } else if (a.op == ActOp::Random) { forbidValue2(); a.value = strictNumber(raw, "value", 0.0, 3840.0, prefix); }
            else throw std::runtime_error((prefix + "op \"" + a.opName + "\" is not valid for length").toStdString());
            break;

        case ActProp::Position:
            if (a.op == ActOp::Add) { forbidValue2(); a.value = strictNumber(raw, "value", -4096.0, 4096.0, prefix); }
            else if (a.op == ActOp::Random) { forbidValue2(); a.value = strictNumber(raw, "value", 0.0, 3840.0, prefix); }
            else if (a.op == ActOp::Multiply) { forbidValue2(); a.value = strictNumber(raw, "value", 0.0, 1000.0, prefix); }
            else throw std::runtime_error((prefix + "op \"" + a.opName + "\" is not valid for position").toStdString());
            break;

        case ActProp::Chance:
            if (a.op == ActOp::Set) { forbidValue2(); a.value = strictNumber(raw, "value", 0.0, 1.0, prefix); }
            else if (a.op == ActOp::Add) { forbidValue2(); a.value = strictNumber(raw, "value", -1.0, 1.0, prefix); }
            else throw std::runtime_error((prefix + "op \"" + a.opName + "\" is not valid for chance").toStdString());
            break;

        case ActProp::Muted:
            if (a.op == ActOp::Set) { forbidValue2(); a.boolValue = strictBool(raw, "value", prefix); }
            else if (a.op == ActOp::Toggle) { forbidBoth(); }
            else throw std::runtime_error((prefix + "op \"" + a.opName + "\" is not valid for muted").toStdString());
            break;
    }
    return a;
}

ParsedRule parseRule(const var& holder) {
    ParsedRule rule;
    rule.modeName = strictString(holder, "mode", {});
    rule.mode = parseMode(rule.modeName);

    if (hasNonVoid(holder, "conditions")) {
        require(holder["conditions"].isArray(), "conditions must be an array");
        const auto* conds = holder["conditions"].getArray();
        require(conds->size() <= kMaxConditions, "Supply at most 12 conditions");
        rule.conditions.reserve((size_t)conds->size());
        for (int i = 0; i < conds->size(); ++i) {
            auto parsed = parseCondition((*conds)[i], i + 1);
            if (parsed.property == CondProp::InScale) rule.usesInScale = true;
            if (parsed.property == CondProp::Index || parsed.property == CondProp::ChordRank || parsed.property == CondProp::ChordSize)
                rule.usesIndexOrChord = true;
            rule.conditions.push_back(std::move(parsed));
        }
    }

    Array<var> emptyActions;
    const Array<var>* acts = &emptyActions;
    if (hasNonVoid(holder, "actions")) {
        require(holder["actions"].isArray(), "actions must be an array");
        acts = holder["actions"].getArray();
    }

    if (rule.mode == LogicalMode::Select || rule.mode == LogicalMode::Delete) {
        require(acts->isEmpty(), "actions must be empty in select or delete mode");
    } else {
        require(!acts->isEmpty() && acts->size() <= kMaxActions, "transform and copy modes require 1..16 actions");
        rule.actions.reserve((size_t)acts->size());
        for (int i = 0; i < acts->size(); ++i) {
            auto parsed = parseAction((*acts)[i], i + 1);
            if (parsed.property == ActProp::Pitch && parsed.op == ActOp::ToScale) rule.usesToScale = true;
            rule.actions.push_back(std::move(parsed));
        }
    }
    return rule;
}

var serializeCondition(const ParsedCondition& c) {
    auto out = object({{"property", c.propertyName}, {"op", c.opName}});
    auto* dyn = out.getDynamicObject();
    if (c.op == CondOp::In) {
        Array<var> vals;
        for (int v : c.values) vals.add(v);
        dyn->setProperty("values", vals);
    } else if (c.property == CondProp::Muted || c.property == CondProp::InScale) {
        dyn->setProperty("value", c.boolValue);
    } else if (c.op == CondOp::Every) {
        dyn->setProperty("value", static_cast<int>(c.value));
        dyn->setProperty("value2", static_cast<int>(c.value2));
    } else {
        const bool isIntProp = (c.property == CondProp::Pitch || c.property == CondProp::PitchClass
            || c.property == CondProp::Velocity || c.property == CondProp::ChordRank
            || c.property == CondProp::ChordSize || c.property == CondProp::Index);
        dyn->setProperty("value", isIntProp ? var(static_cast<int>(c.value)) : var(c.value));
        if (c.op == CondOp::Inside || c.op == CondOp::Outside)
            dyn->setProperty("value2", isIntProp ? var(static_cast<int>(c.value2)) : var(c.value2));
    }
    if (c.property == CondProp::BeatPosition)
        dyn->setProperty("grid", c.grid);
    if ((c.property == CondProp::ChordRank || c.property == CondProp::ChordSize)
        && std::abs(c.tolerance - kDefaultChordTolerance) > 1e-12)
        dyn->setProperty("tolerance", c.tolerance);
    if (c.negate)
        dyn->setProperty("not", true);
    return out;
}

var serializeAction(const ParsedAction& a) {
    auto out = object({{"property", a.propertyName}, {"op", a.opName}});
    auto* dyn = out.getDynamicObject();
    if (a.op == ActOp::ToScale || a.op == ActOp::Toggle)
        return out;
    if (a.property == ActProp::Muted && a.op == ActOp::Set) {
        dyn->setProperty("value", a.boolValue);
        return out;
    }
    const bool intVal = (a.property == ActProp::Pitch && a.op != ActOp::Mirror)
        || (a.property == ActProp::Velocity && (a.op == ActOp::Set || a.op == ActOp::Limit));
    dyn->setProperty("value", intVal ? var(static_cast<int>(a.value)) : var(a.value));
    if ((a.property == ActProp::Pitch && a.op == ActOp::Random)
        || (a.property == ActProp::Velocity && (a.op == ActOp::Compress || a.op == ActOp::Limit))
        || (a.property == ActProp::Length && a.op == ActOp::Limit)) {
        const bool intVal2 = (a.property == ActProp::Pitch && a.op == ActOp::Random)
            || (a.property == ActProp::Velocity && a.op == ActOp::Limit);
        dyn->setProperty("value2", intVal2 ? var(static_cast<int>(a.value2)) : var(a.value2));
    }
    return out;
}

var makePresetVar(const char* nameUtf8, const char* descUtf8, const char* mode,
                  Array<var> conditions, Array<var> actions) {
    return object({
        {"name", String::fromUTF8(nameUtf8)},
        {"description", String::fromUTF8(descUtf8)},
        {"mode", String(mode)},
        {"conditions", std::move(conditions)},
        {"actions", std::move(actions)}
    });
}

const Array<var>& factoryPresets() {
    static const Array<var> presets = [] {
        Array<var> list;
        list.add(makePresetVar(
            "删除弱力度幽灵音",
            "删除力度低于 20 的弱音符",
            "delete",
            {object({{"property", "velocity"}, {"op", "lt"}, {"value", 20}})},
            {}));
        list.add(makePresetVar(
            "所有音符高八度叠加",
            "保留原音符，并复制叠加高八度副本",
            "copy",
            {},
            {object({{"property", "pitch"}, {"op", "add"}, {"value", 12}})}));
        list.add(makePresetVar(
            "低八度叠加",
            "保留原音符，并复制叠加低八度副本",
            "copy",
            {},
            {object({{"property", "pitch"}, {"op", "add"}, {"value", -12}})}));
        list.add(makePresetVar(
            "和弦最高音提出八度",
            "将同时起音和弦中的最高音升高一个八度",
            "transform",
            {object({{"property", "chordSize"}, {"op", "ge"}, {"value", 2}}),
             object({{"property", "chordRank"}, {"op", "eq"}, {"value", -1}})},
            {object({{"property", "pitch"}, {"op", "add"}, {"value", 12}})}));
        list.add(makePresetVar(
            "只选和弦最低音",
            "仅选中同时起音和弦中的最低音",
            "select",
            {object({{"property", "chordSize"}, {"op", "ge"}, {"value", 2}}),
             object({{"property", "chordRank"}, {"op", "eq"}, {"value", 0}})},
            {}));
        list.add(makePresetVar(
            "反拍力度减 15",
            "将 0.5 拍网格后半的反拍音符力度降低 15",
            "transform",
            {object({{"property", "beatPosition"}, {"op", "ge"}, {"grid", 0.5}, {"value", 0.25}})},
            {object({{"property", "velocity"}, {"op", "add"}, {"value", -15}})}));
        list.add(makePresetVar(
            "每小节第一拍加重",
            "将每小节第一拍正拍音符的力度增加 12",
            "transform",
            {object({{"property", "barBeat"}, {"op", "eq"}, {"value", 1.0}})},
            {object({{"property", "velocity"}, {"op", "add"}, {"value", 12}})}));
        list.add(makePresetVar(
            "力度压缩到 70–110",
            "将所有音符力度限制在 70 到 110 闭区间内",
            "transform",
            {},
            {object({{"property", "velocity"}, {"op", "limit"}, {"value", 70}, {"value2", 110}})}));
        list.add(makePresetVar(
            "轻微随机力度 ±8",
            "为所有音符力度施加 ±8 的确定性随机微调",
            "transform",
            {},
            {object({{"property", "velocity"}, {"op", "random"}, {"value", 8.0}})}));
        list.add(makePresetVar(
            "轻微随机起音 ±10 tick",
            "为所有音符起音位置施加 ±10 tick 的确定性随机微调",
            "transform",
            {},
            {object({{"property", "position"}, {"op", "random"}, {"value", 10.0}})}));
        list.add(makePresetVar(
            "把调外音吸到调内",
            "按片段或工程有效调式将调外音符吸附到最近调内音高",
            "transform",
            {object({{"property", "inScale"}, {"op", "eq"}, {"value", false}})},
            {object({{"property", "pitch"}, {"op", "toScale"}})}));
        list.add(makePresetVar(
            "删除短于 1/32 的音符",
            "删除时值短于三十二分音符（0.125 拍）的碎音",
            "delete",
            {object({{"property", "length"}, {"op", "lt"}, {"value", 0.125}})},
            {}));
        list.add(makePresetVar(
            "所有音符长度改为 1/16",
            "将所有音符时值统一设为十六分音符（0.25 拍）",
            "transform",
            {},
            {object({{"property", "length"}, {"op", "set"}, {"value", 0.25}})}));
        list.add(makePresetVar(
            "限制音域到 C2–C6",
            "选中超出 C2–C6（MIDI 36–84）音域范围的音符",
            "select",
            {object({{"property", "pitch"}, {"op", "outside"}, {"value", 36}, {"value2", 84}})},
            {}));
        return list;
    }();
    return presets;
}

bool isFactoryPresetName(const String& name) {
    for (const auto& p : factoryPresets())
        if (p["name"].toString() == name) return true;
    return false;
}

var normalizeUserPreset(const String& name, const var& body) {
    require(body.isObject(), "preset must be an object");
    const auto rule = parseRule(body);
    Array<var> conds, acts;
    for (const auto& c : rule.conditions) conds.add(serializeCondition(c));
    for (const auto& a : rule.actions) acts.add(serializeAction(a));
    auto out = object({
        {"name", name},
        {"mode", rule.modeName},
        {"conditions", conds},
        {"actions", acts}
    });
    if (hasNonVoid(body, "description")) {
        require(body["description"].isString(), "description must be a string");
        const auto desc = body["description"].toString().trim();
        require(desc.length() <= 200 && !desc.containsAnyOf("\r\n\t"),
            "Preset description must be up to 200 characters on one line");
        if (desc.isNotEmpty())
            out.getDynamicObject()->setProperty("description", desc);
    }
    return out;
}

Array<var> loadUserPresets(Session& session) {
    Array<var> valid;
    auto& props = session.engine.getPropertyStorage().getPropertiesFile();
    const auto parsed = JSON::parse(props.getValue(kUserPresetsSettingsKey, "[]"));
    if (const auto* arr = parsed.getArray()) {
        std::set<String> seen;
        for (const auto& item : *arr) {
            try {
                if (!item.isObject() || !item["name"].isString()) continue;
                const auto name = item["name"].toString().trim();
                if (name.isEmpty() || name.length() > 60 || name.containsAnyOf("\r\n\t")) continue;
                if (isFactoryPresetName(name) || !seen.insert(name).second) continue;
                if (valid.size() < kMaxUserPresets)
                    valid.add(normalizeUserPreset(name, item));
            } catch (const std::exception&) {
                // Corrupt preference entries must not break loading remaining presets.
            }
        }
    }
    return valid;
}

void saveUserPresets(Session& session, const Array<var>& presets) {
    auto& props = session.engine.getPropertyStorage().getPropertiesFile();
    const auto previous = props.getValue(kUserPresetsSettingsKey, "[]");
    props.setValue(kUserPresetsSettingsKey, JSON::toString(var(presets), true));
    if (!props.saveIfNeeded()) {
        props.setValue(kUserPresetsSettingsKey, previous);
        throw std::runtime_error("Could not save logical editor user presets");
    }
}

var findPresetByName(Session& session, const String& name) {
    for (const auto& f : factoryPresets())
        if (f["name"].toString() == name) return f;
    for (const auto& u : loadUserPresets(session))
        if (u["name"].toString() == name) return u;
    return {};
}

struct TimeSigSegment {
    double startBeat = 0.0;
    int numerator = 4;
    int denominator = 4;
    double meterBeatLength = 1.0;
    double barLength = 4.0;
};

std::vector<TimeSigSegment> extractTimeSignatureMap(const te::Edit& edit) {
    std::vector<TimeSigSegment> segs;
    const auto& seq = edit.tempoSequence;
    for (int i = 0; i < seq.getNumTimeSigs(); ++i) {
        const auto* ts = seq.getTimeSig(i);
        const int num = std::max(1, ts->numerator.get());
        const int den = std::max(1, ts->denominator.get());
        const double meterBeatLen = 4.0 / static_cast<double>(den);
        segs.push_back({ts->getStartBeat().inBeats(), num, den, meterBeatLen, num * meterBeatLen});
    }
    if (segs.empty())
        segs.push_back({0.0, 4, 4, 1.0, 4.0});
    return segs;
}

double computeBarBeat(const std::vector<TimeSigSegment>& segs, double editBeat) {
    size_t idx = 0;
    for (size_t i = 0; i < segs.size(); ++i) {
        if (segs[i].startBeat <= editBeat + 1.0e-8) idx = i;
        else break;
    }
    const auto& seg = segs[idx];
    const double barStart = seg.startBeat + std::floor((editBeat - seg.startBeat + 1.0e-8) / seg.barLength) * seg.barLength;
    return std::max(0.0, (editBeat - barStart) / seg.meterBeatLength) + 1.0;
}

struct VisibleNoteData {
    int seqChildIndex = -1;
    int visibleIndex = 0;
    double start = 0.0;
    double length = 0.0;
    int pitch = 60;
    int velocity = 100;
    double chance = 1.0;
    bool muted = false;
    bool inScope = true;
    int onsetRankIndex = 0;
};

struct ChordInfo {
    int rank = 0;
    int size = 1;
};

std::vector<ChordInfo> computeChordInfos(const std::vector<VisibleNoteData>& notes, const std::vector<size_t>& sortedOrder, double tolerance) {
    std::vector<ChordInfo> infos(notes.size());
    size_t i = 0;
    while (i < sortedOrder.size()) {
        const double anchorStart = notes[sortedOrder[i]].start;
        size_t j = i + 1;
        while (j < sortedOrder.size() && notes[sortedOrder[j]].start - anchorStart <= tolerance + kBeatEps)
            ++j;
        // Build chord voices sorted by (pitch, start, visibleIndex).
        std::vector<size_t> group(sortedOrder.begin() + (ptrdiff_t)i, sortedOrder.begin() + (ptrdiff_t)j);
        std::stable_sort(group.begin(), group.end(), [&](size_t a, size_t b) {
            if (notes[a].pitch != notes[b].pitch) return notes[a].pitch < notes[b].pitch;
            if (std::abs(notes[a].start - notes[b].start) > kClampEps) return notes[a].start < notes[b].start;
            return notes[a].visibleIndex < notes[b].visibleIndex;
        });
        const int sz = static_cast<int>(group.size());
        for (int r = 0; r < sz; ++r)
            infos[group[(size_t)r]] = {r, sz};
        i = j;
    }
    return infos;
}

bool compareInt(int actual, CondOp op, int v1, int v2) {
    switch (op) {
        case CondOp::Eq: return actual == v1;
        case CondOp::Ne: return actual != v1;
        case CondOp::Lt: return actual < v1;
        case CondOp::Le: return actual <= v1;
        case CondOp::Gt: return actual > v1;
        case CondOp::Ge: return actual >= v1;
        case CondOp::Inside: return v1 <= v2 && actual >= v1 && actual <= v2;
        case CondOp::Outside: return !(v1 <= v2 && actual >= v1 && actual <= v2);
        default: return false;
    }
}

bool compareReal(double actual, CondOp op, double v1, double v2) {
    switch (op) {
        case CondOp::Eq: return std::abs(actual - v1) <= kBeatEps;
        case CondOp::Ne: return std::abs(actual - v1) > kBeatEps;
        case CondOp::Lt: return actual < v1 - kBeatEps;
        case CondOp::Le: return actual <= v1 + kBeatEps;
        case CondOp::Gt: return actual > v1 + kBeatEps;
        case CondOp::Ge: return actual >= v1 - kBeatEps;
        case CondOp::Inside: return actual >= v1 - kBeatEps && actual <= v2 + kBeatEps;
        case CondOp::Outside: return actual < v1 - kBeatEps || actual > v2 + kBeatEps;
        default: return false;
    }
}

int nearestScalePitch(int pitch, const std::vector<int>& pitches) {
    const int clamped = std::clamp(pitch, 0, 127);
    return *std::min_element(pitches.begin(), pitches.end(), [clamped](int a, int b) {
        return std::abs(a - clamped) < std::abs(b - clamped);
    });
}

double unitRandom(std::mt19937& rng) {
    return static_cast<double>(rng()) / 4294967295.0;
}

double symmetricRandom(std::mt19937& rng, double range) {
    return (2.0 * unitRandom(rng) - 1.0) * range;
}

int halfUpRound(double x) {
    return static_cast<int>(std::floor(x + 0.5));
}

struct TargetSpec {
    te::MidiClip* clip = nullptr;
    String clipId;
    bool isSceneCell = false;
    bool hasExplicitIndices = false;
    std::vector<int> explicitIndices;
};

struct ClipExecutionPlan {
    te::MidiClip* clip = nullptr;
    String clipId;
    Array<var> matchedIndices;
    Array<var> noteIds;
    Array<var> previewNotes;
    ValueTree newSequence;
    int changed = 0;
    int clamped = 0;
    bool sequenceModified = false;
};

} // namespace

bool isLogicalReadOnly(Session& session, const var& params) {
    if (!params.isObject()) return false;
    if (hasNonVoid(params, "preview") && params["preview"].isBool() && static_cast<bool>(params["preview"]))
        return true;
    if (hasNonVoid(params, "mode") && params["mode"].isString() && params["mode"].toString() == "select")
        return true;
    if (hasNonVoid(params, "presetName") && params["presetName"].isString() && !hasNonVoid(params, "mode")) {
        const auto preset = findPresetByName(session, params["presetName"].toString().trim());
        if (preset.isObject() && preset["mode"].toString() == "select")
            return true;
    }
    return false;
}

var executeLogicalEditor(Session& session, const String& method, const var& p) {
    if (method == "logical.presets") {
        return object({{"factory", factoryPresets()}, {"user", loadUserPresets(session)}});
    }

    if (method == "logical.preset_save") {
        const auto name = strictString(p, "name", {}).trim();
        require(name.isNotEmpty() && name.length() <= 60 && !name.containsAnyOf("\r\n\t"),
            "Preset name must be 1 to 60 characters on one line");
        require(!isFactoryPresetName(name), "Factory preset cannot be overwritten: " + name);
        const var body = hasNonVoid(p, "preset") ? p["preset"] : p;
        auto normalized = normalizeUserPreset(name, body);

        auto users = loadUserPresets(session);
        int existingIdx = -1;
        for (int i = 0; i < users.size(); ++i) {
            if (users.getReference(i)["name"].toString() == name) {
                existingIdx = i;
                break;
            }
        }
        if (existingIdx >= 0) {
            users.set(existingIdx, normalized);
        } else {
            require(users.size() < kMaxUserPresets, "Maximum of 200 user logical presets reached");
            users.add(normalized);
        }
        saveUserPresets(session, users);
        return normalized;
    }

    if (method == "logical.preset_delete") {
        const auto name = strictString(p, "name", {}).trim();
        require(name.isNotEmpty(), "Preset name is required");
        require(!isFactoryPresetName(name), "Factory preset cannot be deleted: " + name);
        auto users = loadUserPresets(session);
        int existingIdx = -1;
        for (int i = 0; i < users.size(); ++i) {
            if (users.getReference(i)["name"].toString() == name) {
                existingIdx = i;
                break;
            }
        }
        require(existingIdx >= 0, "Logical preset not found: " + name);
        users.remove(existingIdx);
        saveUserPresets(session, users);
        return object({{"deleted", true}, {"name", name}});
    }

    require(method == "midi.logical", "Unknown logical editor method: " + method);

    const bool preview = hasNonVoid(p, "preview") ? strictBool(p, "preview", {}) : false;
    uint32_t seed = 0;
    if (hasNonVoid(p, "seed")) {
        require(!p["seed"].isBool(), "seed must be an integer");
        const double rawSeed = numberField(p, "seed", 0.0, 4294967295.0);
        require(rawSeed == std::floor(rawSeed), "seed must be an integer");
        seed = static_cast<uint32_t>(static_cast<int64_t>(rawSeed));
    }

    // Resolve rule from presetName or explicit {mode, conditions, actions}.
    ParsedRule rule;
    if (hasNonVoid(p, "presetName")) {
        require(!hasNonVoid(p, "conditions") && !hasNonVoid(p, "actions"),
            "presetName cannot be combined with conditions or actions");
        const auto presetName = strictString(p, "presetName", {}).trim();
        const auto preset = findPresetByName(session, presetName);
        require(preset.isObject(), "Logical preset not found: " + presetName);
        if (hasNonVoid(p, "mode")) {
            const auto explicitMode = strictString(p, "mode", {});
            require(explicitMode == preset["mode"].toString(), "presetName mode conflicts with explicit mode");
        }
        rule = parseRule(preset);
    } else {
        rule = parseRule(p);
    }

    const bool mutating = !preview && rule.mode != LogicalMode::Select;
    if (mutating)
        require(!session.edit->getTransport().isRecording(), "Stop recording before editing MIDI tools");

    require(hasNonVoid(p, "targets") && p["targets"].isArray(), "targets must be an array");
    const auto* rawTargets = p["targets"].getArray();
    require(!rawTargets->isEmpty() && rawTargets->size() <= kMaxTargets, "Choose 1..128 MIDI clips");

    std::vector<TargetSpec> targets;
    targets.reserve((size_t)rawTargets->size());
    std::set<String> seenClips;
    for (const auto& item : *rawTargets) {
        require(item.isObject(), "Each target must be an object");
        TargetSpec spec;
        spec.clipId = stringField(item, "clipId");
        require(seenClips.insert(spec.clipId).second, "Use each clip ID once");
        auto* sceneItem = session.sceneClip(spec.clipId);
        spec.isSceneCell = (sceneItem != nullptr);
        auto* clipObj = sceneItem ? sceneItem : session.clip(spec.clipId);
        spec.clip = dynamic_cast<te::MidiClip*>(clipObj);
        require(spec.clip != nullptr, "MIDI clip required");
        require(!spec.clip->state.getChildWithName("AFM_PLAYER").isValid(), String::fromUTF8("请先转为 MIDI，再编辑演奏员音符"));
        require(!spec.clip->state.getChildWithName(harmonyPartType).isValid(), "Detach the harmony part before editing its notes");
        require(!spec.clip->state.hasProperty(drumPatternProperty), "Detach the drum pattern before editing its MIDI notes");
        if (auto* track = spec.clip->getAudioTrack()) requireEditableClips(*track);

        if (hasNonVoid(item, "noteIndices")) {
            require(item["noteIndices"].isArray(), "noteIndices must be an array");
            const auto* idxArr = item["noteIndices"].getArray();
            require(!idxArr->isEmpty() && idxArr->size() <= kMaxLogicalNotes,
                "Choose 1..200000 visible note indices");
            spec.hasExplicitIndices = true;
            spec.explicitIndices.reserve((size_t)idxArr->size());
            for (const auto& rawIdx : *idxArr) {
                const auto holder = object({{"index", rawIdx}});
                spec.explicitIndices.push_back(strictInt(holder, "index", 0, kMaxLogicalNotes - 1, {}));
            }
        }
        targets.push_back(std::move(spec));
    }

    const auto timeSigs = extractTimeSignatureMap(*session.edit);
    std::vector<ClipExecutionPlan> plans;
    plans.reserve(targets.size());
    int totalChanged = 0;
    int totalMatched = 0;
    int totalClamped = 0;

    // Phase 1: Validate all clip constraints & compute full transformation plans before mutating anything.
    for (const auto& target : targets) {
        auto& clip = *target.clip;
        std::vector<int> scalePitchesVec;
        std::array<bool, 128> scalePitchMask{};
        if (rule.usesInScale || rule.usesToScale) {
            const auto scale = clipScaleSettings(clip);
            const int root = static_cast<int>(scale["root"]);
            const auto scaleMode = scale["mode"].toString();
            if (scaleMode == "off") {
                for (const auto& c : rule.conditions)
                    require(c.property != CondProp::InScale,
                        "Condition " + String(c.oneBasedIndex) + ": inScale requires an active project or clip scale (current scale mode is off)");
                for (const auto& a : rule.actions)
                    require(!(a.property == ActProp::Pitch && a.op == ActOp::ToScale),
                        "Action " + String(a.oneBasedIndex) + ": toScale requires an active project or clip scale (current scale mode is off)");
            }
            scalePitchesVec = midiScalePitches(root, scaleMode);
            for (int sp : scalePitchesVec)
                if (sp >= 0 && sp < 128) scalePitchMask[(size_t)sp] = true;
        }

        const double offset = clip.getOffsetInBeats().inBeats();
        const double clipLen = clipLength(clip);
        const double clipStart = target.isSceneCell ? 0.0 : timeBeat(*session.edit, clip.getPosition().getStart());

        // Collect visible notes in exact visibleNotes() order, mapping each back to its SEQUENCE child index.
        const auto seqState = clip.getSequence().state;
        std::unordered_map<const var*, int> stateToChildIdx;
        const int numSeqChildren = seqState.getNumChildren();
        stateToChildIdx.reserve((size_t)numSeqChildren);
        for (int ci = 0; ci < numSeqChildren; ++ci) {
            auto ch = seqState.getChild(ci);
            if (ch.hasType(te::IDs::NOTE))
                if (const auto* ptr = ch.getPropertyPointer(te::IDs::p))
                    stateToChildIdx.emplace(ptr, ci);
        }

        std::vector<te::MidiNote*> ordered;
        const auto& rawNotes = clip.getSequence().getNotes();
        ordered.reserve((size_t)rawNotes.size());
        bool hasPlayerNotes = false;
        for (auto* n : rawNotes) {
            ordered.push_back(n);
            hasPlayerNotes |= n->state.hasProperty("AFM_PLAYER_BAR_START");
        }
        if (hasPlayerNotes) {
            std::stable_sort(ordered.begin(), ordered.end(), [](const te::MidiNote* a, const te::MidiNote* b) {
                if (a->getStartBeat() != b->getStartBeat()) return a->getStartBeat() < b->getStartBeat();
                if (a->state.hasProperty("AFM_PLAYER_BAR_START") && b->state.hasProperty("AFM_PLAYER_BAR_START")) {
                    if (a->getNoteNumber() != b->getNoteNumber()) return a->getNoteNumber() < b->getNoteNumber();
                    if (a->getLengthBeats() != b->getLengthBeats()) return a->getLengthBeats() < b->getLengthBeats();
                    return a->getVelocity() < b->getVelocity();
                }
                return false;
            });
        }

        std::vector<VisibleNoteData> visible;
        visible.reserve(ordered.size());
        for (auto* n : ordered) {
            const double onset = n->getStartBeat().inBeats() - offset;
            const double from = std::max(0.0, onset);
            const double to = std::min(clipLen, onset + n->getLengthBeats().inBeats());
            if (to > from + kBeatEps) {
                const auto* ptr = n->state.getPropertyPointer(te::IDs::p);
                const auto it = ptr ? stateToChildIdx.find(ptr) : stateToChildIdx.end();
                const int seqIdx = (it != stateToChildIdx.end() && seqState.getChild(it->second) == n->state)
                    ? it->second
                    : seqState.indexOf(n->state);
                const double ch = n->state.hasProperty("AFM_CHANCE")
                    ? std::clamp(static_cast<double>(n->state["AFM_CHANCE"]), 0.0, 1.0)
                    : 1.0;
                visible.push_back({
                    seqIdx,
                    static_cast<int>(visible.size()),
                    from,
                    to - from,
                    n->getNoteNumber(),
                    n->getVelocity(),
                    ch,
                    n->isMute(),
                    !target.hasExplicitIndices,
                    0
                });
            }
        }

        if (target.hasExplicitIndices) {
            require(!visible.empty(), "Choose 1..200000 visible note indices");
            for (int idx : target.explicitIndices) {
                require(idx >= 0 && (size_t)idx < visible.size(), "noteIndices index out of range");
                require(!visible[(size_t)idx].inScope, "Use each note index once");
                visible[(size_t)idx].inScope = true;
            }
        }

        // Order visible notes by onset (then pitch, then visibleIndex) only when needed for `index` or chord clustering.
        std::vector<size_t> onsetOrder;
        if (rule.usesIndexOrChord) {
            onsetOrder.resize(visible.size());
            for (size_t i = 0; i < visible.size(); ++i) onsetOrder[i] = i;
            std::stable_sort(onsetOrder.begin(), onsetOrder.end(), [&](size_t a, size_t b) {
                if (std::abs(visible[a].start - visible[b].start) > kClampEps)
                    return visible[a].start < visible[b].start;
                if (visible[a].pitch != visible[b].pitch)
                    return visible[a].pitch < visible[b].pitch;
                return visible[a].visibleIndex < visible[b].visibleIndex;
            });
            for (size_t rank = 0; rank < onsetOrder.size(); ++rank)
                visible[onsetOrder[rank]].onsetRankIndex = static_cast<int>(rank);
        }

        // Precompute chord clustering per distinct tolerance used in conditions.
        std::map<int64_t, std::vector<ChordInfo>> chordCache;
        for (const auto& c : rule.conditions) {
            if (c.property == CondProp::ChordRank || c.property == CondProp::ChordSize) {
                const auto key = static_cast<int64_t>(std::llround(c.tolerance * 1e9));
                if (!chordCache.contains(key))
                    chordCache.emplace(key, computeChordInfos(visible, onsetOrder, c.tolerance));
            }
        }

        // Evaluate conditions for every in-scope visible note.
        std::vector<size_t> matched;
        matched.reserve(visible.size());
        for (size_t i = 0; i < visible.size(); ++i) {
            const auto& n = visible[i];
            if (!n.inScope) continue;
            bool allPass = true;
            for (const auto& c : rule.conditions) {
                bool res = false;
                switch (c.property) {
                    case CondProp::Pitch:
                        if (c.op == CondOp::In)
                            res = std::find(c.values.begin(), c.values.end(), n.pitch) != c.values.end();
                        else
                            res = compareInt(n.pitch, c.op, static_cast<int>(c.value), static_cast<int>(c.value2));
                        break;
                    case CondProp::PitchClass: {
                        const int pc = ((n.pitch % 12) + 12) % 12;
                        if (c.op == CondOp::In)
                            res = std::find(c.values.begin(), c.values.end(), pc) != c.values.end();
                        else
                            res = compareInt(pc, c.op, static_cast<int>(c.value), static_cast<int>(c.value2));
                        break;
                    }
                    case CondProp::Velocity:
                        res = compareInt(n.velocity, c.op, static_cast<int>(c.value), static_cast<int>(c.value2));
                        break;
                    case CondProp::Length:
                        res = compareReal(n.length, c.op, c.value, c.value2);
                        break;
                    case CondProp::Position:
                        res = compareReal(n.start, c.op, c.value, c.value2);
                        break;
                    case CondProp::BeatPosition: {
                        double phase = std::fmod(n.start, c.grid);
                        if (phase < 0.0) phase += c.grid;
                        if (phase >= c.grid - kBeatEps || std::abs(phase) <= kBeatEps) phase = 0.0;
                        res = compareReal(phase, c.op, c.value, c.value2);
                        break;
                    }
                    case CondProp::BarBeat: {
                        const double bb = computeBarBeat(timeSigs, clipStart + n.start);
                        res = compareReal(bb, c.op, c.value, c.value2);
                        break;
                    }
                    case CondProp::Chance:
                        res = compareReal(n.chance, c.op, c.value, c.value2);
                        break;
                    case CondProp::Muted:
                        res = (n.muted == c.boolValue);
                        break;
                    case CondProp::InScale: {
                        const bool insideScale = (n.pitch >= 0 && n.pitch < 128) && scalePitchMask[(size_t)n.pitch];
                        res = (insideScale == c.boolValue);
                        break;
                    }
                    case CondProp::ChordRank: {
                        const auto key = static_cast<int64_t>(std::llround(c.tolerance * 1e9));
                        const auto& ci = chordCache.at(key)[i];
                        const int rawV1 = static_cast<int>(c.value);
                        const int rawV2 = static_cast<int>(c.value2);
                        const int v1 = rawV1 < 0 ? (ci.size + rawV1) : rawV1;
                        const int v2 = rawV2 < 0 ? (ci.size + rawV2) : rawV2;
                        res = compareInt(ci.rank, c.op, v1, v2);
                        break;
                    }
                    case CondProp::ChordSize: {
                        const auto key = static_cast<int64_t>(std::llround(c.tolerance * 1e9));
                        const auto& ci = chordCache.at(key)[i];
                        res = compareInt(ci.size, c.op, static_cast<int>(c.value), static_cast<int>(c.value2));
                        break;
                    }
                    case CondProp::Index:
                        if (c.op == CondOp::Every) {
                            const int period = static_cast<int>(c.value);
                            const int modTarget = static_cast<int>(c.value2);
                            res = (n.onsetRankIndex % period) == modTarget;
                        } else {
                            res = compareInt(n.onsetRankIndex, c.op, static_cast<int>(c.value), static_cast<int>(c.value2));
                        }
                        break;
                }
                if (c.negate) res = !res;
                if (!res) {
                    allPass = false;
                    break;
                }
            }
            if (allPass) matched.push_back(i);
        }

        if (rule.mode == LogicalMode::Copy)
            require(numSeqChildren + (int)matched.size() <= kMaxLogicalNotes, "MIDI clip exceeds 200000 events");

        ClipExecutionPlan plan;
        plan.clip = &clip;
        plan.clipId = target.clipId;
        for (size_t idx : matched)
            plan.matchedIndices.add(static_cast<int>(idx));
        totalMatched += static_cast<int>(matched.size());

        static const Identifier idPitch("pitch");
        static const Identifier idStartBeat("startBeat");
        static const Identifier idLengthBeats("lengthBeats");
        static const Identifier idVelocity("velocity");
        static const Identifier idStartsBeforeClip("startsBeforeClip");
        static const Identifier idNoteId("noteId");
        static const Identifier idMuted("muted");
        static const Identifier idOriginalTiming("originalTiming");
        static const Identifier idChance("chance");
        static const Identifier idVelocityRange("velocityRange");
        static const Identifier idChanceProp("AFM_CHANCE");
        static const Identifier idVelRangeProp("AFM_VELOCITY_RANGE");

        auto buildNoteVar = [&](const ValueTree& origState, double seqBeat, double seqLen,
                                int pitch, int vel, bool muted, double chance,
                                bool isCopy, int copyVisIdx, double copyShift) -> var {
            const double onset = seqBeat - offset;
            const double s = std::max(0.0, onset);
            const double e = std::min(clipLen, onset + seqLen);
            if (e <= s + kBeatEps) return {};
            auto* dyn = new DynamicObject();
            dyn->setProperty(idPitch, pitch);
            dyn->setProperty(idStartBeat, s);
            dyn->setProperty(idLengthBeats, e - s);
            dyn->setProperty(idVelocity, vel);
            if (onset < -1e-6) dyn->setProperty(idStartsBeforeClip, true);
            if (isCopy)
                dyn->setProperty(idNoteId, "preview-copy-" + String(copyVisIdx));
            else if (origState.hasProperty(noteIdProperty))
                dyn->setProperty(idNoteId, origState[noteIdProperty]);
            if (muted) dyn->setProperty(idMuted, true);
            if (origState.hasProperty(originalStartProperty)) {
                auto* ot = new DynamicObject();
                ot->setProperty(idStartBeat, static_cast<double>(origState[originalStartProperty]) + (isCopy ? copyShift : 0.0) - offset);
                ot->setProperty(idLengthBeats, static_cast<double>(origState[originalLengthProperty]));
                dyn->setProperty(idOriginalTiming, var(ot));
            }
            if (std::abs(chance - 1.0) > kBeatEps)
                dyn->setProperty(idChance, std::clamp(chance, 0.0, 1.0));
            if (origState.hasProperty(idVelRangeProp) && static_cast<int>(origState[idVelRangeProp]) != 0)
                dyn->setProperty(idVelocityRange, std::clamp(static_cast<int>(origState[idVelRangeProp]), -127, 127));
            return var(dyn);
        };

        if (rule.mode == LogicalMode::Select) {
            if (preview) {
                plan.previewNotes.ensureStorageAllocated(static_cast<int>(ordered.size()));
                for (auto* n : ordered) {
                    const double ch = n->state.hasProperty(idChanceProp)
                        ? std::clamp(static_cast<double>(n->state[idChanceProp]), 0.0, 1.0)
                        : 1.0;
                    auto nv = buildNoteVar(n->state, n->getStartBeat().inBeats(), n->getLengthBeats().inBeats(),
                                           n->getNoteNumber(), n->getVelocity(), n->isMute(), ch, false, 0, 0.0);
                    if (nv.isObject()) plan.previewNotes.add(std::move(nv));
                }
            }
            plans.push_back(std::move(plan));
            continue;
        }

        // MapseqChildIndex -> edited action result for delete / transform / copy.
        struct ChildActionOutcome {
            bool deleted = false;
            bool transformed = false;
            bool copied = false;
            double start = 0.0;
            double length = 0.0;
            int pitch = 60;
            int velocity = 100;
            double chance = 1.0;
            bool muted = false;
            bool timingChanged = false;
            int visibleIdx = 0;
        };
        std::vector<ChildActionOutcome> childOutcomes((size_t)numSeqChildren);

        std::mt19937 rng(seed);
        const double minLen = std::min(kTickBeats, clipLen);
        const double maxStart = std::max(0.0, clipLen - minLen);

        for (size_t mIdx : matched) {
            const auto& orig = visible[mIdx];
            if (orig.seqChildIndex < 0) continue;
            auto& out = childOutcomes[(size_t)orig.seqChildIndex];
            out.visibleIdx = orig.visibleIndex;

            if (rule.mode == LogicalMode::Delete) {
                out.deleted = true;
                ++plan.changed;
                continue;
            }

            double start = orig.start;
            double len = orig.length;
            int pitch = orig.pitch;
            int vel = orig.velocity;
            double chance = orig.chance;
            bool muted = orig.muted;
            bool wasClamped = false;

            for (const auto& act : rule.actions) {
                switch (act.property) {
                    case ActProp::Pitch:
                        if (act.op == ActOp::Set) pitch = static_cast<int>(act.value);
                        else if (act.op == ActOp::Add) pitch += static_cast<int>(act.value);
                        else if (act.op == ActOp::Mirror) pitch = halfUpRound(2.0 * act.value - static_cast<double>(pitch));
                        else if (act.op == ActOp::Random) {
                            const int lo = static_cast<int>(act.value);
                            const int hi = static_cast<int>(act.value2);
                            const int span = hi - lo + 1;
                            const int delta = lo + static_cast<int>(std::floor((static_cast<double>(rng()) / 4294967296.0) * span));
                            pitch += delta;
                        } else if (act.op == ActOp::ToScale) {
                            if (pitch < 0 || pitch > 127) {
                                pitch = std::clamp(pitch, 0, 127);
                                wasClamped = true;
                            }
                            pitch = nearestScalePitch(pitch, scalePitchesVec);
                        }
                        break;

                    case ActProp::Velocity:
                        if (act.op == ActOp::Set) vel = static_cast<int>(act.value);
                        else if (act.op == ActOp::Add) vel = halfUpRound(static_cast<double>(vel) + act.value);
                        else if (act.op == ActOp::Multiply) vel = halfUpRound(static_cast<double>(vel) * (act.value / 100.0));
                        else if (act.op == ActOp::Compress) vel = halfUpRound(act.value + (static_cast<double>(vel) - act.value) * act.value2);
                        else if (act.op == ActOp::Limit) vel = std::clamp(vel, static_cast<int>(act.value), static_cast<int>(act.value2));
                        else if (act.op == ActOp::Random) vel = halfUpRound(static_cast<double>(vel) + symmetricRandom(rng, act.value));
                        break;

                    case ActProp::Length:
                        if (act.op == ActOp::Set) len = act.value;
                        else if (act.op == ActOp::Add) len += act.value;
                        else if (act.op == ActOp::Multiply) len *= (act.value / 100.0);
                        else if (act.op == ActOp::Limit) len = std::clamp(len, act.value, act.value2);
                        else if (act.op == ActOp::Random) len += symmetricRandom(rng, act.value) * kTickBeats;
                        break;

                    case ActProp::Position:
                        if (act.op == ActOp::Add) start += act.value;
                        else if (act.op == ActOp::Random) start += symmetricRandom(rng, act.value) * kTickBeats;
                        else if (act.op == ActOp::Multiply) start *= (act.value / 100.0);
                        break;

                    case ActProp::Chance:
                        if (act.op == ActOp::Set) chance = act.value;
                        else if (act.op == ActOp::Add) chance += act.value;
                        break;

                    case ActProp::Muted:
                        if (act.op == ActOp::Set) muted = act.boolValue;
                        else if (act.op == ActOp::Toggle) muted = !muted;
                        break;
                }
            }

            if (pitch < 0 || pitch > 127) {
                pitch = std::clamp(pitch, 0, 127);
                wasClamped = true;
            }
            if (vel < 1 || vel > 127) {
                vel = std::clamp(vel, 1, 127);
                wasClamped = true;
            }
            if (start < -kClampEps || start > maxStart + kClampEps) {
                start = std::clamp(start, 0.0, maxStart);
                wasClamped = true;
            } else {
                start = std::clamp(start, 0.0, maxStart);
            }
            const double maxLen = std::max(minLen, clipLen - start);
            if (len < minLen - kClampEps || len > maxLen + kClampEps) {
                len = std::clamp(len, minLen, maxLen);
                wasClamped = true;
            } else {
                len = std::clamp(len, minLen, maxLen);
            }
            if (chance < -kClampEps || chance > 1.0 + kClampEps) {
                chance = std::clamp(chance, 0.0, 1.0);
                wasClamped = true;
            } else {
                chance = std::clamp(chance, 0.0, 1.0);
            }

            if (wasClamped) ++plan.clamped;

            const bool timingDiff = std::abs(start - orig.start) > kClampEps || std::abs(len - orig.length) > kClampEps;
            const bool anyDiff = timingDiff || pitch != orig.pitch || vel != orig.velocity
                || std::abs(chance - orig.chance) > kBeatEps || muted != orig.muted;

            out.start = start;
            out.length = len;
            out.pitch = pitch;
            out.velocity = vel;
            out.chance = chance;
            out.muted = muted;
            out.timingChanged = timingDiff;

            if (rule.mode == LogicalMode::Copy) {
                out.copied = true;
                ++plan.changed;
            } else {
                out.transformed = true;
                if (anyDiff) ++plan.changed;
            }
        }

        if (preview) {
            struct PreviewEntry {
                ValueTree origState;
                double seqBeat = 0.0;
                double seqLen = 0.0;
                int pitch = 60;
                int velocity = 100;
                bool muted = false;
                double chance = 1.0;
                bool isCopy = false;
                int copyVisibleIdx = 0;
                double copyShift = 0.0;
            };
            std::vector<PreviewEntry> entries;
            entries.reserve((size_t)numSeqChildren + (rule.mode == LogicalMode::Copy ? matched.size() : 0));
            for (int ci = 0; ci < numSeqChildren; ++ci) {
                const auto child = seqState.getChild(ci);
                if (!child.hasType(te::IDs::NOTE)) continue;
                const auto& out = childOutcomes[(size_t)ci];
                if (out.deleted) continue;
                const double origBeat = static_cast<double>(child[te::IDs::b]);
                const double origLen = static_cast<double>(child[te::IDs::l]);
                if (out.transformed) {
                    entries.push_back({
                        child,
                        out.timingChanged ? (out.start + offset) : origBeat,
                        out.timingChanged ? out.length : origLen,
                        out.pitch,
                        out.velocity,
                        out.muted,
                        out.chance,
                        false,
                        0,
                        0.0
                    });
                    continue;
                }
                const double origChance = child.hasProperty(idChanceProp)
                    ? std::clamp(static_cast<double>(child[idChanceProp]), 0.0, 1.0)
                    : 1.0;
                entries.push_back({
                    child,
                    origBeat,
                    origLen,
                    static_cast<int>(child[te::IDs::p]),
                    static_cast<int>(child[te::IDs::v]),
                    static_cast<bool>(child[te::IDs::m]),
                    origChance,
                    false,
                    0,
                    0.0
                });
                if (out.copied) {
                    entries.push_back({
                        child,
                        out.start + offset,
                        out.length,
                        out.pitch,
                        out.velocity,
                        out.muted,
                        out.chance,
                        true,
                        out.visibleIdx,
                        (out.start + offset) - origBeat
                    });
                }
            }
            std::vector<size_t> orderIdx(entries.size());
            for (size_t i = 0; i < entries.size(); ++i) orderIdx[i] = i;
            std::sort(orderIdx.begin(), orderIdx.end(), [&](size_t a, size_t b) {
                return entries[a].seqBeat < entries[b].seqBeat;
            });
            plan.previewNotes.ensureStorageAllocated(static_cast<int>(orderIdx.size()));
            for (size_t idx : orderIdx) {
                const auto& e = entries[idx];
                auto nv = buildNoteVar(e.origState, e.seqBeat, e.seqLen, e.pitch, e.velocity,
                                       e.muted, e.chance, e.isCopy, e.copyVisibleIdx, e.copyShift);
                if (nv.isObject()) plan.previewNotes.add(std::move(nv));
            }
        } else {
            // Build detached SEQUENCE ValueTree preserving all CC, pitch bend, sysex, note metadata.
            ValueTree nextSeq(te::IDs::SEQUENCE);
            nextSeq.copyPropertiesFrom(seqState, nullptr);
            std::vector<std::pair<int, String>> collectedNoteIds;
            collectedNoteIds.reserve(matched.size());

            auto applyOutcomeToNoteTree = [&](ValueTree& node, const ChildActionOutcome& out, bool forceTiming) {
                if (forceTiming || out.timingChanged) {
                    node.setProperty(te::IDs::b, out.start + offset, nullptr);
                    node.setProperty(te::IDs::l, out.length, nullptr);
                }
                node.setProperty(te::IDs::p, out.pitch, nullptr);
                node.setProperty(te::IDs::v, out.velocity, nullptr);
                if (out.muted)
                    node.setProperty(te::IDs::m, true, nullptr);
                else
                    node.removeProperty(te::IDs::m, nullptr);
                if (std::abs(out.chance - 1.0) <= kBeatEps)
                    node.removeProperty(idChanceProp, nullptr);
                else
                    node.setProperty(idChanceProp, out.chance, nullptr);
            };

            for (int ci = 0; ci < numSeqChildren; ++ci) {
                const auto child = seqState.getChild(ci);
                if (!child.hasType(te::IDs::NOTE)) {
                    nextSeq.appendChild(child.createCopy(), nullptr);
                    continue;
                }
                const auto& out = childOutcomes[(size_t)ci];
                if (out.deleted) {
                    plan.sequenceModified = true;
                    continue;
                }
                if (out.transformed) {
                    auto edited = child.createCopy();
                    if (!edited.hasProperty(noteIdProperty)) {
                        edited.setProperty(noteIdProperty, Uuid().toString(), nullptr);
                        plan.sequenceModified = true;
                    }
                    if (edited.hasProperty(noteIdProperty))
                        collectedNoteIds.emplace_back(out.visibleIdx, edited[noteIdProperty].toString());
                    applyOutcomeToNoteTree(edited, out, false);
                    if (plan.changed > 0) plan.sequenceModified = true;
                    nextSeq.appendChild(edited, nullptr);
                    continue;
                }
                if (out.copied) {
                    nextSeq.appendChild(child.createCopy(), nullptr);
                    auto copyNode = child.createCopy();
                    const double oldSeqBeat = static_cast<double>(child[te::IDs::b]);
                    shiftOriginalTiming(copyNode, (out.start + offset) - oldSeqBeat);
                    copyNode.removeProperty("AFM_SPLIT_NOTE", nullptr);
                    const String newId = Uuid().toString();
                    copyNode.setProperty(noteIdProperty, newId, nullptr);
                    collectedNoteIds.emplace_back(out.visibleIdx, newId);
                    applyOutcomeToNoteTree(copyNode, out, true);
                    nextSeq.appendChild(copyNode, nullptr);
                    plan.sequenceModified = true;
                    continue;
                }
                nextSeq.appendChild(child.createCopy(), nullptr);
            }

            if (!collectedNoteIds.empty()) {
                std::sort(collectedNoteIds.begin(), collectedNoteIds.end(),
                          [](const auto& a, const auto& b) { return a.first < b.first; });
                for (const auto& [_, nid] : collectedNoteIds)
                    plan.noteIds.add(nid);
            }
            plan.newSequence = std::move(nextSeq);
        }

        totalChanged += plan.changed;
        totalClamped += plan.clamped;
        plans.push_back(std::move(plan));
    }

    // Phase 2: Commit mutations in one UndoManager transaction if not preview / select.
    if (mutating) {
        auto* undo = &session.edit->getUndoManager();
        for (auto& plan : plans) {
            if (!plan.sequenceModified) continue;
            auto& clip = *plan.clip;
            if (!clip.hasAnyTakes()) {
                auto oldSeq = clip.getSequence().state;
                auto parent = oldSeq.getParent();
                const int seqIdx = parent.indexOf(oldSeq);
                require(parent == clip.state && seqIdx >= 0, "Invalid MIDI clip sequence state");
                parent.removeChild(seqIdx, undo);
                parent.addChild(plan.newSequence, seqIdx, undo);
                te::Clip::Ptr keepClip(&clip);
                auto notify = [keepClip] {
                    if (auto* mc = dynamic_cast<te::MidiClip*>(keepClip.get()))
                        if (mc->hasValidSequence())
                            mc->getSequence().state.sendPropertyChangeMessage(te::IDs::channelNumber);
                };
                undo->perform(new CallbackAction(notify, notify));
            } else {
                te::MidiList sourceList(plan.newSequence, nullptr);
                clip.getSequence().copyFrom(sourceList, undo);
            }
            if (clip.state.hasProperty(patternProperty))
                syncPatternClipEdits(clip);
        }
    }

    Array<var> clipResults;
    for (const auto& plan : plans) {
        auto row = object({{"clipId", plan.clipId}, {"matched", plan.matchedIndices}});
        auto* dyn = row.getDynamicObject();
        if (!preview && (rule.mode == LogicalMode::Transform || rule.mode == LogicalMode::Copy))
            dyn->setProperty("noteIds", plan.noteIds);
        if (preview)
            dyn->setProperty("notes", plan.previewNotes);
        clipResults.add(row);
    }

    return object({
        {"changed", totalChanged},
        {"clips", clipResults},
        {"matchedCount", totalMatched},
        {"clamped", totalClamped},
        {"revision", session.revision}
    });
}

} // namespace afm
