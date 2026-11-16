#include "FollowActions.h"
#include "DrumPattern.h"
#include "MultiPattern.h"
#include "Harmony.h"
#include <tracktion_graph/tracktion_graph.h>
#include <3rd_party/crill/seqlock_object.h>
#include <tracktion_engine/playback/graph/tracktion_TracktionEngineNode.h>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>
#include <random>

namespace afm {
using namespace juce;

namespace {
constexpr double maxSceneFollowBeats = 4096.0;
constexpr double minSceneFollowBeats = 0.0625;
constexpr int maxFollowLoops = 1024;
constexpr int maxFollowBars = 1024;
constexpr double monoBoundaryEps = 1.0e-11;

const Identifier sceneIdProp("AFM_SCENE_ID");
const Identifier stopEmptyProp("AFM_STOP_EMPTY");
const Identifier sceneLoopProp("AFM_SCENE_LOOP");
const Identifier followSeedProp("AFM_FOLLOW_SEED");
const Identifier clipSeedProp("AFM_CLIP_SEED");
const Identifier followTreeType("AFM_FOLLOW");
const Identifier sceneRenderType("AFM_SCENE_RENDER");
const Identifier sceneRenderTrackType("AFM_SCENE_RENDER_TRACK");
const Identifier chanceProp("AFM_CHANCE");
const Identifier velocityRangeProp("AFM_VELOCITY_RANGE");

inline uint32_t mix32(uint32_t h) noexcept {
    h ^= h >> 16;
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    h *= 0xc2b2ae35u;
    h ^= h >> 16;
    return h;
}

inline uint32_t hashFollowStream(uint32_t seed, uint32_t streamId, uint32_t stepIndex, uint32_t salt) noexcept {
    uint32_t h = mix32(seed ^ 0x9e3779b9u);
    h = mix32(h ^ (streamId * 0xcc9e2d51u));
    h = mix32(h ^ (stepIndex * 0x1b873593u));
    h = mix32(h ^ salt);
    return h;
}

inline double uniform01(uint32_t h) noexcept {
    return (static_cast<double>(h) + 0.5) / 4294967296.0;
}

uint32_t uint32Field(const var& p, const Identifier& key) {
    const auto& v = p[key];
    require(!v.isBool() && (v.isInt() || v.isInt64() || v.isDouble()), "Missing integer: " + key.toString());
    const double n = static_cast<double>(v);
    require(std::isfinite(n) && n >= 0.0 && n <= 4294967295.0 && n == std::floor(n),
        key.toString() + " must be an integer in 0..4294967295");
    return static_cast<uint32_t>(static_cast<int64_t>(n));
}

int findSceneIndexById(const te::Edit& edit, const String& id) {
    const auto scenes = const_cast<te::Edit&>(edit).getSceneList().getScenes();
    for (int i = 0; i < scenes.size(); ++i)
        if (scenes[i]->state[sceneIdProp].toString() == id)
            return i;
    return -1;
}

te::Scene& requireSceneById(te::Edit& edit, const String& id) {
    for (auto* scene : edit.getSceneList().getScenes())
        if (scene->state[sceneIdProp].toString() == id)
            return *scene;
    throw std::runtime_error("Scene not found");
}

MeterBar meterBarInPlan(const std::vector<MeterPoint>& meters, double beat) noexcept {
    if (meters.empty()) {
        const double bar = std::floor((beat + timelineEpsilon) / 4.0) * 4.0;
        return {bar, bar + 4.0};
    }
    size_t idx = 0;
    for (size_t i = 0; i < meters.size(); ++i) {
        if (meters[i].beat <= beat + timelineEpsilon)
            idx = i;
        else
            break;
    }
    const auto& cur = meters[idx];
    const double len = std::max(minSceneFollowBeats, cur.barLength());
    const double bar = cur.beat + std::floor((beat - cur.beat + timelineEpsilon) / len) * len;
    const double end = (idx + 1 < meters.size()) ? std::min(bar + len, meters[idx + 1].beat) : (bar + len);
    return {bar, std::max(bar + midiTick, end)};
}

double advanceBarsInPlan(const std::vector<MeterPoint>& meters, double beat, int bars) noexcept {
    if (bars <= 0)
        return beat;
    auto bar = meterBarInPlan(meters, beat);
    const double offset = std::max(0.0, beat - bar.start);
    for (int i = 0; i < bars; ++i)
        bar = meterBarInPlan(meters, bar.end);
    return std::min(bar.start + offset, bar.end);
}

double quantizeBeatInPlan(const std::vector<MeterPoint>& meters, double beat, FollowQuantizeKind quantize) noexcept {
    if (quantize == FollowQuantizeKind::None)
        return beat;
    const auto bar = meterBarInPlan(meters, beat);
    if (quantize == FollowQuantizeKind::Bar)
        return (beat - bar.start < timelineEpsilon) ? bar.start : bar.end;
    const double unit = (quantize == FollowQuantizeKind::Beat) ? 1.0 : 0.5;
    return std::min(bar.end, bar.start + std::ceil((beat - bar.start - timelineEpsilon) / unit) * unit);
}

struct CellFollowSpec {
    bool hasCell = false;
    bool hasFollow = false;
    FollowActionKind actionA = FollowActionKind::None;
    FollowActionKind actionB = FollowActionKind::None;
    double chanceA = 1.0;
    bool linked = true;
    double followBeats = 4.0;
    double clipLengthBeats = 4.0;
    int loops = 1;
    int jumpIndexA = 0;
    int jumpIndexB = 0;
    FollowQuantizeKind quantize = FollowQuantizeKind::None;
    std::shared_ptr<te::LaunchHandle> handle;

    double cycleDurationBeats() const noexcept {
        const double base = linked ? clipLengthBeats : followBeats;
        return std::max(minSceneFollowBeats, base * static_cast<double>(std::max(1, loops)));
    }
};

struct SceneFollowSpec {
    String sceneId;
    bool stopEmpty = false;
    bool hasFollow = false;
    FollowActionKind actionA = FollowActionKind::None;
    FollowActionKind actionB = FollowActionKind::None;
    double chanceA = 1.0;
    int bars = 1;
    int jumpIndexA = 0;
    int jumpIndexB = 0;
    FollowQuantizeKind quantize = FollowQuantizeKind::None;
};

struct TrackColumnPlan {
    te::EditItemID trackId;
    uint32_t streamId = 0;
    std::vector<CellFollowSpec> slots;
    std::vector<int> populatedSlots;
};

struct RenderTrackStart {
    te::EditItemID trackId;
    int slotIndex = -1;
};

struct FollowPlan {
    uint64_t generation = 0;
    uint32_t followSeed = 0;
    std::vector<MeterPoint> meters;
    std::vector<SceneFollowSpec> scenes;
    std::vector<TrackColumnPlan> tracks;

    bool hasRenderTrigger = false;
    double renderLaunchBeat = 0.0;
    double renderLaunchSeconds = 0.0;
    int renderSceneIndex = -1;
    te::EditItemID renderOnlyTrackId;
    std::vector<RenderTrackStart> renderTrackStarts;
};

CellFollowSpec readCellFollowSpec(te::Clip& clip) {
    CellFollowSpec spec;
    spec.hasCell = true;
    spec.clipLengthBeats = std::clamp(clipLength(clip), minSceneFollowBeats, maxSceneFollowBeats);
    spec.followBeats = spec.clipLengthBeats;
    spec.handle = clip.getLaunchHandle();

    const auto f = clip.state.getChildWithName(followTreeType);
    if (f.isValid()) {
        if (f.hasProperty("actionA")) spec.actionA = parseFollowAction(f["actionA"].toString());
        if (f.hasProperty("actionB")) spec.actionB = parseFollowAction(f["actionB"].toString());
        if (f.hasProperty("chanceA")) spec.chanceA = std::clamp(static_cast<double>(f["chanceA"]), 0.0, 1.0);
        if (f.hasProperty("linked")) spec.linked = static_cast<bool>(f["linked"]);
        if (f.hasProperty("followBeats"))
            spec.followBeats = std::clamp(static_cast<double>(f["followBeats"]), minSceneFollowBeats, maxSceneFollowBeats);
        if (f.hasProperty("loops"))
            spec.loops = std::clamp(static_cast<int>(f["loops"]), 1, maxFollowLoops);
        if (f.hasProperty("jumpIndexA"))
            spec.jumpIndexA = std::max(0, static_cast<int>(f["jumpIndexA"]));
        if (f.hasProperty("jumpIndexB"))
            spec.jumpIndexB = std::max(0, static_cast<int>(f["jumpIndexB"]));
        if (f.hasProperty("quantize"))
            spec.quantize = parseFollowQuantize(f["quantize"].toString());
    }
    spec.hasFollow = (spec.actionA != FollowActionKind::None || spec.actionB != FollowActionKind::None);
    return spec;
}

SceneFollowSpec readSceneFollowSpec(const te::Scene& scene) {
    SceneFollowSpec spec;
    spec.sceneId = scene.state[sceneIdProp].toString();
    spec.stopEmpty = static_cast<bool>(scene.state[stopEmptyProp]);
    const auto f = scene.state.getChildWithName(followTreeType);
    if (f.isValid()) {
        if (f.hasProperty("actionA")) spec.actionA = parseFollowAction(f["actionA"].toString());
        if (f.hasProperty("actionB")) spec.actionB = parseFollowAction(f["actionB"].toString());
        if (f.hasProperty("chanceA")) spec.chanceA = std::clamp(static_cast<double>(f["chanceA"]), 0.0, 1.0);
        if (f.hasProperty("bars")) spec.bars = std::clamp(static_cast<int>(f["bars"]), 1, maxFollowBars);
        if (f.hasProperty("jumpIndexA")) spec.jumpIndexA = std::max(0, static_cast<int>(f["jumpIndexA"]));
        if (f.hasProperty("jumpIndexB")) spec.jumpIndexB = std::max(0, static_cast<int>(f["jumpIndexB"]));
        if (f.hasProperty("quantize")) spec.quantize = parseFollowQuantize(f["quantize"].toString());
    }
    spec.hasFollow = (spec.actionA != FollowActionKind::None || spec.actionB != FollowActionKind::None);
    return spec;
}

enum class RuntimeCommandKind : uint8_t {
    LaunchScene = 0,
    LaunchCell,
    Stop,
    Reset
};

struct RuntimeCommand {
    RuntimeCommandKind kind = RuntimeCommandKind::Reset;
    int sceneOrSlotIndex = -1;
    te::EditItemID trackId;
    bool hasTrackFilter = false;
    double launchEditBeat = 0.0;
    bool hasTargetMono = false;
    double targetMono = 0.0;
};

struct TrackRuntimeState {
    te::EditItemID trackId;
    int currentSlot = -1;
    bool followArmed = false;
    bool hasStartMono = false;
    double startEditBeat = 0.0;
    double startMono = 0.0;
    uint32_t stepCounter = 0;
};

class FollowActionCoordinator {
public:
    void publishPlan(std::shared_ptr<const FollowPlan> next) {
        // Retain retired plans on the message thread so old plans are never freed on the audio thread.
        auto previous = activePlan.exchange(std::move(next), std::memory_order_acq_rel);
        if (previous) {
            retiredPlans[retiredCursor] = std::move(previous);
            retiredCursor = (retiredCursor + 1) % retiredPlans.size();
        }
    }

