import { Accidental, Beam, Dot, Formatter, KeySignature, Stave, StaveConnector, StaveNote, Tuplet, Voice, VoiceMode } from "vexflow/bravura";
import type { TickContext } from "vexflow/bravura";
import type { ScoreEvent, ScoreMeasure } from "./notation";
import { drumDisplayPitch, scoreDrum } from "./scoreInstruments";
import type { ScoreClef } from "./scoreInstruments";
import { createScoreModelCache, scoreMeasureSpans } from "./scoreModel";
import type { ProjectScore, ProjectScorePart, ProjectScoreStaff, ScoreBuildOptions, ScoreMeasureSpan, ScoreNoteRef, ScoreSession } from "./scoreModel";
import { ScoreVectorContext, scoreSvg, scoreText, scoreTextWidth, scoreGlyphVersion, withScoreMetrics } from "./scoreVector";
import type { ScoreVectorNode } from "./scoreVector";
import { scoreHeaderText, scoreInstrumentNames, scoreMarkText } from "./scoreTextContent";

export { collectScoreText, ensureScoreGlyphs, prepareScoreGlyphs } from "./scoreFonts";
export type { ScoreTextCodepoints } from "./scoreFonts";
export { buildProjectScore, createScoreModelCache, DEFAULT_SCORE_LAYOUT, EMPTY_SCORE_SETTINGS, getScoreTracks, scoreMeasureSpans } from "./scoreModel";
export type { ProjectScore, ScoreBuildOptions, ScoreNoteRef, ScoreRange, ScoreSession, ScoreView } from "./scoreModel";
export { GM_SCORE_DRUMS, SCORE_INSTRUMENTS, registerScoreFallbackFont };
export type { ScoreOutlineFace } from "./scoreVector";
import { GM_SCORE_DRUMS, SCORE_INSTRUMENTS } from "./scoreInstruments";
import { registerScoreFallbackFont } from "./scoreVector";

export interface ScoreRect { x: number; y: number; width: number; height: number }
export interface ScorePageNote extends ScoreRect { trackId: string; staff: number; bar: number; pitch: number; sourceIds: readonly string[] }
export interface ScorePageMeasure extends ScoreRect {
  bar: number; count: number; startTick: number; durationTicks: number;
  noteStartX: number; noteEndX: number;
}
export interface ScorePageStaff extends ScoreRect { trackId: string; staff: number; clef: ScoreClef; measures: ScorePageMeasure[] }
export interface ScorePageSystem extends ScoreRect { firstBar: number; lastBar: number; staves: ScorePageStaff[]; notes: ScorePageNote[] }
export interface ScorePage {
  index: number; width: number; height: number; widthMm: number; heightMm: number;
  margins: { top: number; right: number; bottom: number; left: number };
  svg: string; systems: ScorePageSystem[];
  /** Internal drawing shared with vector PDF export. */
  drawing: readonly { root: ScoreVectorNode; x: number; y: number; scale?: number }[];
  sources: ReadonlyMap<string, ReadonlyMap<string, ScoreNoteRef>>;
}
export interface ScorePages { score: ProjectScore; pages: ScorePage[]; stats: { totalSystems: number; redrawnSystems: number; redrawnPages: number } }
export interface ScoreHit {
  page: number; system?: number; trackId?: string; staff?: number; bar?: number;
  measureCount?: number; pitch?: number; notes?: ScoreNoteRef[];
}

const staffHeight = 40; // Four 10-unit spaces between the five staff lines.
const keys = ["Cb", "Gb", "Db", "Ab", "Eb", "Bb", "F", "C", "G", "D", "A", "E", "B", "F#", "C#"];
const accidental: Record<number, string> = { [-2]: "bb", [-1]: "b", 0: "n", 1: "#", 2: "##" };
const head = { normal: "", x: "/X2", diamond: "/D2", triangle: "/T2" };
const sameTime = (a: ProjectScore["bars"][number], b: ProjectScore["bars"][number]) =>
  a.meter.numerator === b.meter.numerator && a.meter.denominator === b.meter.denominator;
const time = (bar: ProjectScore["bars"][number]) => bar.meter.numerator + "/" + bar.meter.denominator;
const bound = (v: number, lo: number, hi: number) => Math.max(lo, Math.min(v, hi));

