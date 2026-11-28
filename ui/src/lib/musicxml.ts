import type { Score, ScoreEvent, ScoreMeasure, ScoreNote } from "./notation";
export interface MusicXmlOptions { title?: string; partName?: string; tempo?: number }
export const escapeMusicXml = (s: string) => s.replace(/[&<>"']/g, c => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&apos;" })[c]!);
const types = { w: "whole", h: "half", q: "quarter", "8": "eighth", "16": "16th", "32": "32nd" };
const accidentals: Record<number, string> = { [-2]: "flat-flat", [-1]: "flat", 0: "natural", 1: "sharp", 2: "double-sharp" };
/** MusicXML 4.0, one part with one/two staves, measured in score.ticksPerBeat divisions. */
export function toMusicXml(score: Score, { title = "Untitled", partName = "Piano", tempo = 120 }: MusicXmlOptions = {}): string {
  if (!Number.isFinite(tempo) || tempo <= 0) throw new Error("Invalid tempo");
  const staves = score.staves.length;
  let xml = `<?xml version="1.0" encoding="UTF-8"?>\n<score-partwise version="4.0"><work><work-title>${escapeMusicXml(title)}</work-title></work><part-list><score-part id="P1"><part-name>${escapeMusicXml(partName)}</part-name></score-part></part-list><part id="P1">`;
  score.staves[0].measures.forEach((measure, mi) => {
    xml += `<measure number="${mi + 1}"><attributes>${mi === 0 ? `<divisions>${score.ticksPerBeat}</divisions><key><fifths>${score.fifths}</fifths><mode>${score.key.mode}</mode></key>` : ""}<time><beats>${measure.meter.numerator}</beats><beat-type>${measure.meter.denominator}</beat-type></time>`;
    if (mi === 0) {
      if (staves > 1) xml += `<staves>${staves}</staves>`;
      score.staves.forEach((s, i) => xml += `<clef number="${i + 1}"><sign>${s.clef === "bass" ? "F" : "G"}</sign><line>${s.clef === "bass" ? 4 : 2}</line></clef>`);
    }
    xml += "</attributes>";
    if (!mi) xml += `<direction placement="above"><direction-type><metronome><beat-unit>quarter</beat-unit><per-minute>${tempo}</per-minute></metronome></direction-type><sound tempo="${tempo}"/></direction>`;
    xml += musicXmlVoices(score.staves.map(staff => staff.measures[mi]));
    xml += "</measure>";
  });
  return xml + "</part></score-partwise>";
}

interface VoiceXmlOptions {
  pitchXml?: (note: ScoreNote) => string;
  instrumentId?: (note: ScoreNote) => string;
  notehead?: (note: ScoreNote) => string;
  unpitched?: boolean;
}
function standardPitch(n: ScoreNote) {
  return `<pitch><step>${n.step}</step><alter>${n.alter}</alter><octave>${n.octave}</octave></pitch>`;
}

/** Serialize every voice at its own measure cursor in MusicXML order. */
export function musicXmlVoices(bars: readonly ScoreMeasure[], { pitchXml = standardPitch, instrumentId, notehead, unpitched }: VoiceXmlOptions = {}): string {
  let xml = "";
  let first = true;
  bars.forEach((bar, si) => {
    bar.voices.forEach(voice => {
      if (voice.events.reduce((n, e) => n + e.durationTicks, 0) !== bar.durationTicks) throw new Error("Incomplete measure voice");
      if (!first) xml += `<backup><duration>${bar.durationTicks}</duration></backup>`;
      first = false;
      voice.events.forEach((e: ScoreEvent, ei) => {
        const notes = e.kind === "rest" ? [null] : e.notes;
        notes.forEach((n, ni) => {
          xml += `<note>${ni ? "<chord/>" : ""}`;
          xml += n ? pitchXml(n) : `<rest${e.measureRest ? ' measure="yes"' : ""}/>`;
          xml += `<duration>${e.durationTicks}</duration>`;
          if (n?.tieStop) xml += '<tie type="stop"/>';
          if (n?.tieStart) xml += '<tie type="start"/>';
          if (n && instrumentId) xml += `<instrument id="${instrumentId(n)}"/>`;
          xml += `<voice>${si * 2 + voice.number}</voice>`;
          if (!e.measureRest) xml += `<type>${types[e.durations[0].value]}</type>${"<dot/>".repeat(e.durations[0].dots)}`;
          if (!unpitched && n?.accidental !== undefined) xml += `<accidental>${accidentals[n.accidental]}</accidental>`;
          if (e.tuplet) xml += `<time-modification><actual-notes>3</actual-notes><normal-notes>2</normal-notes></time-modification>`;
          if (n) xml += `<stem>${voice.stem}</stem>`;
          if (n && notehead) xml += `<notehead>${notehead(n)}</notehead>`;
          xml += `<staff>${si + 1}</staff>`;
          if (!ni) for (const b of bar.beams.filter(b => b.voice === voice.number && b.eventIndices.includes(ei))) {
            const levels = { "8": 1, "16": 2, "32": 3 }[e.durations[0].value as "8" | "16" | "32"] ?? 0;
            for (let level = 1; level <= levels; level++) {
              const pos = b.eventIndices.indexOf(ei);
              const has = (index: number) => { const d = voice.events[index]?.durations[0].value; return d && ({ "8": 1, "16": 2, "32": 3 }[d as "8"] ?? 0) >= level; };
              const before = pos > 0 && has(b.eventIndices[pos - 1]), after = pos < b.eventIndices.length - 1 && has(b.eventIndices[pos + 1]);
              xml += `<beam number="${level}">${before ? after ? "continue" : "end" : after ? "begin" : pos ? "backward hook" : "forward hook"}</beam>`;
            }
          }
          const marks: string[] = [];
          if (n?.tieStop) marks.push('<tied type="stop"/>');
          if (n?.tieStart) marks.push('<tied type="start"/>');
          if (!ni && e.tuplet?.start) marks.push('<tuplet type="start"/>');
          if (!ni && e.tuplet?.stop) marks.push('<tuplet type="stop"/>');
          if (marks.length) xml += `<notations>${marks.join("")}</notations>`;
          xml += "</note>";
        });
      });
    });
  });
  return xml;
}