    void pushCommand(const RuntimeCommand& cmd) noexcept {
        if (cmd.kind == RuntimeCommandKind::LaunchScene)
            publishedSceneIndex.store(cmd.sceneOrSlotIndex, std::memory_order_release);
        else if (cmd.kind == RuntimeCommandKind::Reset || (cmd.kind == RuntimeCommandKind::Stop && !cmd.hasTrackFilter))
            publishedSceneIndex.store(-1, std::memory_order_release);

        const auto scope = commandFifo.write(1);
        if (scope.blockSize1 == 1)
            commandBuffer[(size_t)scope.startIndex1] = cmd;
    }

    int currentActiveSceneIndex() const noexcept {
        return publishedSceneIndex.load(std::memory_order_acquire);
    }

    String currentActiveSceneId(const te::Edit& edit) const {
        const int idx = publishedSceneIndex.load(std::memory_order_acquire);
        const auto scenes = const_cast<te::Edit&>(edit).getSceneList().getScenes();
        if (idx >= 0 && idx < scenes.size())
            return scenes[idx]->state[sceneIdProp].toString();
        return {};
    }

    void prepareBlock(te::ProcessState& ps, Range<int64_t> referenceSampleRange, bool forRendering) noexcept {
        // Multiple tracks invoke prepareLauncherBlock for the same referenceSampleRange; run once per block.
        const int64_t refStart = referenceSampleRange.getStart();
        if (refStart == lastReferenceSampleStart && ps.numSamples == lastBlockNumSamples)
            return;
        lastReferenceSampleStart = refStart;
        lastBlockNumSamples = ps.numSamples;

        auto plan = activePlan.load(std::memory_order_acquire);
        if (!plan)
            return;

        if (plan->generation != seenPlanGeneration)
            syncWithNewPlan(*plan, ps);

        drainCommands(*plan);

        const bool isPlaying = ps.playHeadState.playHead.isPlaying();
        if (!isPlaying) {
            wasPlaying = false;
            return;
        }
        wasPlaying = true;

        if (ps.editBeatRange.isEmpty())
            return;

        const auto syncRange = ps.getSyncRange();
        const double blockMonoStart = syncRange.start.monotonicBeat.v.inBeats();
        const double blockMonoEnd = syncRange.end.monotonicBeat.v.inBeats();
        const double blockEditStart = ps.editBeatRange.getStart().inBeats();

        if (blockMonoEnd <= blockMonoStart + 1.0e-12)
            return;

        // Offline render initial trigger once warm-up pre-roll reaches renderLaunchSeconds.
        if (plan->hasRenderTrigger && !renderTriggered) {
            if (ps.editTimeRange.getEnd().inSeconds() > plan->renderLaunchSeconds + 1.0e-9) {
                renderTriggered = true;
                triggerOfflineRenderStart(*plan, blockEditStart, blockMonoStart, blockMonoEnd);
            } else {
                return;
            }
        }

        // Latch exact block start monotonic beat for any launch queued while transport was stopped.
        if (activeSceneIndex >= 0 && !sceneHasStartMono) {
            sceneStartEditBeat = blockEditStart;
            sceneStartMono = blockMonoStart;
            sceneHasStartMono = true;
        }
        for (auto& ts : trackStates) {
            if (ts.currentSlot >= 0 && !ts.hasStartMono) {
                ts.startEditBeat = blockEditStart;
                ts.startMono = blockMonoStart;
                ts.hasStartMono = true;
            }
        }

        // 1. Evaluate row-level Scene Follow Action first (switches all tracks simultaneously).
        bool sceneSwitchedThisBlock = false;
        if (sceneFollowArmed && activeSceneIndex >= 0 && activeSceneIndex < (int)plan->scenes.size() && sceneHasStartMono) {
            const auto& sceneSpec = plan->scenes[(size_t)activeSceneIndex];
            if (sceneSpec.hasFollow && !plan->scenes.empty()) {
                const double targetEditBeat = computeSceneTargetBeat(*plan, sceneSpec, sceneStartEditBeat);
                const double deltaBeats = std::max(minSceneFollowBeats, targetEditBeat - sceneStartEditBeat);
                const double targetMono = sceneStartMono + deltaBeats;
                if (targetMono < blockMonoEnd - monoBoundaryEps) {
                    const double launchMono = (targetMono <= blockMonoStart + monoBoundaryEps) ? blockMonoStart : targetMono;
                    const double nextEditBeat = blockEditStart + (targetMono - blockMonoStart);
                    executeSceneFollowTransition(*plan, sceneSpec, nextEditBeat, targetMono, launchMono);
                    sceneSwitchedThisBlock = true;
                }
            } else {
                sceneFollowArmed = false;
            }
        }

        if (sceneSwitchedThisBlock)
            return;

        // 2. Evaluate per-track column Cell Follow Actions independently.
        const size_t numTracks = std::min(trackStates.size(), plan->tracks.size());
        for (size_t tIdx = 0; tIdx < numTracks; ++tIdx) {
            auto& ts = trackStates[tIdx];
            const auto& col = plan->tracks[tIdx];
            if (!ts.followArmed || ts.currentSlot < 0 || ts.currentSlot >= (int)col.slots.size() || !ts.hasStartMono)
                continue;

            const auto& cellSpec = col.slots[(size_t)ts.currentSlot];
            if (!cellSpec.hasCell || !cellSpec.hasFollow) {
                ts.followArmed = false;
                continue;
            }

            const double targetEditBeat = computeCellTargetBeat(*plan, cellSpec, ts.startEditBeat);
            const double deltaBeats = std::max(minSceneFollowBeats, targetEditBeat - ts.startEditBeat);
            const double targetMono = ts.startMono + deltaBeats;
            if (targetMono < blockMonoEnd - monoBoundaryEps) {
                const double launchMono = (targetMono <= blockMonoStart + monoBoundaryEps) ? blockMonoStart : targetMono;
                const double nextEditBeat = blockEditStart + (targetMono - blockMonoStart);
                executeCellFollowTransition(*plan, col, ts, cellSpec, nextEditBeat, targetMono, launchMono);
            }
        }
    }

private:
    static double computeCellTargetBeat(const FollowPlan& plan, const CellFollowSpec& cell, double startEditBeat) noexcept {
        const double raw = startEditBeat + cell.cycleDurationBeats();
        return quantizeBeatInPlan(plan.meters, raw, cell.quantize);
    }

    static double computeSceneTargetBeat(const FollowPlan& plan, const SceneFollowSpec& scene, double startEditBeat) noexcept {
        const double raw = advanceBarsInPlan(plan.meters, startEditBeat, std::max(1, scene.bars));
        return quantizeBeatInPlan(plan.meters, raw, scene.quantize);
    }