interface Staff { part: ProjectScorePart; staffIndex: number; staff: ProjectScoreStaff }
interface StaffInk { above: number; below: number }
interface SystemPlan {
  spans: ScoreMeasureSpan[]; widths: number[]; x: number; width: number; scale: number;
  height: number; staffYs: number[]; staffInk: StaffInk[]; labelX: number;
}
interface Engraved { drawing: ScoreVectorNode; geometry: ScorePageSystem }
type CachedSystem = { key: string; engraved: Engraved };
type CachedPage = { key: string; svg: string; header: ScoreVectorNode };
const idFor = new WeakMap<object, number>();
let nextObjectId = 0;
function objectId(value: object) {
  let id = idFor.get(value);
  if (id === undefined) { id = ++nextObjectId; idFor.set(value, id); }
  return id;
}

const clefName = (clef: ScoreClef) => clef === "percussion" ? "treble" : clef;
function displayed(note: ScoreEvent["notes"][number], staff: Staff) {
  return staff.staff.clef === "percussion" ? drumDisplayPitch(scoreDrum(note.pitch, staff.part.settings.drumMap).position) : note;
}
function lineIndex(step: string, octave: number) { return octave * 7 + "CDEFGAB".indexOf(step); }
const clefBottom: Record<ScoreClef, number> = { treble: 30, bass: 18, alto: 24, percussion: 30 };

const measureWidths = new WeakMap<ScoreMeasure, Map<number, number>>();
function contentWidth(measure: ScoreMeasure, percussion: boolean) {
  const mode = +percussion;
  let widths = measureWidths.get(measure);
  if (!widths) { widths = new Map(); measureWidths.set(measure, widths); }
  const cached = widths.get(mode);
  if (cached !== undefined) return cached;
  const widthsAt = new Map<number, number>();
  for (const voice of measure.voices) for (const e of voice.events) {
    if (e.measureRest) continue;
    const modifiers = (percussion ? 0 : e.notes.filter(note => note.accidental !== undefined).length) * 10;
    const width = 24 + modifiers + Math.max(0, e.notes.length - 1) * 3 + (e.durations[0]?.dots ?? 0) * 4;
    widthsAt.set(e.startTick, Math.max(width, widthsAt.get(e.startTick) ?? 0));
  }
  const result = Math.max(70, Math.ceil((34 + [...widthsAt.values()].reduce((a, b) => a + b, 0)) / 12) * 12);
  widths.set(mode, result);
  return result;
}

function headerWidth(score: ProjectScore, staves: Staff[], index: number, start: boolean) {
  const meterWidth = (index === 0 || !sameTime(score.bars[index], score.bars[index - 1])) ? 44 : 0;
  const keyWidth = staves.reduce((width, s) => {
    const current = s.part.fifths[index], previous = finalFifths(s.part, index - 1);
    if (s.staff.clef === "percussion" || (!start && current === previous)) return width;
    return Math.max(width, 10 + 12 * (Math.abs(current) + (start ? 0 : Math.abs(previous))));
  }, 0);
  return (start ? 46 : 10) + keyWidth + meterWidth;
}
const finalFifths = (part: ProjectScorePart, bar: number) =>
  part.inlineFifths[bar]?.at(-1)?.fifths ?? part.fifths[bar] ?? 0;

function inlineSignatures(score: ProjectScore, staves: Staff[], bar: number) {
  return score.bars[bar].keyChanges.flatMap(({ tick }, ci) => {
    const changes = staves.flatMap(({ part, staff }, staffIndex) => {
      if (staff.clef === "percussion") return [];
      const current = part.inlineFifths[bar][ci].fifths;
      const previous = part.inlineFifths[bar][ci - 1]?.fifths ?? part.fifths[bar];
      return current === previous ? [] : [{ staffIndex, current, previous }];
    });
    return changes.length ? [{ tick, changes,
      width: Math.max(...changes.map(c => 18 + 12 * (Math.abs(c.current) + Math.abs(c.previous)))) }] : [];
  });
}

const markKinds = ["rehearsal", "tempo", "chord"] as const;
const markTranspose = (score: ProjectScore) => score.view.kind === "part" ? score.parts[0]?.transpose.chromatic ?? 0 : 0;
function partLabel(score: ProjectScore, part: ProjectScorePart, full: boolean) {
  const names = scoreInstrumentNames(part.trackName, part.settings, part.instrument, score.layout.instrumentNames);
  return full ? names.name : names.abbreviation;
}

