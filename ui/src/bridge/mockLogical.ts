// Mock Logical Editor. Uses the reference evaluator in lib/logical.ts so the dialog can be designed offline.
import type { Clip, Session } from "./types";
import { effectiveScale, SCALES } from "../lib/midiTools";
import { FACTORY_PRESETS, ruleProblems, runRule, type LogicalContext, type LogicalPreset, type LogicalRule, type LogicalTarget } from "../lib/logical";

type Handler = (p: any) => any;
const uid = () => Math.random().toString(36).slice(2, 10);

export function mockLogicalHandlers(state: () => Session, barAt: (beat: number, s: Session) => { start: number; meterBeat: number }) {
  const user: LogicalPreset[] = [];
  const findClip = (id: string): Clip => {
    for (const t of state().tracks) for (const c of t.clips) if (c.id === id) return c;
    throw new Error("Clip not found");
  };
  const context = (clip: Clip): LogicalContext => {
    const sc = effectiveScale(state(), clip);
    const steps = SCALES[sc.mode]?.[1] ?? [];
    return {
      clipStartBeat: clip.startBeat, clipLengthBeats: clip.lengthBeats,
      barAt: (beat) => barAt(beat, state()),
      scalePitchClasses: sc.mode === "off" ? null : steps.map((d) => (d + sc.root) % 12),
    };
  };
  const resolve = (p: any): LogicalRule => {
    if (p.presetName !== undefined) {
      if (p.conditions !== undefined || p.actions !== undefined) throw new Error("presetName cannot be combined with conditions or actions");
      const preset = [...FACTORY_PRESETS, ...user].find((x) => x.name === p.presetName);
      if (!preset) throw new Error("Logical preset not found");
      return { mode: p.mode ?? preset.mode, conditions: preset.conditions, actions: preset.actions };
    }
    if (!["select", "transform", "delete", "copy"].includes(p.mode)) throw new Error("mode must be select, transform, delete or copy");
    const rule: LogicalRule = { mode: p.mode, conditions: p.conditions ?? [], actions: p.actions ?? [] };
    if ((rule.mode === "select" || rule.mode === "delete") && rule.actions.length) throw new Error(`Actions are not allowed in ${rule.mode} mode`);
    const problem = ruleProblems(rule)[0];
    if (problem) throw new Error(problem.where === "rule" ? (rule.actions.length ? problem.text : "Transform and copy modes need at least one action")
      : `${problem.where === "condition" ? "Condition" : "Action"} ${problem.index}: ${problem.text}`);
    return rule;
  };
  const run = (p: any, commit: boolean) => {
    const targets = p.targets as LogicalTarget[] | undefined;
    if (!Array.isArray(targets) || !targets.length) throw new Error("targets must list at least one clip");
    const rule = resolve(p);
    let matchedCount = 0, clamped = 0, changed = false;
    const plans = targets.map((t) => {
      const clip = findClip(t.clipId);
      if (clip.type !== "midi") throw new Error("Logical editing needs MIDI clips");
      if (clip.harmonyPart || clip.drumPatternId || clip.player) throw new Error("Unlink this clip before editing its notes");
      const notes = clip.notes ?? [];
      const r = runRule(notes, rule, context(clip), p.seed ?? 0, t.noteIndices);
      matchedCount += r.matched.length; clamped += r.clamped;
      return { clip, r };
    });
    const clips = plans.map(({ clip, r }) => {
      if (commit && rule.mode !== "select" && r.matched.length) {
        clip.notes = r.notes.map((n) => n.noteId ? n : { ...n, noteId: uid() });
        changed = true;
      }
      return { clipId: clip.id, matched: r.matched, ...(p.preview ? { notes: r.notes } : {}) };
    });
    return { changed, clips, matchedCount, clamped };
  };
  const checkName = (name: unknown) => {
    const n = String(name ?? "").trim();
    if (!n || n.length > 60 || /[\r\n\t]/.test(n)) throw new Error("Preset name must be 1 to 60 characters on one line");
    return n;
  };

  const read: Record<string, Handler> = {
    "logical.presets": () => ({ factory: structuredClone(FACTORY_PRESETS), user: structuredClone(user) }),
    // Preview and select never change the project.
    "midi.logical:readonly": (p) => run(p, false),
  };
  const write: Record<string, Handler> = {
    "midi.logical": (p) => run(p, true),
    "logical.preset_save": (p) => {
      const name = checkName(p.name);
      if (FACTORY_PRESETS.some((x) => x.name === name)) throw new Error("Factory presets cannot be overwritten");
      const rule = resolve({ ...p.preset, targets: undefined });
      const preset: LogicalPreset = { name, ...rule, ...(p.preset?.description ? { description: String(p.preset.description) } : {}) };
      const at = user.findIndex((x) => x.name === name);
      if (at >= 0) user[at] = preset; else { if (user.length >= 200) throw new Error("Too many user presets (maximum 200)"); user.push(preset); }
      return structuredClone(preset);
    },
    "logical.preset_delete": (p) => {
      if (FACTORY_PRESETS.some((x) => x.name === p.name)) throw new Error("Factory presets cannot be deleted");
      const at = user.findIndex((x) => x.name === p.name);
      if (at < 0) throw new Error("Logical preset not found");
      user.splice(at, 1);
      return { removed: p.name };
    },
  };
  /** midi.logical is read-only for previews and select mode. */
  const readOnly = (method: string, p: any) => method === "midi.logical" && (p?.preview || p?.mode === "select" || (p?.presetName && !p?.mode && [...FACTORY_PRESETS, ...user].find((x) => x.name === p.presetName)?.mode === "select"));
  return { read, write, readOnly };
}