    void syncWithNewPlan(const FollowPlan& plan, const te::ProcessState& ps) noexcept {
        seenPlanGeneration = plan.generation;

        // Reconcile track vector by trackId while preserving runtime state across live edits!
        std::array<TrackRuntimeState, 256> oldStates{};
        const size_t oldCount = std::min(trackStates.size(), oldStates.size());
        for (size_t i = 0; i < oldCount; ++i)
            oldStates[i] = trackStates[i];

        trackStates.resize(plan.tracks.size());
        for (size_t i = 0; i < plan.tracks.size(); ++i) {
            const auto id = plan.tracks[i].trackId;
            TrackRuntimeState preserved{};
            preserved.trackId = id;
            for (size_t j = 0; j < oldCount; ++j) {
                if (oldStates[j].trackId == id) {
                    preserved = oldStates[j];
                    break;
                }
            }
            trackStates[i] = preserved;
        }

        const bool playingNow = ps.playHeadState.playHead.isPlaying() && !ps.editBeatRange.isEmpty();
        const double blockMonoStart = playingNow ? ps.getSyncRange().start.monotonicBeat.v.inBeats() : 0.0;

        // Reconcile active scene follow state for live follow edits.
        if (activeSceneIndex >= (int)plan.scenes.size()) {
            activeSceneIndex = -1;
            sceneFollowArmed = false;
            publishedSceneIndex.store(-1, std::memory_order_release);
        } else if (activeSceneIndex >= 0) {
            const auto& sceneSpec = plan.scenes[(size_t)activeSceneIndex];
            if (!sceneSpec.hasFollow) {
                sceneFollowArmed = false;
            } else {
                if (playingNow && sceneHasStartMono) {
                    int guard = 0;
                    while (guard++ < 4096) {
                        const double targetEdit = computeSceneTargetBeat(plan, sceneSpec, sceneStartEditBeat);
                        const double step = std::max(minSceneFollowBeats, targetEdit - sceneStartEditBeat);
                        if (sceneStartMono + step > blockMonoStart + 1.0e-9)
                            break;
                        sceneStartEditBeat += step;
                        sceneStartMono += step;
                    }
                }
                sceneFollowArmed = true;
            }
        }

        // Reconcile per-track cell follow state for live follow edits.
        for (size_t i = 0; i < trackStates.size(); ++i) {
            auto& ts = trackStates[i];
            const auto& col = plan.tracks[i];
            if (ts.currentSlot < 0 || ts.currentSlot >= (int)col.slots.size() || !col.slots[(size_t)ts.currentSlot].hasCell) {
                ts.currentSlot = -1;
                ts.followArmed = false;
                continue;
            }
            const auto& cellSpec = col.slots[(size_t)ts.currentSlot];
            if (!cellSpec.hasFollow) {
                ts.followArmed = false;
            } else {
                if (playingNow && ts.hasStartMono) {
                    int guard = 0;
                    while (guard++ < 16384) {
                        const double targetEdit = computeCellTargetBeat(plan, cellSpec, ts.startEditBeat);
                        const double step = std::max(minSceneFollowBeats, targetEdit - ts.startEditBeat);
                        if (ts.startMono + step > blockMonoStart + 1.0e-9)
                            break;
                        ts.startEditBeat += step;
                        ts.startMono += step;
                    }
                }
                ts.followArmed = true;
            }
        }
    }

    void drainCommands(const FollowPlan& plan) noexcept {
        while (true) {
            const auto scope = commandFifo.read(1);
            if (scope.blockSize1 != 1)
                break;
            const auto cmd = commandBuffer[(size_t)scope.startIndex1];
            applyCommand(plan, cmd);
        }
    }

    void applyCommand(const FollowPlan& plan, const RuntimeCommand& cmd) noexcept {
        switch (cmd.kind) {
            case RuntimeCommandKind::Reset: {
                activeSceneIndex = -1;
                sceneFollowArmed = false;
                sceneHasStartMono = false;
                sceneStepCounter = 0;
                renderTriggered = false;
                for (auto& ts : trackStates) {
                    ts.currentSlot = -1;
                    ts.followArmed = false;
                    ts.hasStartMono = false;
                    ts.stepCounter = 0;
                }
                break;
            }
            case RuntimeCommandKind::Stop: {
                if (!cmd.hasTrackFilter) {
                    activeSceneIndex = -1;
                    sceneFollowArmed = false;
                    sceneHasStartMono = false;
                    for (auto& ts : trackStates) {
                        ts.currentSlot = -1;
                        ts.followArmed = false;
                        ts.hasStartMono = false;
                    }
                } else {
                    for (auto& ts : trackStates) {
                        if (ts.trackId == cmd.trackId) {
                            ts.currentSlot = -1;
                            ts.followArmed = false;
                            ts.hasStartMono = false;
                        }
                    }
                }
                break;
            }
            case RuntimeCommandKind::LaunchScene: {
                const int sIdx = cmd.sceneOrSlotIndex;
                if (sIdx < 0 || sIdx >= (int)plan.scenes.size())
                    break;
                activeSceneIndex = sIdx;
                sceneStepCounter = 0;
                sceneStartEditBeat = cmd.launchEditBeat;
                sceneStartMono = cmd.targetMono;
                sceneHasStartMono = cmd.hasTargetMono;
                sceneFollowArmed = plan.scenes[(size_t)sIdx].hasFollow;

                const bool stopEmpty = plan.scenes[(size_t)sIdx].stopEmpty;
                const size_t nTracks = std::min(trackStates.size(), plan.tracks.size());
                for (size_t i = 0; i < nTracks; ++i) {
                    auto& ts = trackStates[i];
                    const auto& col = plan.tracks[i];
                    if (sIdx < (int)col.slots.size() && col.slots[(size_t)sIdx].hasCell) {
                        ts.currentSlot = sIdx;
                        ts.stepCounter = 0;
                        ts.startEditBeat = cmd.launchEditBeat;
                        ts.startMono = cmd.targetMono;
                        ts.hasStartMono = cmd.hasTargetMono;
                        ts.followArmed = col.slots[(size_t)sIdx].hasFollow;
                    } else if (stopEmpty) {
                        ts.currentSlot = -1;
                        ts.followArmed = false;
                        ts.hasStartMono = false;
                    }
                }
                break;
            }
            case RuntimeCommandKind::LaunchCell: {
                const int slotIdx = cmd.sceneOrSlotIndex;
                const size_t nTracks = std::min(trackStates.size(), plan.tracks.size());
                for (size_t i = 0; i < nTracks; ++i) {
                    if (plan.tracks[i].trackId != cmd.trackId)
                        continue;
                    auto& ts = trackStates[i];
                    const auto& col = plan.tracks[i];
                    if (slotIdx >= 0 && slotIdx < (int)col.slots.size() && col.slots[(size_t)slotIdx].hasCell) {
                        ts.currentSlot = slotIdx;
                        ts.stepCounter = 0;
                        ts.startEditBeat = cmd.launchEditBeat;
                        ts.startMono = cmd.targetMono;
                        ts.hasStartMono = cmd.hasTargetMono;
                        ts.followArmed = col.slots[(size_t)slotIdx].hasFollow;
                    } else {
                        ts.currentSlot = -1;
                        ts.followArmed = false;
                        ts.hasStartMono = false;
                    }
                    break;
                }
                break;
            }
        }
    }

    void triggerOfflineRenderStart(const FollowPlan& plan, double blockEditStart, double blockMonoStart, double blockMonoEnd) noexcept {
        const double offsetFromBlockStart = std::max(0.0, plan.renderLaunchBeat - blockEditStart);
        const double exactMono = std::min(blockMonoEnd - monoBoundaryEps * 2.0, blockMonoStart + offsetFromBlockStart);
        const double launchMono = (exactMono <= blockMonoStart + monoBoundaryEps) ? blockMonoStart : exactMono;
        const te::MonotonicBeat monoPos{te::BeatPosition::fromBeats(launchMono)};

        sceneStepCounter = 0;
        for (auto& ts : trackStates)
            ts.stepCounter = 0;

        if (plan.renderSceneIndex >= 0 && plan.renderSceneIndex < (int)plan.scenes.size()) {
            const int sIdx = plan.renderSceneIndex;
            const bool singleTrackOnly = plan.renderOnlyTrackId.isValid();
            if (!singleTrackOnly) {
                activeSceneIndex = sIdx;
                publishedSceneIndex.store(sIdx, std::memory_order_release);
                sceneStartEditBeat = plan.renderLaunchBeat;
                sceneStartMono = exactMono;
                sceneHasStartMono = true;
                sceneFollowArmed = plan.scenes[(size_t)sIdx].hasFollow;
            }

            const size_t nTracks = std::min(trackStates.size(), plan.tracks.size());
            for (size_t i = 0; i < nTracks; ++i) {
                const auto& col = plan.tracks[i];
                if (singleTrackOnly && col.trackId != plan.renderOnlyTrackId)
                    continue;
                launchTrackSlot(col, trackStates[i], sIdx, !singleTrackOnly && plan.scenes[(size_t)sIdx].stopEmpty,
                    plan.renderLaunchBeat, exactMono, monoPos);
            }
            return;
        }

        // Individual active cells snapshot (e.g. export started while custom cell combination was active).
        for (const auto& entry : plan.renderTrackStarts) {
            const size_t nTracks = std::min(trackStates.size(), plan.tracks.size());
            for (size_t i = 0; i < nTracks; ++i) {
                if (plan.tracks[i].trackId == entry.trackId) {
                    launchTrackSlot(plan.tracks[i], trackStates[i], entry.slotIndex, true,
                        plan.renderLaunchBeat, exactMono, monoPos);
                    break;
                }
            }
        }
    }

    static void stopAllTrackHandles(const TrackColumnPlan& col, int exceptSlot, te::MonotonicBeat monoPos) noexcept {
        for (int s = 0; s < (int)col.slots.size(); ++s) {
            if (s != exceptSlot && col.slots[(size_t)s].handle)
                col.slots[(size_t)s].handle->stop(monoPos);
        }
    }

