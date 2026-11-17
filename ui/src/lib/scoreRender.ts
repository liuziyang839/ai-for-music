// Draws a notation Score (lib/notation.ts) with VexFlow into an SVG element, wrapping bars into
// systems to the available width, and returns a layout map for hit testing, input and the playhead.
import {
  Accidental, Beam, Dot, Formatter, Renderer, Stave, StaveConnector, StaveNote, StaveTie, Tuplet, Voice, VoiceMode,
} from "vexflow/bravura";
import type { Score, ScoreEvent, ScoreMeasure } from "./notation";

export type ScoreColors = { ink: string; dim: string; accent: string; ghost: string };
export type HitKey = { y: number; pitch: number; ids: string[] };
export type Hit = { x: number; left: number; right: number; top: number; bottom: number; keys: HitKey[]; staff: number; measure: number };
export type StaffBox = { y: number; top: number; spacing: number; clef: "treble" | "bass" };
export type MeasureBox = {
  index: number; row: number; x0: number; x1: number; noteStartX: number; noteEndX: number; top: number; bottom: number;
  startTick: number; durationTicks: number; staves: StaffBox[]; anchors: { tick: number; x: number }[];
};
export type ScoreLayout = { hits: Hit[]; measures: MeasureBox[]; width: number; height: number };

const KEY_SPECS: Record<number, string> = { 0: "C", 1: "G", 2: "D", 3: "A", 4: "E", 5: "B", 6: "F#", 7: "C#", [-1]: "F", [-2]: "Bb", [-3]: "Eb", [-4]: "Ab", [-5]: "Db", [-6]: "Gb", [-7]: "Cb" };
const ACC: Record<number, string> = { [-2]: "bb", [-1]: "b", 0: "n", 1: "#", 2: "##" };
const MARGIN = 14, TOP = 26, STAFF_GAP = 96, ROW_GAP = 40;

type Built = { notes: StaveNote[]; voices: Voice[]; beams: Beam[]; tuplets: Tuplet[]; byVoice: Map<number, StaveNote[]> };

function restKey(clef: string, voice: number, multi: boolean) {
  if (!multi) return clef === "bass" ? "d/3" : "b/4";
  return clef === "bass" ? (voice === 1 ? "f/3" : "a/2") : (voice === 1 ? "d/5" : "g/4");
}

/** VexFlow notes, voices, beams and tuplets for one staff of one measure. */
function build(measure: ScoreMeasure, clef: "treble" | "bass", selected: Set<string>, colors: ScoreColors): Built {
  const multi = measure.voices.filter((v) => v.events.some((e) => e.kind === "chord")).length > 1;
  const byVoice = new Map<number, StaveNote[]>();
  const voices: Voice[] = [];
  const beams: Beam[] = [];
  const tuplets: Tuplet[] = [];
  const all: StaveNote[] = [];
  for (const v of measure.voices) {
    if (!multi && v.number > 1 && v.events.every((e) => e.kind === "rest")) continue;
    const notes = v.events.map((ev) => note(ev, clef, v.number, multi, v.stem, selected, colors));
    byVoice.set(v.number, notes);
    all.push(...notes);
    const voice = new Voice({ numBeats: measure.meter.numerator, beatValue: measure.meter.denominator }).setMode(VoiceMode.SOFT);
    voice.addTickables(notes);
    voices.push(voice);
    // Tuplets, grouped by the model's group number.
    const groups = new Map<number, StaveNote[]>();
    v.events.forEach((ev, i) => { if (ev.tuplet) groups.set(ev.tuplet.group, [...(groups.get(ev.tuplet.group) ?? []), notes[i]]); });
    for (const g of groups.values()) tuplets.push(new Tuplet(g, { numNotes: 3, notesOccupied: 2, bracketed: true, ratioed: false }));
  }
  for (const b of measure.beams) {
    const notes = byVoice.get(b.voice);
    if (!notes) continue;
    const group = b.eventIndices.map((i) => notes[i]).filter(Boolean);
    if (group.length < 2 || group.every((n) => n.isRest())) continue;
    try { beams.push(new Beam(group, !multi)); } catch { /* unbeamable mix (e.g. quarter in group): leave flags */ }
  }
  return { notes: all, voices, beams, tuplets, byVoice };
}