function spanWidth(score: ProjectScore, staves: Staff[], span: ScoreMeasureSpan) {
  if (span.count > 1) return 92;
  const { start } = span;
  const width = staves.reduce((w, s) => Math.max(w, contentWidth(s.staff.measures[start], s.staff.clef === "percussion")), 70)
    + inlineSignatures(score, staves, start).reduce((sum, sig) => sum + sig.width, 0);
  return Math.max(width, ...markKinds.map(kind => 18 + score.bars[start].marks.filter(m => m.kind === kind)
    .reduce((sum, mark) => sum + 12 + Math.min(240, scoreTextWidth(scoreMarkText(mark, markTranspose(score)), 16, true)), 0)));
}

const inkCache = new WeakMap<ScoreMeasure, Map<string, StaffInk>>();
function staffInk(staff: Staff, span: ScoreMeasureSpan) {
  const measure = staff.staff.measures[span.start];
  const key = staff.staff.clef + (staff.staff.clef === "percussion" ? JSON.stringify(staff.part.settings.drumMap ?? null) : "");
  let variants = inkCache.get(measure);
  if (!variants) { variants = new Map(); inkCache.set(measure, variants); }
  const prior = variants.get(key);
  if (prior) return prior;
  const ink = { above: 24, below: 25 };
  for (const voice of measure.voices) for (const event of voice.events) for (const note of event.notes) {
    const { step, octave } = displayed(note, staff);
    const height = 5 * (lineIndex(step, octave) - clefBottom[staff.staff.clef]);
    ink.above = Math.max(ink.above, height - staffHeight + 43);
    ink.below = Math.max(ink.below, -height + 43);
  }
  variants.set(key, ink);
  return ink;
}

function systemPlans(score: ProjectScore, staves: Staff[], usableW: number, usableH: number, mm: number): SystemPlan[] {
  const spans = scoreMeasureSpans(score);
  const widths = spans.map(span => spanWidth(score, staves, span));
  const labels = score.view.kind === "score" && staves.length > 0;
  const labelW = labels ? bound(Math.max(...score.parts.map(p => scoreTextWidth(partLabel(score, p, true), 16))), 44, 190) + 30 : 15;
  const systems: SystemPlan[] = [];
  for (let i = 0; i < spans.length && staves.length;) {
    const start = i;
    const indent = systems.length ? 0 : score.layout.firstSystemIndentMm * mm;
    const x = labelW + indent;
    const room = usableW - x;
    const natural: number[] = [];
    let used = 0;
    do {
      const w = widths[i] + headerWidth(score, staves, spans[i].start, i === start);
      if (natural.length && (used + w > room || natural.length >= (score.layout.barsPerSystem ?? Infinity))) break;
      natural.push(w); used += w;
      i++;
    } while (i < spans.length);
    const group = spans.slice(start, i);
    const railCount = markKinds.filter(kind => group.some(span => score.bars[span.start].marks.some(m => m.kind === kind))).length;
    const staffBoxes = staves.map(staff => group.reduce((ink, span) => {
      const next = staffInk(staff, span);
      return { above: Math.max(ink.above, next.above), below: Math.max(ink.below, next.below) };
    }, { above: 24, below: 25 }));
    let y = railCount * 23 + (score.layout.barNumbers ? 15 : 0) + 6;
    const staffYs = staffBoxes.map(box => {
      const top = y + box.above;
      y = top + staffHeight + box.below + 5;
      return top;
    });
    const scale = Math.min(1, room / used, (usableH - 8) / y);
    const width = room / scale;
    const allocated = natural.map(w => w + (width - used) * w / used);
    systems.push({ spans: group, widths: allocated, x, width, scale, height: y, staffYs, staffInk: staffBoxes,
      labelX: labels ? -16 : 0 });
  }
  return systems;
}