    static void launchTrackSlot(const TrackColumnPlan& col, TrackRuntimeState& ts, int slotIndex, bool stopIfEmpty,
                                double logicalEditBeat, double logicalMono, te::MonotonicBeat launchMonoPos) noexcept {
        if (slotIndex >= 0 && slotIndex < (int)col.slots.size() && col.slots[(size_t)slotIndex].hasCell) {
            stopAllTrackHandles(col, slotIndex, launchMonoPos);
            if (col.slots[(size_t)slotIndex].handle)
                col.slots[(size_t)slotIndex].handle->play(launchMonoPos);
            ts.currentSlot = slotIndex;
            ts.startEditBeat = logicalEditBeat;
            ts.startMono = logicalMono;
            ts.hasStartMono = true;
            ts.followArmed = col.slots[(size_t)slotIndex].hasFollow;
        } else if (stopIfEmpty) {
            stopAllTrackHandles(col, -1, launchMonoPos);
            ts.currentSlot = -1;
            ts.followArmed = false;
            ts.hasStartMono = false;
        }
    }

    void executeSceneFollowTransition(const FollowPlan& plan, const SceneFollowSpec& sceneSpec,
                                      double nextEditBeat, double exactMono, double launchMono) noexcept {
        const uint32_t step = sceneStepCounter++;
        constexpr uint32_t sceneStreamId = 0x53434E45u; // 'SCNE'
        const double uBranch = uniform01(hashFollowStream(plan.followSeed, sceneStreamId, step, 0x41425345u));
        const bool chooseA = (uBranch < sceneSpec.chanceA);
        const FollowActionKind action = chooseA ? sceneSpec.actionA : sceneSpec.actionB;
        const int jumpIdx = chooseA ? sceneSpec.jumpIndexA : sceneSpec.jumpIndexB;

        if (action == FollowActionKind::None) {
            sceneFollowArmed = false;
            return;
        }

        const te::MonotonicBeat monoPos{te::BeatPosition::fromBeats(launchMono)};
        const int numScenes = (int)plan.scenes.size();
        if (action == FollowActionKind::Stop || numScenes <= 0) {
            for (size_t i = 0; i < std::min(trackStates.size(), plan.tracks.size()); ++i)
                launchTrackSlot(plan.tracks[i], trackStates[i], -1, true, nextEditBeat, exactMono, monoPos);
            activeSceneIndex = -1;
            publishedSceneIndex.store(-1, std::memory_order_release);
            sceneFollowArmed = false;
            sceneHasStartMono = false;
            return;
        }

        int targetScene = -1;
        switch (action) {
            case FollowActionKind::Again:
                targetScene = activeSceneIndex;
                break;
            case FollowActionKind::First:
                targetScene = 0;
                break;
            case FollowActionKind::Last:
                targetScene = numScenes - 1;
                break;
            case FollowActionKind::Next:
                targetScene = (activeSceneIndex + 1) % numScenes;
                break;
            case FollowActionKind::Previous:
                targetScene = (activeSceneIndex - 1 + numScenes) % numScenes;
                break;
            case FollowActionKind::Any: {
                const double uPick = uniform01(hashFollowStream(plan.followSeed, sceneStreamId, step, 0x5049434Bu));
                targetScene = std::clamp(static_cast<int>(uPick * numScenes), 0, numScenes - 1);
                break;
            }
            case FollowActionKind::Other: {
                if (numScenes <= 1) {
                    targetScene = 0;
                } else {
                    const double uPick = uniform01(hashFollowStream(plan.followSeed, sceneStreamId, step, 0x5049434Bu));
                    const int pick = std::clamp(static_cast<int>(uPick * (numScenes - 1)), 0, numScenes - 2);
                    targetScene = (pick >= activeSceneIndex) ? (pick + 1) : pick;
                }
                break;
            }
            case FollowActionKind::Jump:
                targetScene = (jumpIdx >= 0 && jumpIdx < numScenes) ? jumpIdx : -1;
                break;
            default:
                break;
        }

        if (targetScene < 0 || targetScene >= numScenes) {
            for (size_t i = 0; i < std::min(trackStates.size(), plan.tracks.size()); ++i)
                launchTrackSlot(plan.tracks[i], trackStates[i], -1, true, nextEditBeat, exactMono, monoPos);
            activeSceneIndex = -1;
            publishedSceneIndex.store(-1, std::memory_order_release);
            sceneFollowArmed = false;
            sceneHasStartMono = false;
            return;
        }

        activeSceneIndex = targetScene;
        publishedSceneIndex.store(targetScene, std::memory_order_release);
        sceneStartEditBeat = nextEditBeat;
        sceneStartMono = exactMono;
        sceneHasStartMono = true;
        sceneFollowArmed = plan.scenes[(size_t)targetScene].hasFollow;

        const bool stopEmpty = plan.scenes[(size_t)targetScene].stopEmpty;
        for (size_t i = 0; i < std::min(trackStates.size(), plan.tracks.size()); ++i)
            launchTrackSlot(plan.tracks[i], trackStates[i], targetScene, stopEmpty, nextEditBeat, exactMono, monoPos);
    }

    void executeCellFollowTransition(const FollowPlan& plan, const TrackColumnPlan& col, TrackRuntimeState& ts,
                                     const CellFollowSpec& cellSpec, double nextEditBeat, double exactMono, double launchMono) noexcept {
        const uint32_t step = ts.stepCounter++;
        const double uBranch = uniform01(hashFollowStream(plan.followSeed, col.streamId, step, 0x43454C4Cu));
        const bool chooseA = (uBranch < cellSpec.chanceA);
        const FollowActionKind action = chooseA ? cellSpec.actionA : cellSpec.actionB;
        const int jumpIdx = chooseA ? cellSpec.jumpIndexA : cellSpec.jumpIndexB;

        if (action == FollowActionKind::None) {
            ts.followArmed = false;
            return;
        }

        const te::MonotonicBeat monoPos{te::BeatPosition::fromBeats(launchMono)};
        if (action == FollowActionKind::Stop) {
            launchTrackSlot(col, ts, -1, true, nextEditBeat, exactMono, monoPos);
            return;
        }

        const auto& pop = col.populatedSlots;
        const int P = (int)pop.size();
        const int cur = ts.currentSlot;

        int targetSlot = -1;
        switch (action) {
            case FollowActionKind::Again:
                targetSlot = cur;
                break;
            case FollowActionKind::First:
                targetSlot = (P > 0) ? pop.front() : -1;
                break;
            case FollowActionKind::Last:
                targetSlot = (P > 0) ? pop.back() : -1;
                break;
            case FollowActionKind::Next: {
                if (P > 0) {
                    targetSlot = pop.front(); // Wraps around from bottom of column to first populated cell in column.
                    for (int s : pop) {
                        if (s > cur) {
                            targetSlot = s;
                            break;
                        }
                    }
                }
                break;
            }
            case FollowActionKind::Previous: {
                if (P > 0) {
                    targetSlot = pop.back(); // Wraps around from top of column to last populated cell in column.
                    for (int k = P - 1; k >= 0; --k) {
                        if (pop[(size_t)k] < cur) {
                            targetSlot = pop[(size_t)k];
                            break;
                        }
                    }
                }
                break;
            }
            case FollowActionKind::Any: {
                if (P > 0) {
                    const double uPick = uniform01(hashFollowStream(plan.followSeed, col.streamId, step, 0x414E5931u));
                    const int idx = std::clamp(static_cast<int>(uPick * P), 0, P - 1);
                    targetSlot = pop[(size_t)idx];
                }
                break;
            }
            case FollowActionKind::Other: {
                if (P == 1) {
                    targetSlot = pop.front();
                } else if (P > 1) {
                    int selfPopIdx = -1;
                    for (int k = 0; k < P; ++k) {
                        if (pop[(size_t)k] == cur) {
                            selfPopIdx = k;
                            break;
                        }
                    }
                    const int choices = (selfPopIdx >= 0) ? (P - 1) : P;
                    const double uPick = uniform01(hashFollowStream(plan.followSeed, col.streamId, step, 0x4F544852u));
                    int pick = std::clamp(static_cast<int>(uPick * choices), 0, choices - 1);
                    if (selfPopIdx >= 0 && pick >= selfPopIdx)
                        ++pick;
                    targetSlot = pop[(size_t)pick];
                }
                break;
            }
            case FollowActionKind::Jump: {
                if (jumpIdx >= 0 && jumpIdx < (int)col.slots.size() && col.slots[(size_t)jumpIdx].hasCell)
                    targetSlot = jumpIdx;
                else
                    targetSlot = -1;
                break;
            }
            default:
                break;
        }

        launchTrackSlot(col, ts, targetSlot, true, nextEditBeat, exactMono, monoPos);
    }

    std::atomic<std::shared_ptr<const FollowPlan>> activePlan;
    std::array<std::shared_ptr<const FollowPlan>, 16> retiredPlans{};
    size_t retiredCursor = 0;

    AbstractFifo commandFifo{64};
    std::array<RuntimeCommand, 64> commandBuffer{};

    std::atomic<int> publishedSceneIndex{-1};
    uint64_t seenPlanGeneration = 0;
    int64_t lastReferenceSampleStart = std::numeric_limits<int64_t>::min();
    int lastBlockNumSamples = -1;
    bool wasPlaying = false;
    bool renderTriggered = false;

    int activeSceneIndex = -1;
    bool sceneFollowArmed = false;
    bool sceneHasStartMono = false;
    double sceneStartEditBeat = 0.0;
    double sceneStartMono = 0.0;
    uint32_t sceneStepCounter = 0;