function note(ev: ScoreEvent, clef: string, voice: number, multi: boolean, stem: "up" | "down", selected: Set<string>, colors: ScoreColors) {
  const d = ev.durations[0] ?? { value: "q", dots: 0 };
  const rest = ev.kind === "rest";
  const sorted = [...ev.notes].sort((a, b) => a.pitch - b.pitch);
  const sn = new StaveNote({
    clef,
    keys: rest ? [restKey(clef, voice, multi)] : sorted.map((n) => `${n.step.toLowerCase()}/${n.octave}`),
    duration: (ev.measureRest ? "w" : d.value) + (rest ? "r" : ""),
    dots: ev.measureRest ? 0 : d.dots,
    alignCenter: !!ev.measureRest,
    ...(multi ? { stemDirection: stem === "up" ? 1 : -1 } : { autoStem: !rest }),
  });
  if (!ev.measureRest) for (let i = 0; i < d.dots; i++) Dot.buildAndAttach([sn], { all: true });
  if (rest) sn.setStyle({ fillStyle: colors.dim, strokeStyle: colors.dim });
  sorted.forEach((n, i) => {
    if (n.accidental !== undefined) sn.addModifier(new Accidental(ACC[n.accidental]), i);
    if (n.sourceIds.some((id) => selected.has(id))) sn.setKeyStyle(i, { fillStyle: colors.accent, strokeStyle: colors.accent });
  });
  if (!rest && sorted.length && sorted.every((n) => n.sourceIds.some((id) => selected.has(id)))) {
    sn.setStemStyle({ fillStyle: colors.accent, strokeStyle: colors.accent });
    sn.setFlagStyle({ fillStyle: colors.accent, strokeStyle: colors.accent });
  }
  (sn as unknown as { __event: ScoreEvent }).__event = { ...ev, notes: sorted };
  return sn;
}

/** Width a measure needs (without clef/key/time header). */
function measureWidth(score: Score, m: number) {
  const voices: Voice[] = [];
  const formatter = new Formatter();
  for (const staff of score.staves) {
    const b = build(staff.measures[m], staff.clef, new Set(), { ink: "#000", dim: "#000", accent: "#000", ghost: "#000" });
    if (b.voices.length) formatter.joinVoices(b.voices);
    voices.push(...b.voices);
  }
  const min = voices.length ? formatter.preCalculateMinTotalWidth(voices) : 30;
  return Math.max(70, min * 1.45 + 28);
}

function headerWidth(clef: string, keySpec: string, time?: string) {
  const s = new Stave(0, 0, 400).addClef(clef).addKeySignature(keySpec);
  if (time) s.addTimeSignature(time);
  return s.getNoteStartX() - s.getX() + 6;
}