type RenderNote = { event: ScoreEvent; note: StaveNote; pitches: ScoreEvent["notes"] };
function staveNotes(staff: Staff, measure: ScoreMeasure) {
  const clef = clefName(staff.staff.clef);
  const soundingVoices = measure.voices.filter(v => v.events.some(e => e.kind === "chord"));
  const activeVoices = soundingVoices.length ? soundingVoices : measure.voices.slice(0, 1);
  const multi = activeVoices.length > 1;
  const restPositions = { bass: ["d/3", "f/3", "a/2"], alto: ["c/4", "e/4", "a/3"], treble: ["b/4", "d/5", "g/4"] };
  const voices = activeVoices.map(v => {
    const built = v.events.map((event): RenderNote => {
      const duration = event.durations[0], rest = event.kind === "rest";
      const center = restPositions[clef][multi ? v.number : 0];
      const percussion = staff.staff.clef === "percussion";
      const pitches = [...event.notes].sort((a, b) => {
        const pa = displayed(a, staff), pb = displayed(b, staff);
        return lineIndex(pa.step, pa.octave) - lineIndex(pb.step, pb.octave) || a.pitch - b.pitch;
      });
      const sn = new StaveNote({ clef, keys: rest ? [center] : pitches.map(n => {
        const { step, octave } = displayed(n, staff);
        return step.toLowerCase() + "/" + octave + (percussion ? head[scoreDrum(n.pitch, staff.part.settings.drumMap).head] : "");
      }), duration: (event.measureRest ? "w" : duration.value) + (rest ? "r" : ""),
      dots: event.measureRest ? 0 : duration.dots, alignCenter: !!event.measureRest,
      ...(multi ? { stemDirection: v.stem === "up" ? 1 : -1 } : { autoStem: !rest }),
      });
      if (duration.dots && !event.measureRest) for (let dot = 0; dot < duration.dots; dot++) Dot.buildAndAttach([sn], { all: true });
      if (!percussion) pitches.forEach((n, i) => { if (n.accidental !== undefined) sn.addModifier(new Accidental(accidental[n.accidental]), i); });
      return { event, note: sn, pitches };
    });
    const voice = new Voice({ numBeats: measure.meter.numerator, beatValue: measure.meter.denominator }).setMode(VoiceMode.SOFT);
    const notes = built.map(n => n.note);
    voice.addTickables(notes);
    const tuplets = new Map<number, StaveNote[]>();
    for (const n of built) if (n.event.tuplet) {
      const group = n.event.tuplet.group;
      if (!tuplets.has(group)) tuplets.set(group, []);
      tuplets.get(group)!.push(n.note);
    }
    const triplets = [...tuplets.values()].map(notes => new Tuplet(notes, { numNotes: 3, notesOccupied: 2, bracketed: true }));
    const beams = measure.beams.filter(b => b.voice === v.number).map(b => new Beam(b.eventIndices.map(i => notes[i]), !multi));
    return { voice, built, beams, triplets };
  });
  return voices;
}

function drawTie(ctx: ScoreVectorContext, x: number, y: number, x2: number, y2: number, up: boolean) {
  const dx = x2 - x;
  if (dx <= 1) return;
  const h = (up ? -1 : 1) * Math.min(11, 3 + dx / 16);
  ctx.beginPath().moveTo(x, y).bezierCurveTo(x + dx / 3, y + h, x2 - dx / 3, y2 + h, x2, y2)
    .bezierCurveTo(x2 - dx / 3, y2 + h * .68, x + dx / 3, y + h * .68, x, y).closePath().fill();
}

function drawInlineSignatures(ctx: ScoreVectorContext, signatures: ReturnType<typeof inlineSignatures>,
  built: ReturnType<typeof staveNotes>[], staves: Stave[], noteStartX: number, noteEndX: number, totalWidth: number) {
  if (!signatures.length) return;
  const positions = new Map<TickContext, number>();
  for (const staff of built) for (const voice of staff) for (const { note, event } of voice.built) {
    const context = note.getTickContext();
    if (context) positions.set(context, Math.min(event.startTick, positions.get(context) ?? Infinity));
  }
  const anchors = [...positions].sort(([, a], [, b]) => a - b);
  let remaining = totalWidth;
  for (const { tick, width, changes } of signatures) {
    const following = anchors.find(([, t]) => t >= tick)?.[0];
    const x = following ? noteStartX + following.getX() - following.getMetrics().totalLeftPx + 4
      : noteEndX - remaining - 8;
    for (const [anchor, at] of anchors) if (at >= tick) anchor.setX(anchor.getX() + width);
    for (const { staffIndex, current, previous } of changes) {
      const signature = new KeySignature(keys[current + 7], keys[previous + 7]);
      signature.setStave(staves[staffIndex]).setX(x);
      signature.setContext(ctx).draw();
    }
    remaining -= width;
  }
}

function fittedText(ctx: ScoreVectorContext, text: string, x: number, y: number, size: number, cap: number,
  align: "left" | "center" | "right" = "left", bold = false) {
  const fitted = Math.min(size, size * cap / Math.max(1, scoreTextWidth(text, size, bold)));
  scoreText(ctx, text, x, y, fitted, align, bold);
}