    std::vector<TrackRuntimeState> trackStates;
};

struct RegistryEntry {
    const te::Edit* edit = nullptr;
    std::shared_ptr<FollowActionCoordinator> coordinator;
};

std::mutex gRegistryMutex;
std::vector<RegistryEntry> gRegistry;
std::atomic<uint64_t> gPlanGenerationCounter{1};

std::shared_ptr<FollowActionCoordinator> findCoordinator(const te::Edit& edit) {
    const std::scoped_lock lock(gRegistryMutex);
    for (const auto& entry : gRegistry)
        if (entry.edit == &edit)
            return entry.coordinator;
    return {};
}

int parseJumpTarget(te::Edit& edit, const var& p, const Identifier& indexKey, const Identifier& sceneIdKey, int fallback) {
    const bool hasIndex = p.hasProperty(indexKey) && !p[indexKey].isVoid();
    const bool hasScene = p.hasProperty(sceneIdKey) && !p[sceneIdKey].isVoid();
    require(!(hasIndex && hasScene), "Specify either " + indexKey.toString() + " or " + sceneIdKey.toString() + ", not both");
    if (hasScene) {
        const int idx = findSceneIndexById(edit, stringField(p, sceneIdKey));
        require(idx >= 0, "Jump target scene not found");
        return idx;
    }
    if (hasIndex) {
        const int maxIdx = std::max(0, edit.getSceneList().getNumScenes() - 1);
        return integerField(p, indexKey, 0, std::max(63, maxIdx));
    }
    return fallback;
}

} // namespace

FollowActionKind parseFollowAction(const String& text) {
    const auto s = text.trim().toLowerCase();
    if (s == "none") return FollowActionKind::None;
    if (s == "stop") return FollowActionKind::Stop;
    if (s == "again") return FollowActionKind::Again;
    if (s == "previous") return FollowActionKind::Previous;
    if (s == "next") return FollowActionKind::Next;
    if (s == "first") return FollowActionKind::First;
    if (s == "last") return FollowActionKind::Last;
    if (s == "any") return FollowActionKind::Any;
    if (s == "other") return FollowActionKind::Other;
    if (s == "jump") return FollowActionKind::Jump;
    throw std::runtime_error("Invalid follow action: " + text.toStdString());
}

String followActionName(FollowActionKind kind) {
    switch (kind) {
        case FollowActionKind::None: return "none";
        case FollowActionKind::Stop: return "stop";
        case FollowActionKind::Again: return "again";
        case FollowActionKind::Previous: return "previous";
        case FollowActionKind::Next: return "next";
        case FollowActionKind::First: return "first";
        case FollowActionKind::Last: return "last";
        case FollowActionKind::Any: return "any";
        case FollowActionKind::Other: return "other";
        case FollowActionKind::Jump: return "jump";
    }
    return "none";
}

FollowQuantizeKind parseFollowQuantize(const String& text) {
    const auto s = text.trim().toLowerCase();
    if (s == "none" || s == "immediate") return FollowQuantizeKind::None;
    if (s == "bar") return FollowQuantizeKind::Bar;
    if (s == "beat") return FollowQuantizeKind::Beat;
    if (s == "half") return FollowQuantizeKind::Half;
    throw std::runtime_error("Follow quantize must be none, bar, beat or half");
}

String followQuantizeName(FollowQuantizeKind kind) {
    switch (kind) {
        case FollowQuantizeKind::None: return "none";
        case FollowQuantizeKind::Bar: return "bar";
        case FollowQuantizeKind::Beat: return "beat";
        case FollowQuantizeKind::Half: return "half";
    }
    return "none";
}

uint32_t projectFollowSeed(const te::Edit& edit) noexcept {
    if (!edit.state.hasProperty(followSeedProp))
        return 0u;
    const int64_t raw = static_cast<int64>(edit.state[followSeedProp]);
    return static_cast<uint32_t>(std::clamp<int64_t>(raw, 0, 4294967295LL));
}

void setProjectFollowSeed(te::Edit& edit, uint32_t seed, UndoManager* um) {
    edit.state.setProperty(followSeedProp, static_cast<int64>(seed), um);
}

uint32_t nextRandomSeed(uint32_t previousSeed) noexcept {
    std::random_device rd;
    uint32_t candidate = (static_cast<uint32_t>(rd()) ^ mix32(static_cast<uint32_t>(Time::getHighResolutionTicks()))) & 0x7fffffffu;
    if (candidate == 0u || candidate == previousSeed)
        candidate = ((previousSeed + 0x9e3779b9u) & 0x7fffffffu);
    if (candidate == 0u)
        candidate = 1u;
    return candidate;
}

uint32_t midiClipSeed(const te::MidiClip& clip) noexcept {
    if (!clip.state.hasProperty(clipSeedProp))
        return 0u;
    const int64_t raw = static_cast<int64>(clip.state[clipSeedProp]);
    return static_cast<uint32_t>(std::clamp<int64_t>(raw, 0, 4294967295LL));
}

void setMidiClipSeed(te::MidiClip& clip, uint32_t seed, UndoManager* um) {
    clip.state.setProperty(clipSeedProp, static_cast<int64>(seed), um);
}

var describeCellFollow(const te::Clip& clip) {
    const double clipBeats = std::clamp(clipLength(clip), minSceneFollowBeats, maxSceneFollowBeats);
    FollowActionKind actionA = FollowActionKind::None;
    FollowActionKind actionB = FollowActionKind::None;
    double chanceA = 1.0;
    bool linked = true;
    double followBeats = clipBeats;
    int loops = 1;
    int jumpIndexA = 0;
    int jumpIndexB = 0;
    FollowQuantizeKind quantize = FollowQuantizeKind::None;

    const auto f = clip.state.getChildWithName(followTreeType);
    if (f.isValid()) {
        if (f.hasProperty("actionA")) actionA = parseFollowAction(f["actionA"].toString());
        if (f.hasProperty("actionB")) actionB = parseFollowAction(f["actionB"].toString());
        if (f.hasProperty("chanceA")) chanceA = std::clamp(static_cast<double>(f["chanceA"]), 0.0, 1.0);
        if (f.hasProperty("linked")) linked = static_cast<bool>(f["linked"]);
        if (f.hasProperty("followBeats"))
            followBeats = std::clamp(static_cast<double>(f["followBeats"]), minSceneFollowBeats, maxSceneFollowBeats);
        if (f.hasProperty("loops")) loops = std::clamp(static_cast<int>(f["loops"]), 1, maxFollowLoops);
        if (f.hasProperty("jumpIndexA")) jumpIndexA = std::max(0, static_cast<int>(f["jumpIndexA"]));
        if (f.hasProperty("jumpIndexB")) jumpIndexB = std::max(0, static_cast<int>(f["jumpIndexB"]));
        if (f.hasProperty("quantize")) quantize = parseFollowQuantize(f["quantize"].toString());
    }

    const double effectiveFollowBeats = linked ? clipBeats : followBeats;
    const bool enabled = (actionA != FollowActionKind::None || actionB != FollowActionKind::None);
    return object({
        {"enabled", enabled},
        {"actionA", followActionName(actionA)},
        {"actionB", followActionName(actionB)},
        {"chanceA", chanceA},
        {"chanceB", 1.0 - chanceA},
        {"linked", linked},
        {"followBeats", effectiveFollowBeats},
        {"loops", loops},
        {"jumpIndexA", jumpIndexA},
        {"jumpIndexB", jumpIndexB},
        {"quantize", followQuantizeName(quantize)}
    });
}

var describeSceneFollow(const ValueTree& sceneState) {
    FollowActionKind actionA = FollowActionKind::None;
    FollowActionKind actionB = FollowActionKind::None;
    double chanceA = 1.0;
    int bars = 1;
    int jumpIndexA = 0;
    int jumpIndexB = 0;
    FollowQuantizeKind quantize = FollowQuantizeKind::None;

    const auto f = sceneState.getChildWithName(followTreeType);
    if (f.isValid()) {
        if (f.hasProperty("actionA")) actionA = parseFollowAction(f["actionA"].toString());
        if (f.hasProperty("actionB")) actionB = parseFollowAction(f["actionB"].toString());
        if (f.hasProperty("chanceA")) chanceA = std::clamp(static_cast<double>(f["chanceA"]), 0.0, 1.0);
        if (f.hasProperty("bars")) bars = std::clamp(static_cast<int>(f["bars"]), 1, maxFollowBars);
        if (f.hasProperty("jumpIndexA")) jumpIndexA = std::max(0, static_cast<int>(f["jumpIndexA"]));
        if (f.hasProperty("jumpIndexB")) jumpIndexB = std::max(0, static_cast<int>(f["jumpIndexB"]));
        if (f.hasProperty("quantize")) quantize = parseFollowQuantize(f["quantize"].toString());
    }

    const bool enabled = (actionA != FollowActionKind::None || actionB != FollowActionKind::None);
    return object({
        {"enabled", enabled},
        {"actionA", followActionName(actionA)},
        {"actionB", followActionName(actionB)},
        {"chanceA", chanceA},
        {"chanceB", 1.0 - chanceA},
        {"bars", bars},
        {"jumpIndexA", jumpIndexA},
        {"jumpIndexB", jumpIndexB},
        {"quantize", followQuantizeName(quantize)}
    });
}

void stripFollowActionState(ValueTree& clipState) {
    auto f = clipState.getChildWithName(followTreeType);
    if (f.isValid())
        clipState.removeChild(f, nullptr);
}

bool shouldRenderSceneSlots(const te::Edit& edit) noexcept {
    return edit.state.getChildWithName(sceneRenderType).isValid();
}

void registerFollowEdit(te::Edit& edit) {
    const std::scoped_lock lock(gRegistryMutex);
    for (auto& entry : gRegistry) {
        if (entry.edit == &edit)
            return;
    }
    gRegistry.push_back({&edit, std::make_shared<FollowActionCoordinator>()});
}

void unregisterFollowEdit(te::Edit& edit) {
    const std::scoped_lock lock(gRegistryMutex);
    gRegistry.erase(std::remove_if(gRegistry.begin(), gRegistry.end(),
        [&edit](const RegistryEntry& e) { return e.edit == &edit; }), gRegistry.end());
}

void publishFollowActionPlan(te::Edit& edit) {
    auto coordinator = findCoordinator(edit);
    if (!coordinator) {
        registerFollowEdit(edit);
        coordinator = findCoordinator(edit);
        if (!coordinator)
            return;
    }

    auto plan = std::make_shared<FollowPlan>();
    plan->generation = gPlanGenerationCounter.fetch_add(1, std::memory_order_relaxed);
    plan->followSeed = projectFollowSeed(edit);
    plan->meters = readMeterPoints(edit.tempoSequence);

    const auto scenes = edit.getSceneList().getScenes();
    plan->scenes.reserve((size_t)scenes.size());
    for (auto* scene : scenes)
        plan->scenes.push_back(readSceneFollowSpec(*scene));

    const auto audioTracks = te::getAudioTracks(edit);
    for (auto* track : audioTracks) {
        if (isMixerTrack(*track))
            continue;
        TrackColumnPlan col;
        col.trackId = track->itemID;
        col.streamId = static_cast<uint32_t>(track->itemID.getRawID());
        col.slots.resize((size_t)scenes.size());
        const auto slots = track->getClipSlotList().getClipSlots();
        const int limit = std::min(scenes.size(), slots.size());
        for (int i = 0; i < limit; ++i) {
            if (auto* clip = slots[i]->getClip(); clip && clip->state.hasProperty(sceneLoopProp)) {
                col.slots[(size_t)i] = readCellFollowSpec(*clip);
                col.populatedSlots.push_back(i);
            }
        }
        plan->tracks.push_back(std::move(col));
    }

    const auto renderTree = edit.state.getChildWithName(sceneRenderType);
    if (renderTree.isValid()) {
        plan->hasRenderTrigger = true;
        plan->renderLaunchBeat = std::max(0.0, static_cast<double>(renderTree.getProperty("launchBeat", 0.0)));
        plan->renderLaunchSeconds = beatTime(edit, plan->renderLaunchBeat).inSeconds();
        plan->renderSceneIndex = static_cast<int>(renderTree.getProperty("sceneIndex", -1));
        if (renderTree.hasProperty("onlyTrackId")) {
            const auto onlyIdStr = renderTree["onlyTrackId"].toString();
            for (auto* track : audioTracks) {
                if (track->itemID.toString() == onlyIdStr) {
                    plan->renderOnlyTrackId = track->itemID;
                    break;
                }
            }
        }
        for (const auto& child : renderTree) {
            if (!child.hasType(sceneRenderTrackType))
                continue;
            const auto tidStr = child["trackId"].toString();
            const int slotIdx = static_cast<int>(child.getProperty("slotIndex", -1));
            for (auto* track : audioTracks) {
                if (track->itemID.toString() == tidStr) {
                    plan->renderTrackStarts.push_back({track->itemID, slotIdx});
                    break;
                }
            }
        }
    }

    coordinator->publishPlan(std::move(plan));
}

void notifyFollowSceneLaunched(te::Edit& edit, int sceneIndex, double launchEditBeat, std::optional<te::MonotonicBeat> targetMono) {
    if (auto coordinator = findCoordinator(edit)) {
        RuntimeCommand cmd;
        cmd.kind = RuntimeCommandKind::LaunchScene;
        cmd.sceneOrSlotIndex = sceneIndex;
        cmd.launchEditBeat = launchEditBeat;
        cmd.hasTargetMono = targetMono.has_value();
        cmd.targetMono = targetMono ? targetMono->v.inBeats() : 0.0;
        coordinator->pushCommand(cmd);
    }
}

void notifyFollowCellLaunched(te::Edit& edit, te::EditItemID trackId, int slotIndex, double launchEditBeat, std::optional<te::MonotonicBeat> targetMono) {
    if (auto coordinator = findCoordinator(edit)) {
        RuntimeCommand cmd;
        cmd.kind = RuntimeCommandKind::LaunchCell;
        cmd.sceneOrSlotIndex = slotIndex;
        cmd.trackId = trackId;
        cmd.hasTrackFilter = true;
        cmd.launchEditBeat = launchEditBeat;
        cmd.hasTargetMono = targetMono.has_value();
        cmd.targetMono = targetMono ? targetMono->v.inBeats() : 0.0;
        coordinator->pushCommand(cmd);
    }
}

void notifyFollowStopped(te::Edit& edit, std::optional<te::EditItemID> onlyTrackId, std::optional<te::MonotonicBeat> targetMono) {
    if (auto coordinator = findCoordinator(edit)) {
        RuntimeCommand cmd;
        cmd.kind = RuntimeCommandKind::Stop;
        cmd.hasTrackFilter = onlyTrackId.has_value();
        if (onlyTrackId)
            cmd.trackId = *onlyTrackId;
        cmd.hasTargetMono = targetMono.has_value();
        cmd.targetMono = targetMono ? targetMono->v.inBeats() : 0.0;
        coordinator->pushCommand(cmd);
    }
}

void resetFollowRuntime(te::Edit& edit) {
    if (auto coordinator = findCoordinator(edit)) {
        RuntimeCommand cmd;
        cmd.kind = RuntimeCommandKind::Reset;
        coordinator->pushCommand(cmd);
    }
}

String activeFollowSceneId(const te::Edit& edit) {
    if (auto coordinator = findCoordinator(edit))
        return coordinator->currentActiveSceneId(edit);
    return {};
}

bool hasActiveScenePlayback(const te::Edit& edit, const te::AudioTrack* onlyTrack) noexcept {
    if (!onlyTrack) {
        if (auto coordinator = findCoordinator(edit))
            if (coordinator->currentActiveSceneIndex() >= 0)
                return true;
    }
    const int numScenes = const_cast<te::Edit&>(edit).getSceneList().getNumScenes();
    if (numScenes <= 0)
        return false;
    for (auto* track : te::getAudioTracks(const_cast<te::Edit&>(edit))) {
        if (onlyTrack && track != onlyTrack)
            continue;
        if (isMixerTrack(*track))
            continue;
        const auto slots = track->getClipSlotList().getClipSlots();
        const int limit = std::min<int>(numScenes, slots.size());
        for (int i = 0; i < limit; ++i) {
            if (auto* clip = slots[i]->getClip(); clip && clip->state.hasProperty(sceneLoopProp)) {
                auto handle = clip->getLaunchHandle();
                if (handle->getPlayingStatus() == te::LaunchHandle::PlayState::playing
                    || handle->getQueuedStatus() == te::LaunchHandle::QueueState::playQueued)
                    return true;
            }
        }
    }
    return false;
}

double defaultSceneRenderEndBeat(const te::Edit& edit, double startBeat, const String& explicitSceneId, const te::AudioTrack* onlyTrack) {
    const auto scenes = const_cast<te::Edit&>(edit).getSceneList().getScenes();
    int sIdx = -1;
    if (explicitSceneId.isNotEmpty()) {
        sIdx = findSceneIndexById(edit, explicitSceneId);
        require(sIdx >= 0, "Scene not found");
    } else if (auto coordinator = findCoordinator(edit)) {
        sIdx = coordinator->currentActiveSceneIndex();
    }

    double maxBeats = 0.0;
    if (sIdx >= 0 && sIdx < scenes.size()) {
        const auto sceneSpec = readSceneFollowSpec(*scenes[sIdx]);
        if (sceneSpec.hasFollow)
            maxBeats = std::max(maxBeats, offsetBars(edit, startBeat, sceneSpec.bars) - startBeat);
    }
    for (auto* track : te::getAudioTracks(const_cast<te::Edit&>(edit))) {
        if (onlyTrack && track != onlyTrack)
            continue;
        if (isMixerTrack(*track))
            continue;
        const auto slots = track->getClipSlotList().getClipSlots();
        if (sIdx >= 0 && sIdx < slots.size()) {
            if (auto* clip = slots[sIdx]->getClip(); clip && clip->state.hasProperty(sceneLoopProp))
                maxBeats = std::max(maxBeats, clipLength(*clip));
        } else if (sIdx < 0) {
            for (int i = 0; i < std::min<int>(scenes.size(), slots.size()); ++i) {
                if (auto* clip = slots[i]->getClip(); clip && clip->state.hasProperty(sceneLoopProp)) {
                    auto h = clip->getLaunchHandle();
                    if (h->getPlayingStatus() == te::LaunchHandle::PlayState::playing
                        || h->getQueuedStatus() == te::LaunchHandle::QueueState::playQueued)
                        maxBeats = std::max(maxBeats, clipLength(*clip));
                }
            }
        }
    }
    if (maxBeats <= timelineEpsilon)
        maxBeats = std::max(4.0, offsetBars(edit, startBeat, 1) - startBeat);
    return startBeat + maxBeats;
}

ValueTree buildSceneRenderState(const te::Edit& edit, double startBeat, const String& explicitSceneId, const String& explicitTrackId) {
    const auto scenes = const_cast<te::Edit&>(edit).getSceneList().getScenes();
    if (explicitSceneId.isNotEmpty()) {
        const int sIdx = findSceneIndexById(edit, explicitSceneId);
        require(sIdx >= 0, "Scene not found");
        int playable = 0;
        for (auto* track : te::getAudioTracks(const_cast<te::Edit&>(edit))) {
            if (isMixerTrack(*track))
                continue;
            if (explicitTrackId.isNotEmpty() && track->itemID.toString() != explicitTrackId)
                continue;
            const auto slots = track->getClipSlotList().getClipSlots();
            if (sIdx < slots.size())
                if (auto* clip = slots[sIdx]->getClip(); clip && clip->state.hasProperty(sceneLoopProp))
                    ++playable;
        }
        require(playable > 0 || (explicitTrackId.isEmpty() && static_cast<bool>(scenes[sIdx]->state[stopEmptyProp])),
            "Scene has no clips to render");
        ValueTree node(sceneRenderType);
        node.setProperty("launchBeat", startBeat, nullptr);
        node.setProperty("sceneIndex", sIdx, nullptr);
        if (explicitTrackId.isNotEmpty())
            node.setProperty("onlyTrackId", explicitTrackId, nullptr);
        return node;
    }

    if (scenes.isEmpty())
        return {};

    // Check if any scene or cell is currently playing / play-queued in the live session.
    int activeSceneIdx = -1;
    if (auto coordinator = findCoordinator(edit))
        activeSceneIdx = coordinator->currentActiveSceneIndex();

    std::vector<std::pair<String, int>> activeCells;
    for (auto* track : te::getAudioTracks(const_cast<te::Edit&>(edit))) {
        if (isMixerTrack(*track))
            continue;
        if (explicitTrackId.isNotEmpty() && track->itemID.toString() != explicitTrackId)
            continue;
        const auto slots = track->getClipSlotList().getClipSlots();
        const int limit = std::min<int>(scenes.size(), slots.size());
        for (int i = 0; i < limit; ++i) {
            if (auto* clip = slots[i]->getClip(); clip && clip->state.hasProperty(sceneLoopProp)) {
                auto handle = clip->getLaunchHandle();
                const auto queued = handle->getQueuedStatus();
                const bool playing = handle->getPlayingStatus() == te::LaunchHandle::PlayState::playing
                    && queued != te::LaunchHandle::QueueState::stopQueued;
                if (playing || queued == te::LaunchHandle::QueueState::playQueued) {
                    activeCells.emplace_back(track->itemID.toString(), i);
                    break;
                }
            }
        }
    }

    if (activeSceneIdx < 0 && activeCells.empty())
        return {};

    ValueTree node(sceneRenderType);
    node.setProperty("launchBeat", startBeat, nullptr);
    if (activeSceneIdx >= 0 && explicitTrackId.isEmpty()) {
        node.setProperty("sceneIndex", activeSceneIdx, nullptr);
    } else {
        node.setProperty("sceneIndex", -1, nullptr);
        for (const auto& [tid, slotIdx] : activeCells) {
            ValueTree child(sceneRenderTrackType);
            child.setProperty("trackId", tid, nullptr);
            child.setProperty("slotIndex", slotIdx, nullptr);
            node.appendChild(child, nullptr);
        }
    }
    return node;
}

void writeSceneRenderMetadata(const File& snapshotFile, const ValueTree& sceneRender) {
    if (!sceneRender.isValid())
        return;
    auto xml = XmlDocument::parse(snapshotFile);
    require(xml != nullptr, "Could not parse render snapshot for scene metadata");
    while (auto* existing = xml->getChildByName(sceneRenderType.toString()))
        xml->removeChildElement(existing, true);
    auto renderXml = sceneRender.createXml();
    require(renderXml != nullptr, "Could not serialise scene render metadata");
    xml->addChildElement(renderXml.release());
    require(xml->writeTo(snapshotFile), "Could not write scene render snapshot");
}

void prepareFollowLauncherBlock(te::Edit& edit, te::ProcessState& ps, Range<int64_t> referenceSampleRange, bool forRendering) {
    if (auto coordinator = findCoordinator(edit))
        coordinator->prepareBlock(ps, referenceSampleRange, forRendering);
}

var executeFollowSet(Session& session, const var& p) {
    auto& edit = *session.edit;
    require(!edit.getTransport().isRecording(), "Stop input recording before changing follow actions");
    auto& scene = requireSceneById(edit, stringField(p, "sceneId"));
    auto* um = &edit.getUndoManager();

    const bool cellMode = p.hasProperty("trackId") && !p["trackId"].isVoid();
    if (cellMode) {
        require(!p.hasProperty("bars") || p["bars"].isVoid(), "Cell follow actions use followBeats/loops, not bars");
        auto* targetTrack = session.track(stringField(p, "trackId"));
        require(!isMixerTrack(*targetTrack), "Choose an audio or instrument track for cell follow actions");
        requireEditableClips(*targetTrack);

        const auto slots = targetTrack->getClipSlotList().getClipSlots();
        require(scene.getIndex() < slots.size(), "Scene cell is unavailable");
        auto* clip = slots[scene.getIndex()]->getClip();
        require(clip != nullptr && clip->state.hasProperty(sceneLoopProp), "Add a clip to this scene cell before setting follow actions");

        if (p.hasProperty("enabled") && !p["enabled"].isVoid() && !boolField(p, "enabled")) {
            auto existing = clip->state.getChildWithName(followTreeType);
            if (existing.isValid())
                clip->state.removeChild(existing, um);
            publishFollowActionPlan(edit);
            return describeCellFollow(*clip);
        }

        const auto current = describeCellFollow(*clip);
        String actionAStr = current["actionA"].toString();
        if (p.hasProperty("actionA") && !p["actionA"].isVoid())
            actionAStr = followActionName(parseFollowAction(stringField(p, "actionA")));
        else if (p.hasProperty("action") && !p["action"].isVoid())
            actionAStr = followActionName(parseFollowAction(stringField(p, "action")));

        String actionBStr = current["actionB"].toString();
        if (p.hasProperty("actionB") && !p["actionB"].isVoid())
            actionBStr = followActionName(parseFollowAction(stringField(p, "actionB")));

        double chanceA = static_cast<double>(current["chanceA"]);
        if (p.hasProperty("chanceA") && !p["chanceA"].isVoid())
            chanceA = numberField(p, "chanceA", 0.0, 1.0);

        bool linked = static_cast<bool>(current["linked"]);
        if (p.hasProperty("linked") && !p["linked"].isVoid())
            linked = boolField(p, "linked");

        double followBeats = static_cast<double>(current["followBeats"]);
        if (p.hasProperty("followBeats") && !p["followBeats"].isVoid()) {
            followBeats = numberField(p, "followBeats", minSceneFollowBeats, maxSceneFollowBeats);
            if (!p.hasProperty("linked") || p["linked"].isVoid())
                linked = false;
        }

        int loops = static_cast<int>(current["loops"]);
        if (p.hasProperty("loops") && !p["loops"].isVoid())
            loops = integerField(p, "loops", 1, maxFollowLoops);

        int jumpIndexA = static_cast<int>(current["jumpIndexA"]);
        if (p.hasProperty("jumpIndex") || p.hasProperty("jumpSceneId"))
            jumpIndexA = parseJumpTarget(edit, p, "jumpIndex", "jumpSceneId", jumpIndexA);
        if (p.hasProperty("jumpIndexA") || p.hasProperty("jumpSceneIdA"))
            jumpIndexA = parseJumpTarget(edit, p, "jumpIndexA", "jumpSceneIdA", jumpIndexA);

        int jumpIndexB = static_cast<int>(current["jumpIndexB"]);
        if (p.hasProperty("jumpIndexB") || p.hasProperty("jumpSceneIdB"))
            jumpIndexB = parseJumpTarget(edit, p, "jumpIndexB", "jumpSceneIdB", jumpIndexB);

        String quantizeStr = current["quantize"].toString();
        if (p.hasProperty("quantize") && !p["quantize"].isVoid())
            quantizeStr = followQuantizeName(parseFollowQuantize(stringField(p, "quantize")));

        if (p.hasProperty("enabled") && !p["enabled"].isVoid() && boolField(p, "enabled")) {
            require(parseFollowAction(actionAStr) != FollowActionKind::None
                || parseFollowAction(actionBStr) != FollowActionKind::None,
                "Choose a non-none actionA or actionB when enabling follow actions");
        }

        auto followTree = clip->state.getChildWithName(followTreeType);
        if (!followTree.isValid()) {
            followTree = ValueTree(followTreeType);
            clip->state.appendChild(followTree, um);
        }
        followTree.setProperty("actionA", actionAStr, um);
        followTree.setProperty("actionB", actionBStr, um);
        followTree.setProperty("chanceA", chanceA, um);
        followTree.setProperty("linked", linked, um);
        followTree.setProperty("followBeats", followBeats, um);
        followTree.setProperty("loops", loops, um);
        followTree.setProperty("jumpIndexA", jumpIndexA, um);
        followTree.setProperty("jumpIndexB", jumpIndexB, um);
        followTree.setProperty("quantize", quantizeStr, um);

        publishFollowActionPlan(edit);
        return describeCellFollow(*clip);
    }

    // Scene-row follow action mode.
    require(!p.hasProperty("followBeats") || p["followBeats"].isVoid(), "Scene follow actions use bars, not followBeats");
    require(!p.hasProperty("loops") || p["loops"].isVoid(), "Scene follow actions use bars, not loops");
    require(!p.hasProperty("linked") || p["linked"].isVoid(), "Scene follow actions use bars, not linked");

    if (p.hasProperty("enabled") && !p["enabled"].isVoid() && !boolField(p, "enabled")) {
        auto existing = scene.state.getChildWithName(followTreeType);
        if (existing.isValid())
            scene.state.removeChild(existing, um);
        publishFollowActionPlan(edit);
        return describeSceneFollow(scene.state);
    }

    const auto current = describeSceneFollow(scene.state);
    String actionAStr = current["actionA"].toString();
    if (p.hasProperty("actionA") && !p["actionA"].isVoid()) {
        require(!p.hasProperty("action") || p["action"].isVoid(), "Specify either action or actionA, not both");
        actionAStr = followActionName(parseFollowAction(stringField(p, "actionA")));
    } else if (p.hasProperty("action") && !p["action"].isVoid()) {
        actionAStr = followActionName(parseFollowAction(stringField(p, "action")));
    }

    String actionBStr = current["actionB"].toString();
    if (p.hasProperty("actionB") && !p["actionB"].isVoid())
        actionBStr = followActionName(parseFollowAction(stringField(p, "actionB")));

    double chanceA = static_cast<double>(current["chanceA"]);
    if (p.hasProperty("chanceA") && !p["chanceA"].isVoid())
        chanceA = numberField(p, "chanceA", 0.0, 1.0);

    int bars = static_cast<int>(current["bars"]);
    if (p.hasProperty("bars") && !p["bars"].isVoid())
        bars = integerField(p, "bars", 1, maxFollowBars);

    int jumpIndexA = static_cast<int>(current["jumpIndexA"]);
    if (p.hasProperty("jumpIndex") || p.hasProperty("jumpSceneId"))
        jumpIndexA = parseJumpTarget(edit, p, "jumpIndex", "jumpSceneId", jumpIndexA);
    if (p.hasProperty("jumpIndexA") || p.hasProperty("jumpSceneIdA"))
        jumpIndexA = parseJumpTarget(edit, p, "jumpIndexA", "jumpSceneIdA", jumpIndexA);

    int jumpIndexB = static_cast<int>(current["jumpIndexB"]);
    if (p.hasProperty("jumpIndexB") || p.hasProperty("jumpSceneIdB"))
        jumpIndexB = parseJumpTarget(edit, p, "jumpIndexB", "jumpSceneIdB", jumpIndexB);

    String quantizeStr = current["quantize"].toString();
    if (p.hasProperty("quantize") && !p["quantize"].isVoid())
        quantizeStr = followQuantizeName(parseFollowQuantize(stringField(p, "quantize")));

    if (p.hasProperty("enabled") && !p["enabled"].isVoid() && boolField(p, "enabled")) {
        require(parseFollowAction(actionAStr) != FollowActionKind::None
            || parseFollowAction(actionBStr) != FollowActionKind::None,
            "Choose a non-none actionA or actionB when enabling follow actions");
    }

    auto followTree = scene.state.getChildWithName(followTreeType);
    if (!followTree.isValid()) {
        followTree = ValueTree(followTreeType);
        scene.state.appendChild(followTree, um);
    }
    followTree.setProperty("actionA", actionAStr, um);
    followTree.setProperty("actionB", actionBStr, um);
    followTree.setProperty("chanceA", chanceA, um);
    followTree.setProperty("bars", bars, um);
    followTree.setProperty("jumpIndexA", jumpIndexA, um);
    followTree.setProperty("jumpIndexB", jumpIndexB, um);
    followTree.setProperty("quantize", quantizeStr, um);

    publishFollowActionPlan(edit);
    return describeSceneFollow(scene.state);
}

var executeFollowSeed(Session& session, const var& p) {
    auto& edit = *session.edit;
    require(!edit.getTransport().isRecording(), "Stop input recording before changing the follow seed");

    const bool hasSeed = p.hasProperty("seed") && !p["seed"].isVoid();
    const bool reroll = (p.hasProperty("reroll") && !p["reroll"].isVoid()) ? boolField(p, "reroll") : !hasSeed;
    require(!(hasSeed && reroll && p.hasProperty("reroll") && !p["reroll"].isVoid()),
        "Specify either an explicit seed or reroll=true, not both");

    const uint32_t previous = projectFollowSeed(edit);
    const uint32_t next = hasSeed ? uint32Field(p, "seed") : nextRandomSeed(previous);
    setProjectFollowSeed(edit, next, &edit.getUndoManager());
    publishFollowActionPlan(edit);
    return object({{"seed", static_cast<int64>(next)}});
}

var executeMidiNoteChanceSet(Session& session, const var& p) {
    auto& edit = *session.edit;
    require(!edit.getTransport().isRecording(), "Stop input recording before editing MIDI note probability");

    const auto id = stringField(p, "clipId");
    auto* cell = session.sceneClip(id);
    if (cell && !cell->state.hasProperty(patternProperty))
        require(!edit.getTransport().isPlaying(), "Stop playback before editing a scene cell");
    auto* c = cell ? cell : session.clip(id);
    if (auto* owner = dynamic_cast<te::AudioTrack*>(c->getTrack()))
        requireEditableClips(*owner);

    auto* mc = dynamic_cast<te::MidiClip*>(c);
    require(mc != nullptr, "MIDI clip required");
    require(!mc->state.getChildWithName("AFM_PLAYER").isValid(), "请先转为 MIDI，再编辑演奏员音符");
    require(!mc->state.getChildWithName(harmonyPartType).isValid(), "Detach the harmony part before editing its notes");
    require(!mc->state.hasProperty(drumPatternProperty), "Detach the drum pattern before editing its MIDI notes");

    const bool hasChance = p.hasProperty("chance") && !p["chance"].isVoid();
    const bool hasVelRange = p.hasProperty("velocityRange") && !p["velocityRange"].isVoid();
    const bool hasSeed = p.hasProperty("seed") && !p["seed"].isVoid();
    const bool hasReroll = p.hasProperty("reroll") && !p["reroll"].isVoid();
    const bool reroll = hasReroll ? boolField(p, "reroll") : false;
    require(!(hasSeed && reroll), "Specify either seed or reroll=true, not both");
    require(hasChance || hasVelRange || hasSeed || reroll,
        "Provide chance, velocityRange, seed, or reroll");

    const double newChance = hasChance ? numberField(p, "chance", 0.0, 1.0) : 1.0;
    const int newVelRange = hasVelRange ? integerField(p, "velocityRange", -127, 127) : 0;
    const uint32_t explicitSeed = hasSeed ? uint32Field(p, "seed") : 0u;

    // Collect visible notes in exact visibleNotes() order so noteIndices align 1:1 with get_clip_notes.
    const double offset = mc->getOffsetInBeats().inBeats();
    const double length = clipLength(*mc);
    std::vector<te::MidiNote*> visible;
    for (auto* n : mc->getSequence().getNotes()) {
        const double onset = n->getStartBeat().inBeats() - offset;
        const double start = std::max(0.0, onset);
        const double end = std::min(length, onset + n->getLengthBeats().inBeats());
        if (end > start + 1.0e-9)
            visible.push_back(n);
    }

    std::vector<size_t> targets;
    if (p.hasProperty("noteIndices") && !p["noteIndices"].isVoid()) {
        const auto* arr = p["noteIndices"].getArray();
        require(arr != nullptr && !arr->isEmpty(), "noteIndices must be a non-empty array of integers");
        std::set<int> seen;
        for (const auto& item : *arr) {
            require(!item.isBool() && (item.isInt() || item.isInt64() || item.isDouble()),
                "noteIndices must contain integers");
            const double d = static_cast<double>(item);
            require(std::isfinite(d) && d == std::floor(d), "noteIndices must contain integers");
            const int idx = static_cast<int>(d);
            require(idx >= 0 && (size_t)idx < visible.size(), "noteIndices index out of range");
            require(seen.insert(idx).second, "Duplicate note index in noteIndices");
            targets.push_back((size_t)idx);
        }
    } else if (hasChance || hasVelRange) {
        targets.resize(visible.size());
        for (size_t i = 0; i < visible.size(); ++i)
            targets[i] = i;
    }

    auto* um = &edit.getUndoManager();
    int changedNotes = 0;
    if (hasChance || hasVelRange) {
        for (const size_t idx : targets) {
            auto* note = visible[idx];
            if (hasChance) {
                if (std::abs(newChance - 1.0) <= 1.0e-9)
                    note->state.removeProperty(chanceProp, um);
                else
                    note->state.setProperty(chanceProp, newChance, um);
            }
            if (hasVelRange) {
                if (newVelRange == 0)
                    note->state.removeProperty(velocityRangeProp, um);
                else
                    note->state.setProperty(velocityRangeProp, newVelRange, um);
            }
            ++changedNotes;
        }
    }

    uint32_t currentSeed = midiClipSeed(*mc);
    if (hasSeed || reroll) {
        currentSeed = hasSeed ? explicitSeed : nextRandomSeed(currentSeed);
        setMidiClipSeed(*mc, currentSeed, um);
    }

    if (mc->state.hasProperty(patternProperty)) syncPatternClipEdits(*mc);
    mc->changed();
    edit.restartPlayback();

    return object({
        {"clipId", mc->itemID.toString()},
        {"seed", static_cast<int64>(currentSeed)},
        {"changedNotes", changedNotes},
        {"noteCount", static_cast<int>(visible.size())}
    });
}

} // namespace afm
