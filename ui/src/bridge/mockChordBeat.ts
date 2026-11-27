import { barAt } from "../lib/music";
import type {
  Clip, HarmonyChord, Session, SongAnalysisJob, SongAnalysisRequest, SongAnalysisResult, SongApplyRequest,
  SongChordCandidate, SongChordPickRequest, TempoPoint, TimeSignatureChange,
} from "./types";

const progression = [0, 7, 9, 5];
const notes = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];
const epsilon = 1e-8;

interface Context {
  session: () => Session;
  beatAt: (seconds: number) => number;
  timeAt: (beat: number) => number;
  bpmAt: (seconds: number) => number;
  setTempos: (points: TempoPoint[]) => void;
  setSignatures: (points: TimeSignatureChange[]) => void;
  id: () => string;
}

export function mockChordBeat(context: Context) {
  const { session, beatAt, timeAt, bpmAt, setTempos, setSignatures, id } = context;
  const jobs = new Map<string, { result: SongAnalysisResult; ready: number; cancelled: boolean; project: string }>();
  const findSource = (request: SongAnalysisRequest): Clip => {
    if (Boolean(request.clipId) === Boolean(request.trackId)) throw new Error("Choose an audio clip or track");
    const tracks = session().tracks;
    const clips = request.clipId ? tracks.flatMap(track => track.clips).filter(clip => clip.id === request.clipId)
      : tracks.find(track => track.id === request.trackId)?.clips.filter(clip => clip.type === "audio") ?? [];
    if (clips.length !== 1 || clips[0].type !== "audio") throw new Error("Choose one audio clip");
    return clips[0];
  };
  const sourceTiming = (clip: Clip) => {
    const start = clip.startSeconds ?? timeAt(clip.startBeat);
    const offset = start - timeAt(clip.startBeat - clip.offsetBeats);
    const duration = clip.lengthSeconds ?? timeAt(clip.startBeat + clip.lengthBeats) - start;
    return { start, offset, duration };
  };
  const bounds = (start: number, end: number, minimum: number, maximum: number) => {
    if (!Number.isFinite(start) || !Number.isFinite(end) || start < minimum || end > maximum || end <= start)
      throw new Error("Range must have positive duration inside the source");
  };
  const get = (jobId: string) => {
    const job = jobs.get(jobId);
    if (!job || job.project !== (session().projectPath ?? "") || job.cancelled || job.ready > performance.now())
      throw new Error("Song analysis has no completed result");
    return job.result;
  };
  const read = {
    "analysis.song": (params: SongAnalysisRequest) => {
      const clip = findSource(params);
      const { start, duration, offset } = sourceTiming(clip);
      const range = params.range ?? { start: offset, end: offset + duration };
      bounds(range.start, range.end, offset, offset + duration);
      const beatModel = params.beatModel ?? "beat-this-small0";
      if (beatModel !== "smart-tempo" && beatModel !== "beat-this-small0") throw new Error("Unknown song beat model");
      const chordModel = params.chordModel ?? "chordino";
      if (chordModel !== "chordino" && chordModel !== "spectral-chroma") throw new Error("Unknown song chord model");
      const firstBeat = beatAt(start + range.start - offset);
      const rawBeats: number[] = [];
      for (let t = range.start; t < range.end; t += [0.50, 0.52, 0.55, 0.48][Math.floor(rawBeats.length / 4) % 4])
        rawBeats.push(t);
      const secondsToBeat = (t: number) => {
        const upper = rawBeats.findIndex(pulse => pulse > t);
        const left = upper > 0 ? upper - 1 : Math.max(0, rawBeats.length - 2);
        return firstBeat + left + (t - rawBeats[left]) / (rawBeats[left + 1] - rawBeats[left] || .5);
      };
      const downbeats = rawBeats.filter((_, i) => i % 4 === 0);
      const chords = downbeats.map((t, i) => {
        const root = progression[i % progression.length], end = downbeats[i + 1] ?? range.end;
        const quality = root === 9 ? "minor" : "major";
        return {
          start: t, end, startBeat: secondsToBeat(t), endBeat: secondsToBeat(end), root, quality, confidence: .81,
          alternatives: [{ root, quality: root === 9 ? "minor7" : "major7", confidence: .10 },
            { root: (root + 9) % 12, quality: "minor", confidence: .06 },
            { root, quality: "sus4", confidence: .03 }],
        };
      });
      const result: SongAnalysisResult = {
        ok: true, clipId: clip.id, range, elapsedSeconds: .25, audioSeconds: range.end - range.start,
        beats: rawBeats.map((t, i) => ({ t, beat: firstBeat + i, confidence: .92 })), downbeats,
        meter: { num: 4, den: 4, confidence: .94 },
        tempo: {
          bpm: rawBeats.length > 1 ? 60 * (rawBeats.length - 1) / (rawBeats.at(-1)! - rawBeats[0]) : 0,
          stable: false, curve: rawBeats.map((t, i) => ({ t, bpm: 60 / (rawBeats[i + 1] - t || t - rawBeats[i - 1] || .5) })),
        },
        key: { root: 0, scale: "major", confidence: .83 }, chords,
        models: { beat: beatModel, chord: chordModel },
      };
      const jobId = id();
      jobs.set(jobId, { result, cancelled: false, ready: performance.now() + 250, project: session().projectPath ?? "" });
      if (jobs.size > 10) jobs.delete(jobs.keys().next().value!);
      return { jobId };
    },
    "analysis.cancel": ({ jobId }: { jobId: string }) => {
      const job = jobs.get(jobId);
      if (!job || job.cancelled || job.ready <= performance.now()) throw new Error("No running analysis for this job");
      job.cancelled = true;
      return true;
    },
    "analysis.chord_pick": ({ jobId, index, alternative }: SongChordPickRequest) => {
      const chord = get(jobId).chords[index];
      const choice = chord?.alternatives[alternative];
      if (!choice) throw new Error("Chord candidate is out of range");
      const { root, quality, bass, confidence } = chord;
      chord.alternatives[alternative] = { root, quality, bass, confidence };
      Object.assign(chord, { bass: null }, choice);
      return structuredClone(chord);
    },
  };
  const write = {
    "analysis.song_apply": ({ jobId, tempo = "none", chords = false, key = false, snap = "none", range }: SongApplyRequest) => {
      const result = get(jobId);
      if ((session().playing || session().recording) || !["none", "constant", "curve"].includes(tempo)
        || !["none", "beat", "bar"].includes(snap) || (!chords && !key && tempo === "none"))
        throw new Error("Stop playback and select the song data to apply");
      const clip = findSource({ clipId: result.clipId });
      const source = sourceTiming(clip);
      let origin = source.start - source.offset;
      const { start, end } = range ?? result.range;
      bounds(start, end, result.range.start, result.range.end);
      if (tempo === "constant") {
        if (result.tempo.bpm === 0) throw new Error("No reliable tempo");
        setTempos([{ beat: 0, seconds: 0, bpm: result.tempo.bpm, transition: "step" }]);
        const downbeat = result.downbeats[0];
        const here = beatAt(origin + downbeat), bar = barAt(here, session());
        origin = timeAt(here > bar.start + epsilon ? bar.end : bar.start) - downbeat;
      } else if (tempo === "curve") {
        const pulse = result.beats.filter(beat => beat.t >= start - epsilon && beat.t <= end + epsilon);
        if (pulse.length < 2) throw new Error("A tempo curve requires at least two beats");
        const first = beatAt(origin + pulse[0].t), last = first + pulse.length - 1;
        const before = session().tempoMap ?? [];
        const step = (beat: number, bpm: number): TempoPoint => ({ beat, bpm, seconds: 0, transition: "step" });
        const prefix = before.filter(point => point.beat < first - epsilon);
        const tail = prefix.at(-1);
        if (tail?.transition === "linear") prefix[prefix.length - 1] = { ...tail, endBpm: bpmAt(origin + pulse[0].t) };
        const endBpm = bpmAt(origin + pulse.at(-1)!.t);
        setTempos([...prefix, ...pulse.slice(0, -1).map((point, i) =>
          step(first + i, 60 / (pulse[i + 1].t - point.t))),
        step(last, endBpm), ...before.filter(point => point.beat > last + epsilon)]);
        const phase = pulse.findIndex(point => result.downbeats.includes(point.t));
        if (phase >= 0) {
          const anchor = first + phase;
          setSignatures([...(session().timeSignatureMap ?? []).filter(point => point.beat < anchor - epsilon || point.beat > last),
            { beat: anchor, bar: 1, numerator: result.meter.num, denominator: result.meter.den }]);
        }
      }
      if (tempo !== "none") {
        const startBeat = beatAt(origin + source.offset);
        clip.offsetBeats = startBeat - beatAt(origin);
        clip.startBeat = startBeat;
        clip.lengthBeats = beatAt(origin + source.offset + source.duration) - startBeat;
      }
      const from = beatAt(origin + start), to = beatAt(origin + end);
      const harmony = session().harmony ??= { chords: [], keys: [] };
      if (chords) {
        const snapPoints = snap === "beat" ? result.beats.map(row => row.t) : snap === "bar" ? result.downbeats : [];
        const target = (value: number) => beatAt(origin + (value <= start ? start : value >= end ? end
          : Math.max(start, Math.min(end, snapPoints.reduce((best, point) =>
            Math.abs(point - value) < Math.abs(best - value) ? point : best, snapPoints[0] ?? value)))));
        const retained = harmony.chords.flatMap(chord => {
          if (chord.endBeat <= from || chord.startBeat >= to) return [chord];
          const parts: HarmonyChord[] = [];
          if (chord.startBeat < from) parts.push({ ...chord, endBeat: from });
          if (chord.endBeat > to) parts.push({ ...chord, id: parts.length ? id() : chord.id, startBeat: to });
          return parts;
        });
        const details = ({ root, quality, bass }: SongChordCandidate) => {
          const minor = quality.startsWith("minor"), name = minor ? "m" : "";
          return { root, quality, bass: bass ?? null, inversion: 0, symbol: notes[root] + name,
            pitchClasses: [root, (root + (minor ? 3 : 4)) % 12, (root + 7) % 12] };
        };
        const inserted = result.chords.filter(row => row.end > start && row.start < end).map(row => ({
          ...details(row), id: id(), startBeat: target(row.start), endBeat: target(row.end),
        })).filter(row => row.endBeat > row.startBeat + epsilon);
        harmony.chords = [...retained, ...inserted].sort((a, b) => a.startBeat - b.startBeat);
      }
      if (key && result.key) {
        const { root, scale } = result.key;
        const intervals = scale === "minor" ? [0, 2, 3, 5, 7, 8, 10] : [0, 2, 4, 5, 7, 9, 11];
        const restore = harmony.keys.filter(item => item.beat < to - epsilon).at(-1);
        harmony.keys = harmony.keys.filter(item => item.beat < from || item.beat >= to - epsilon);
        harmony.keys.push({ beat: from, root, scale, pitchClasses: intervals.map(step => (step + root) % 12) });
        if (!harmony.keys.some(item => Math.abs(item.beat - to) < epsilon))
          harmony.keys.push({ ...(restore ?? { root: 0, scale: "off", pitchClasses: [] }), beat: to });
        harmony.keys.sort((a, b) => a.beat - b.beat);
      }
      return { jobId, clipId: clip.id, tempo, chords, key };
    },
  };
  return {
    read, write,
    job(jobId: string): SongAnalysisJob | undefined {
      const job = jobs.get(jobId);
      if (!job) return;
      const running = !job.cancelled && job.ready > performance.now();
      return { jobId, kind: "analysis", running, method: "analysis.song", clipId: job.result.clipId,
        progress: running ? Math.max(0, 1 - (job.ready - performance.now()) / 250) : 1,
        result: running ? null : job.cancelled ? { ok: false, cancelled: true, error: "Analysis cancelled" } : structuredClone(job.result) };
    },
  };
}