function drawMarks(score: ProjectScore, plan: SystemPlan, ctx: ScoreVectorContext, span: ScoreMeasureSpan, x: number, width: number, noteX: number, visible: readonly (typeof markKinds[number])[]) {
  const bar = score.bars[span.start];
  for (const [row, kind] of visible.entries()) {
    const marks = bar.marks.filter(m => m.kind === kind).map(mark => scoreMarkText(mark, markTranspose(score)));
    const local = bar.marks.filter(m => m.kind === kind);
    const sizes = marks.map(text => Math.min(240, scoreTextWidth(text, 16, true)) + 10);
    let cursor = x + 4;
    for (const [i, text] of marks.entries()) {
      const anchor = noteX + Math.max(8, x + width - noteX - 12) * ((local[i].tick - bar.startTick) / bar.durationTicks);
      const latest = x + width - 3 - sizes.slice(i).reduce((a, b) => a + b, 0);
      cursor = Math.max(cursor, Math.min(anchor, latest));
      const y = 16 + row * 23;
      if (kind === "rehearsal") ctx.setLineWidth(.8).rect(cursor, y - 15, sizes[i], 20);
      fittedText(ctx, text, cursor + 5, y, 16, sizes[i] - 10, "left", true);
      cursor += sizes[i];
    }
  }
  const number = score.layout.barNumbers;
  if ((number === -1 && span === plan.spans[0]) || (number > 0 && (bar.index + 1) % number === 0))
    scoreText(ctx, String(bar.index + 1), x + 4, visible.length * 23 + 13, 13);
}

function connectStaves(staves: Staff[], first: Stave[], last: Stave[], ctx: ScoreVectorContext) {
  const draw = (staves: Stave[], from: number, to: number, type: Parameters<StaveConnector["setType"]>[0]) =>
    new StaveConnector(staves[from], staves[to]).setType(type).setContext(ctx).draw();
  if (first.length > 1) draw(first, 0, staves.length - 1, "singleLeft");
  for (let i = 0; i < staves.length; i++) {
    const { part, staffIndex } = staves[i];
    if (!staffIndex && part.staves.length > 1) {
      if (first.length) draw(first, i, i + part.staves.length - 1, "brace");
      draw(last, i, i + part.staves.length - 1, "singleRight");
    }
    if (!part.settings.group || i > 0 && staves[i - 1].part.settings.group === part.settings.group) continue;
    let end = i + 1;
    while (staves[end]?.part.settings.group === part.settings.group) end++;
    if (end - i > 1 && staves[end - 1].part.trackId !== part.trackId) {
      if (first.length && part.settings.groupSymbol !== "none") draw(first, i, end - 1, part.settings.groupSymbol);
      if (part.settings.connectBarlines) draw(last, i, end - 1, "singleRight");
    }
  }
}