/** Render into `host` (its content is replaced). `width` is in CSS px at zoom 1. */
export function renderScore(host: HTMLElement, score: Score, opts: { width: number; zoom: number; selected: Set<string>; colors: ScoreColors; showBarNumbers?: boolean }): ScoreLayout {
  host.innerHTML = "";
  const { zoom, selected, colors } = opts;
  const width = Math.max(260, opts.width / zoom);
  const keySpec = KEY_SPECS[score.fifths] ?? "C";
  const count = score.staves[0]?.measures.length ?? 0;
  const timeOf = (m: number) => `${score.staves[0].measures[m].meter.numerator}/${score.staves[0].measures[m].meter.denominator}`;
  const showTime = (m: number) => m === 0 || timeOf(m) !== timeOf(m - 1);
  const firstClef = score.staves[0]?.clef ?? "treble";

  // Bars into rows.
  const widths = Array.from({ length: count }, (_, m) => measureWidth(score, m));
  const rows: { start: number; end: number; widths: number[] }[] = [];
  const usable = width - MARGIN * 2 - (score.staves.length > 1 ? 14 : 0);
  for (let m = 0; m < count;) {
    const row: number[] = [];
    let used = 0;
    const start = m;
    while (m < count) {
      const head = row.length === 0 ? headerWidth(firstClef, keySpec, showTime(m) ? timeOf(m) : undefined) : showTime(m) ? 30 : 0;
      const w = widths[m] + head;
      if (row.length && used + w > usable) break;
      row.push(w);
      used += w;
      m++;
    }
    const fill = used / usable;
    const last = m >= count;
    const stretch = last && fill < .65 ? 0 : (usable - used) / row.length;
    rows.push({ start, end: m, widths: row.map((w) => w + Math.max(0, stretch)) });
  }

  const staffCount = score.staves.length;
  const rowHeight = staffCount * STAFF_GAP + ROW_GAP;
  const height = TOP + rows.length * rowHeight + 10;
  const renderer = new Renderer(host as HTMLDivElement, Renderer.Backends.SVG);
  renderer.resize(width * zoom, height * zoom);
  const ctx = renderer.getContext();
  ctx.scale(zoom, zoom);
  ctx.setFillStyle(colors.ink);
  ctx.setStrokeStyle(colors.ink);

  const layout: ScoreLayout = { hits: [], measures: [], width: width * zoom, height: height * zoom };
  const drawnNotes = new Map<string, StaveNote[]>(); // `${staff}:${voice}:${measure}` → notes
  const rowOf = new Map<number, number>();
  const left = MARGIN + (staffCount > 1 ? 14 : 0);

  rows.forEach((row, r) => {
    let x = left;
    const yRow = TOP + r * rowHeight;
    let firstStaves: Stave[] = [];

    for (let m = row.start; m < row.end; m++) {
      rowOf.set(m, r);
      const w = row.widths[m - row.start];
      const staves = score.staves.map((staff, s) => {
        const st = new Stave(x, yRow + s * STAFF_GAP, w);
        if (m === row.start) st.addClef(staff.clef).addKeySignature(keySpec);
        if (showTime(m)) st.addTimeSignature(timeOf(m));
        if (s === 0 && opts.showBarNumbers !== false && m === row.start) st.setMeasure(score.staves[0].measures[m].index + 1);
        if (m === count - 1) st.setEndBarType(3 /* END */);
        st.setStyle({ strokeStyle: colors.dim, fillStyle: colors.ink });
        return st;
      });
      const startX = Math.max(...staves.map((st) => st.getNoteStartX()));
      for (const st of staves) st.setNoteStartX(startX);
      const built = score.staves.map((staff) => build(staff.measures[m], staff.clef, selected, colors));
      const formatter = new Formatter();
      const voices = built.flatMap((b) => b.voices);
      for (const b of built) if (b.voices.length) formatter.joinVoices(b.voices);
      const noteEnd = staves[0].getNoteEndX();
      if (voices.length) formatter.format(voices, Math.max(20, noteEnd - startX - 12));
      for (const st of staves) st.setContext(ctx).draw();
      built.forEach((b, s) => {
        for (const v of b.voices) v.draw(ctx, staves[s]);
        for (const beam of b.beams) beam.setContext(ctx).draw();
        for (const t of b.tuplets) t.setContext(ctx).draw();
        for (const [num, notes] of b.byVoice) drawnNotes.set(`${s}:${num}:${m}`, notes);
      });
      if (staffCount > 1) new StaveConnector(staves[0], staves[staves.length - 1]).setType(m === count - 1 ? "boldDoubleRight" : "singleRight").setContext(ctx).draw();
      if (m === row.start) firstStaves = staves;


      // Layout map: anchors (tick → x) for input and the playhead, hits for selection.
      const measure = score.staves[0].measures[m];
      const anchors = new Map<number, number>([[0, startX], [measure.durationTicks, noteEnd]]);
      built.forEach((b, s) => {
        for (const sn of b.notes) {
          const ev = (sn as unknown as { __event: ScoreEvent }).__event;
          const ax = sn.getAbsoluteX();
          if (!ev.measureRest && !anchors.has(ev.startTick)) anchors.set(ev.startTick, ax);
          if (ev.kind !== "chord") continue;
          const bb = sn.getBoundingBox();
          const ys = sn.getYs();
          layout.hits.push({
            x: ax, left: bb.getX() - 2, right: bb.getX() + bb.getW() + 2, top: bb.getY() - 2, bottom: bb.getY() + bb.getH() + 2, staff: s, measure: m,
            keys: ev.notes.map((n, i) => ({ y: ys[i], pitch: n.pitch, ids: n.sourceIds })),
          });
        }
      });
      layout.measures.push({
        index: m, row: r, x0: x, x1: x + w, noteStartX: startX, noteEndX: noteEnd,
        top: yRow - 10, bottom: yRow + (staffCount - 1) * STAFF_GAP + 50,
        startTick: measure.startTick, durationTicks: measure.durationTicks,
        staves: staves.map((st, s) => ({ y: st.getY(), top: st.getYForLine(0), spacing: st.getSpacingBetweenLines(), clef: score.staves[s].clef })),
        anchors: [...anchors].map(([tick, ax]) => ({ tick, x: ax })).sort((a, b) => a.tick - b.tick),
      });
      x += w;
    }
    if (staffCount > 1 && firstStaves.length) {
      new StaveConnector(firstStaves[0], firstStaves[firstStaves.length - 1]).setType("brace").setContext(ctx).draw();
      new StaveConnector(firstStaves[0], firstStaves[firstStaves.length - 1]).setType("singleLeft").setContext(ctx).draw();
    }

  });

  // Ties, including across bars and across systems (drawn as two half ties).
  score.staves.forEach((staff, s) => {
    staff.measures.forEach((measure, m) => {
      for (const v of measure.voices) {
        const notes = drawnNotes.get(`${s}:${v.number}:${m}`);
        if (!notes) continue;
        v.events.forEach((ev, i) => {
          if (ev.kind !== "chord" || !ev.notes.some((n) => n.tieStart)) return;
          const a = notes[i];
          const nextSame = i + 1 < v.events.length;
          const b = nextSame ? notes[i + 1] : drawnNotes.get(`${s}:${v.number}:${m + 1}`)?.[0];
          const bEv = b && (b as unknown as { __event: ScoreEvent }).__event;
          const aEv = (a as unknown as { __event: ScoreEvent }).__event;
          const first: number[] = [], last: number[] = [];
          aEv.notes.forEach((n, ai) => {
            if (!n.tieStart || !bEv) return;
            const bi = bEv.notes.findIndex((o) => o.tieStop && o.sourceIds.some((id) => n.sourceIds.includes(id)));
            if (bi >= 0) { first.push(ai); last.push(bi); }
          });
          if (!b || !first.length) return;
          const sameRow = nextSame || rowOf.get(m) === rowOf.get(m + 1);
          try {
            if (sameRow) new StaveTie({ firstNote: a, lastNote: b, firstIndexes: first, lastIndexes: last }).setContext(ctx).draw();
            else {
              new StaveTie({ firstNote: a, firstIndexes: first }).setContext(ctx).draw();
              new StaveTie({ lastNote: b, lastIndexes: last }).setContext(ctx).draw();
            }
          } catch { /* a tie VexFlow cannot place is cosmetic */ }
        });
      }
    });
  });
  return layout;
}

/** x for a tick inside a measure, interpolated between drawn events. */
export function tickToX(box: MeasureBox, tick: number) {
  const a = box.anchors;
  for (let i = 1; i < a.length; i++) {
    if (tick <= a[i].tick) {
      const t = (tick - a[i - 1].tick) / Math.max(1, a[i].tick - a[i - 1].tick);
      return a[i - 1].x + t * (a[i].x - a[i - 1].x);
    }
  }
  return box.noteEndX;
}
export function xToTick(box: MeasureBox, x: number) {
  const a = box.anchors;
  if (x <= a[0].x) return 0;
  for (let i = 1; i < a.length; i++) {
    if (x <= a[i].x) {
      const t = (x - a[i - 1].x) / Math.max(1, a[i].x - a[i - 1].x);
      return a[i - 1].tick + t * (a[i].tick - a[i - 1].tick);
    }
  }
  return box.durationTicks;
}