function engrave(score: ProjectScore, staves: Staff[], plan: SystemPlan): Engraved {
  const ctx = new ScoreVectorContext();
  ctx.setFillStyle("black").setStrokeStyle("black");
  const notes: ScorePageNote[] = [];
  const staffBoxes: ScorePageStaff[] = staves.map(({ part, staff, staffIndex }, s) => ({
    x: 0, y: plan.staffYs[s] - plan.staffInk[s].above, width: plan.width,
    height: staffHeight + plan.staffInk[s].above + plan.staffInk[s].below,
    trackId: part.trackId, staff: staffIndex, clef: staff.clef, measures: [],
  }));
  const visible = markKinds.filter(kind => plan.spans.some(span => score.bars[span.start].marks.some(mark => mark.kind === kind)));
  const pending = new Map<string, { x: number; y: number; up: boolean }>();
  const firstSpan = plan.spans[0].start, lastSpan = plan.spans.at(-1)!;
  let x = 0, firstStaves: Stave[] = [];
  for (const [index, span] of plan.spans.entries()) {
    const bar = score.bars[span.start], previous = score.bars[span.start - 1], width = plan.widths[index];
    const drawStaves = staves.map((staff, s) => {
      const stave = new Stave(x, plan.staffYs[s] - 40, width);
      if (index === 0) stave.addClef(staff.staff.clef);
      if (staff.staff.clef !== "percussion") {
        const fifth = staff.part.fifths[span.start], prev = finalFifths(staff.part, span.start - 1);
        if (index === 0 || fifth !== prev) stave.addKeySignature(keys[fifth + 7], (index && fifth !== prev) ? keys[prev + 7] : undefined);
      }
      if (!previous || !sameTime(bar, previous)) stave.addTimeSignature(time(bar));
      if (span.start + span.count === score.bars.length) stave.setEndBarType(3);
      return stave;
    });
    if (!index) firstStaves = drawStaves;
    const noteStartX = Math.max(...drawStaves.map(stave => stave.getNoteStartX()));
    const noteEndX = Math.min(...drawStaves.map(stave => stave.getNoteEndX()));
    for (const stave of drawStaves) stave.setNoteStartX(noteStartX);
    for (const stave of drawStaves) stave.setContext(ctx).draw();
    connectStaves(staves, index ? [] : firstStaves, drawStaves, ctx);
    drawMarks(score, plan, ctx, span, x, width, noteStartX, visible);
    if (span.count > 1) {
      drawStaves.forEach(stave => {
        const y = stave.getYForLine(2);
        ctx.fillRect(noteStartX + 10, y - 2, noteEndX - noteStartX - 20, 4);
        ctx.fillRect(noteStartX + 10, y - 10, 2, 20).fillRect(noteEndX - 12, y - 10, 2, 20);
        scoreText(ctx, String(span.count), (noteStartX + noteEndX) / 2, stave.getYForLine(0) - 5, 18, "center", true);
      });
    } else {
      const built = staves.map(staff => staveNotes(staff, staff.staff.measures[span.start]));
      const signatures = inlineSignatures(score, staves, span.start);
      const signatureWidth = signatures.reduce((sum, sig) => sum + sig.width, 0);
      const formatter = new Formatter();
      for (const staff of built) formatter.joinVoices(staff.map(v => v.voice));
      formatter.format(built.flatMap(staff => staff.map(v => v.voice)), Math.max(12, noteEndX - noteStartX - 14 - signatureWidth));
      drawInlineSignatures(ctx, signatures, built, drawStaves, noteStartX, noteEndX, signatureWidth);
      built.forEach((staff, s) => {
        for (const v of staff) v.voice.draw(ctx, drawStaves[s]);
        for (const v of staff) {
          for (const beam of v.beams) beam.setContext(ctx).draw();
          for (const tuplet of v.triplets) tuplet.setContext(ctx).draw();
          for (const { note, event, pitches } of v.built) {
            if (event.kind === "rest") continue;
            const ys = note.getYs();
            pitches.forEach((pitch, p) => {
              const px = note.noteHeads[p].getAbsoluteX(), py = ys[p];
              const up = note.getStemDirection() < 0;
              const ty = py + (up ? -6 : 6);
              notes.push({ trackId: staves[s].part.trackId, staff: staves[s].staffIndex, bar: bar.index,
                pitch: pitch.pitch, sourceIds: pitch.sourceIds, x: px - 2, y: py - 6, width: 17, height: 12 });
              for (const sourceId of pitch.sourceIds) {
                const key = s + ":" + sourceId, before = pending.get(key);
                if (pitch.tieStop) {
                  if (before) drawTie(ctx, before.x, before.y, px - 1, ty, before.up);
                  else if (span.start === firstSpan) drawTie(ctx, noteStartX - 5, ty, px - 1, ty, up);
                }
                if (pitch.tieStart) pending.set(key, { x: px + 13, y: ty, up });
                else pending.delete(key);
              }
            });
          }
        }
      });
    }
    const end = score.bars[span.start + span.count - 1];
    for (const box of staffBoxes) box.measures.push({ bar: bar.index, count: span.count, startTick: bar.startTick + score.offsetTick,
      durationTicks: end.startTick + end.durationTicks - bar.startTick, x, width, noteStartX, noteEndX, y: box.y, height: box.height });
    x += width;
  }
  for (const tie of pending.values()) drawTie(ctx, tie.x, tie.y, x - 2, tie.y, tie.up);
  if (plan.labelX < 0) staves.forEach(({ part, staffIndex }, s) => {
    if (!staffIndex) fittedText(ctx, partLabel(score, part, firstSpan === 0),
    plan.labelX, plan.staffYs[s] + 26, 16, Math.max(20, plan.x - 20), "right");
  });
  return { drawing: ctx.vector, geometry: { x: 0, y: 0, width: plan.width, height: plan.height,
    firstBar: score.bars[firstSpan].index, lastBar: score.bars[lastSpan.start + lastSpan.count - 1].index, staves: staffBoxes, notes } };
}

function dimensions(layout: ProjectScore["layout"]) {
  let [widthMm, heightMm] = layout.paper === "letter" ? [215.9, 279.4] : [210, 297];
  if (layout.orientation === "landscape") [widthMm, heightMm] = [heightMm, widthMm];
  const mm = staffHeight / layout.staffSizeMm;
  const width = widthMm * mm, height = heightMm * mm;
  const margins = { top: layout.marginsMm.top * mm, right: layout.marginsMm.right * mm,
    bottom: layout.marginsMm.bottom * mm, left: layout.marginsMm.left * mm };
  return { mm, widthMm, heightMm, width, height, margins,
    usableW: width - margins.left - margins.right, usableH: height - margins.top - margins.bottom };
}

const systemGap = staffHeight / 2;
const maxSystemGapExpansion = 2 * staffHeight;
const minJustifiedPageFill = .6;
function titleArea(score: ProjectScore, usableH: number) {
  const layout = score.layout;
  const part = score.view.kind === "part" ? score.parts[0] : undefined;
  const texts = scoreHeaderText(layout, part ? partLabel(score, part, true) : undefined);
  const lines = texts.filter(Boolean).length;
  return { texts, height: Math.min(usableH * .24, 22 + lines * 27) };
}

function pageText(score: ProjectScore, size: ReturnType<typeof dimensions>, title: ReturnType<typeof titleArea>, page: number) {
  const ctx = new ScoreVectorContext();
  if (!page) {
    let y = size.margins.top + 28;
    title.texts.forEach((text, i) => {
      if (!text) return;
      fittedText(ctx, text, size.width / 2, y, i === 0 ? 35 : 21, size.usableW, "center", i === 0);
      y += i === 0 ? 31 : 24;
    });
  }
  fittedText(ctx, String(page + 1), size.width / 2, size.height - size.margins.bottom / 2, 13, size.usableW, "center");
  if (!score.parts.length && !page)
    scoreText(ctx, "No score tracks", size.width / 2, size.margins.top + title.height + 30, 20, "center");
  return ctx.vector;
}

function placeGeometry(system: ScorePageSystem, x: number, y: number, scale: number): ScorePageSystem {
  const place = <T extends ScoreRect>(r: T): T => ({ ...r, x: x + r.x * scale, y: y + r.y * scale, width: r.width * scale, height: r.height * scale });
  return { ...place(system), notes: system.notes.map(place), staves: system.staves.map(staff => ({
    ...place(staff), measures: staff.measures.map(m => ({ ...place(m), noteStartX: x + m.noteStartX * scale, noteEndX: x + m.noteEndX * scale })),
  })) };
}

function systemKey(score: ProjectScore, staves: Staff[], plan: SystemPlan) {
  const first = plan.spans[0].start;
  const bars = plan.spans.map(s => s.start);
  const transpose = markTranspose(score);
  const labels = plan.labelX < 0 ? score.parts.map(part => partLabel(score, part, !first)) : [];
  const markings = bars.flatMap(i => score.bars[i].marks.map(mark => scoreMarkText(mark, transpose)));
  const glyphs = [scoreGlyphVersion(labels.join(""), "regular"), scoreGlyphVersion(markings.join(""), "bold")];
  return JSON.stringify([plan, labels, glyphs, score.layout.barNumbers, transpose, first ? objectId(score.bars[first - 1]) : null,
    score.bars.length, bars.map(i => objectId(score.bars[i])), staves.map(({ staff, part, staffIndex }) =>
      [staff.clef, staffIndex, part.trackId, part.trackName, part.instrument.id, part.settings.group,
        part.settings.groupSymbol, part.settings.connectBarlines, part.settings.drumMap, finalFifths(part, first - 1),
        bars.map(i => [objectId(staff.measures[i]), part.fifths[i]])])]);
}

/** Keep this engine mounted for interactive note edits. Inputs are immutable session snapshots. */
export function createScorePageEngine() {
  const model = createScoreModelCache();
  const cache = new Map<string, { systems: CachedSystem[]; pages: CachedPage[] }>();
  function layout(score: ProjectScore): ScorePages {
    return withScoreMetrics(() => {
      const staves = score.parts.flatMap(part => part.staves.map((staff, staffIndex) => ({ part, staff, staffIndex })));
      const size = dimensions(score.layout);
      const title = titleArea(score, size.usableH);
      const plans = systemPlans(score, staves, size.usableW, size.usableH, size.mm);
      const view = score.view.kind === "score" ? "score" : "part:" + score.view.trackId;
      const old = cache.get(view);
      const oldSystems = new Map(old?.systems.map(system => [system.key, system]));
      let redrawnSystems = 0, redrawnPages = 0;
      const systems = plans.map(plan => {
        const key = systemKey(score, staves, plan), previous = oldSystems.get(key);
        if (previous) return previous;
        redrawnSystems++;
        return { key, engraved: engrave(score, staves, plan) };
      });
      const sources = new Map(score.parts.map(part => [part.trackId, part.sources]));
      const pages: ScorePage[] = [], pageCache: CachedPage[] = [];
      for (let i = 0; i < plans.length || !pages.length;) {
        const index = pages.length, from = i, reserve = index === 0 ? title.height : 0;
        const capacity = size.usableH - reserve;
        let occupied = 0;
        while (i < plans.length) {
          const next = plans[i].height * plans[i].scale;
          if (occupied + next + (i > from ? systemGap : 0) > capacity
            && (i > from || reserve)) break;
          occupied += next + (i > from ? systemGap : 0); i++;
        }
        // Keep the page breaks picked at normal spacing. Any undistributed
        // space stays below the last system.
        const gaps = i - from - 1;
        const justify = i < plans.length && gaps > 0 && occupied >= minJustifiedPageFill * capacity;
        const gap = systemGap + (justify ? Math.min(maxSystemGapExpansion, (capacity - occupied) / gaps) : 0);
        let y = size.margins.top + reserve;
        const drawing: ScorePage["drawing"][number][] = [];
        const geometry = [];
        const placements = [];
        for (let j = from; j < i; j++) {
          const plan = plans[j], system = systems[j].engraved;
          const x = size.margins.left + plan.x;
          drawing.push({ root: system.drawing, x, y, scale: plan.scale });
          geometry.push(placeGeometry(system.geometry, x, y, plan.scale));
          placements.push([systems[j].key, x, y, plan.scale]);
          y += plan.height * plan.scale + gap;
        }
        const headerKey = index === 0 ? [title, scoreGlyphVersion(title.texts[0], "bold"),
          scoreGlyphVersion(title.texts.slice(1).join(""), "regular"), !score.parts.length] : null;
        const key = JSON.stringify([size, index, headerKey, score.layout.title, placements]);
        const previous = old?.pages[index]?.key === key ? old.pages[index] : undefined;
        const header = previous?.header ?? pageText(score, size, title, index);
        drawing.unshift({ root: header, x: 0, y: 0 });
        let svg = previous?.svg ?? "";
        if (!svg) {
          redrawnPages++;
          // IDs within inline SVG can be resolved document-wide. The font
          // outlines have stable IDs; the page suffix keeps siblings distinct.
          svg = scoreSvg(size.width, size.height, drawing, "score-glyph-" + index, score.layout.title || "Score");
        }
        pages.push({ index, width: size.width, height: size.height, widthMm: size.widthMm, heightMm: size.heightMm,
          margins: size.margins, svg, systems: geometry, drawing, sources });
        pageCache.push({ key, svg, header });
      }
      cache.set(view, { systems, pages: pageCache });
      return { score, pages, stats: { totalSystems: systems.length, redrawnSystems, redrawnPages } };
    });
  }
  return {
    build(session: ScoreSession, options?: ScoreBuildOptions) { return layout(model.build(session, options)); },
    layout,
    clear() { cache.clear(); model.clear(); },
  };
}
export type ScorePageEngine = ReturnType<typeof createScorePageEngine>;

export function layoutScorePages(score: ProjectScore): ScorePages {
  return createScorePageEngine().layout(score);
}

const contains = (r: ScoreRect, x: number, y: number) => x >= r.x && y >= r.y && x <= r.x + r.width && y <= r.y + r.height;

/** Coordinates are in the SVG viewBox, independent of CSS display scaling. */
export function hitTestScorePage(page: ScorePage, x: number, y: number): ScoreHit | null {
  if (!Number.isFinite(x) || !Number.isFinite(y) || x < 0 || y < 0 || x > page.width || y > page.height) return null;
  const system = page.systems.findIndex(s => contains(s, x, y));
  if (system < 0) return { page: page.index };
  const row = page.systems[system];
  const note = row.notes.filter(n => contains(n, x, y)).sort((a, b) =>
    Math.abs(a.y + a.height / 2 - y) - Math.abs(b.y + b.height / 2 - y))[0];
  if (note) return { page: page.index, system, trackId: note.trackId, staff: note.staff, bar: note.bar, pitch: note.pitch,
    notes: note.sourceIds.flatMap(id => { const ref = page.sources.get(note.trackId)?.get(id); return ref ? [ref] : []; }) };
  const staff = row.staves.find(s => contains(s, x, y));
  if (!staff) return { page: page.index, system };
  const measure = staff.measures.find(m => contains(m, x, y));
  return { page: page.index, system, trackId: staff.trackId, staff: staff.staff,
    ...(measure ? { bar: measure.bar, measureCount: measure.count } : {}) };
}
