import { escapeMusicXml as xml, musicXmlVoices } from "./musicxml";
import { keyFifths, spellPitch } from "./notation";
import { drumDisplayPitch, scoreDrum } from "./scoreInstruments";
import { scoreMeasureSpans } from "./scoreModel";
import type { ProjectScore, ProjectScorePart, ScoreMark } from "./scoreModel";
import { scoreInstrumentNames } from "./scoreTextContent";

const chordKinds: Record<string, string> = {
  major: "major", minor: "minor", diminished: "diminished", augmented: "augmented",
  sus2: "suspended-second", sus4: "suspended-fourth", power: "power",
  sixth: "major-sixth", minor6: "minor-sixth", dominant7: "dominant", major7: "major-seventh",
  minor7: "minor-seventh", half_diminished7: "half-diminished", diminished7: "diminished-seventh",
  minor_major7: "major-minor", add9: "major", dominant9: "dominant-ninth", major9: "major-ninth", minor9: "minor-ninth",
};
const clefXml = { treble: "<sign>G</sign><line>2</line>", bass: "<sign>F</sign><line>4</line>",
  alto: "<sign>C</sign><line>3</line>", percussion: "<sign>percussion</sign>" };
const drumHeads = { normal: "normal", x: "x", diamond: "diamond", triangle: "triangle" };
const maxXmlOctave = 9;
const keyXml = (fifths: number, mode: string) => "<key><fifths>" + fifths + "</fifths><mode>" + mode + "</mode></key>";

function transposeXml(part: ProjectScorePart) {
  const { chromatic, diatonic } = part.transpose;
  if (!chromatic) return "";
  const octave = Math.trunc(chromatic / 12);
  return "<transpose><diatonic>" + (diatonic - 7 * octave) + "</diatonic><chromatic>" + (chromatic - 12 * octave)
    + "</chromatic>" + (octave ? "<octave-change>" + octave + "</octave-change>" : "") + "</transpose>";
}

function markXml(mark: ScoreMark, offset: number, fifths: number, transpose: number, partIndex: number) {
  const position = offset ? "<offset>" + offset + "</offset>" : "";
  if (mark.kind === "chord") {
    if (partIndex) return "";
    const { chord } = mark;
    const pitch = (tag: "root" | "bass", pc: number) => {
      const spell = spellPitch(pc + 60 - transpose, fifths);
      return "<" + tag + "><" + tag + "-step>" + spell.step + "</" + tag + "-step>"
        + (spell.alter ? "<" + tag + "-alter>" + spell.alter + "</" + tag + "-alter>" : "") + "</" + tag + ">";
    };
    const degree = chord.quality === "add9" ? "<degree><degree-value>9</degree-value><degree-alter>0</degree-alter><degree-type>add</degree-type></degree>" : "";
    return "<harmony>" + pitch("root", chord.root) + "<kind>" + (chordKinds[chord.quality] ?? "other")
      + "</kind>" + (chord.bass === null ? "" : pitch("bass", chord.bass)) + degree + position + "</harmony>";
  }
  if (mark.kind === "rehearsal") return '<direction placement="above"><direction-type><rehearsal>'
    + xml(mark.name) + "</rehearsal></direction-type>" + position + "</direction>";
  return '<direction placement="above">'
    + (mark.text ? "<direction-type><words>" + xml(mark.text) + "</words></direction-type>" : "")
    + '<direction-type><metronome><beat-unit>quarter</beat-unit><per-minute>'
    + mark.bpm + "</per-minute></metronome></direction-type>" + position + '<sound tempo="' + mark.bpm + '"/></direction>';
}

const drumInstrument = (id: string, pitch: number) => id + "-D" + pitch;
function scorePartDefinition(part: ProjectScorePart, id: string, mode: ProjectScore["layout"]["instrumentNames"]) {
  const instrumentName = part.instrument.id === "treble" ? part.trackName : part.instrument.name;
  const display = scoreInstrumentNames(part.trackName, part.settings, part.instrument, mode);
  let instruments = "", midi = "";
  if (part.instrument.id === "drums") {
    const pitches = new Set<number>();
    for (const measure of part.staves[0].measures) for (const voice of measure.voices)
      for (const event of voice.events) for (const note of event.notes) pitches.add(note.pitch);
    for (const pitch of [...pitches].sort((a, b) => a - b)) {
      const key = drumInstrument(id, pitch);
      instruments += '<score-instrument id="' + key + '"><instrument-name>Drum ' + pitch + "</instrument-name></score-instrument>";
      midi += '<midi-instrument id="' + key + '"><midi-channel>10</midi-channel><midi-unpitched>' + (pitch + 1) + "</midi-unpitched></midi-instrument>";
    }
  } else {
    instruments = '<score-instrument id="' + id + '-I1"><instrument-name>' + xml(instrumentName) + "</instrument-name></score-instrument>";
  }
  return '<score-part id="' + id + '"><part-name>' + xml(display.name) + "</part-name><part-abbreviation>"
    + xml(display.abbreviation) + "</part-abbreviation>" + instruments + midi + "</score-part>";
}

function partList(score: ProjectScore) {
  let result = "<part-list>";
  for (let i = 0; i < score.parts.length;) {
    const { settings } = score.parts[i];
    let end = i + 1;
    while (settings.group && score.parts[end]?.settings.group === settings.group) end++;
    const grouped = end > i + 1;
    if (grouped) {
      result += '<part-group number="1" type="start"><group-name>' + xml(settings.group) + "</group-name><group-symbol>"
        + settings.groupSymbol + "</group-symbol><group-barline>" + (settings.connectBarlines ? "yes" : "no") + "</group-barline></part-group>";
    }
    for (; i < end; i++) result += scorePartDefinition(score.parts[i], "P" + (i + 1), score.layout.instrumentNames);
    if (grouped) result += '<part-group number="1" type="stop"/>';
  }
  return result + "</part-list>";
}

/** MusicXML 4.0. MIDI pitches remain sounding pitches when imported with transposition applied. */
export function projectScoreToMusicXml(score: ProjectScore): string {
  if (!score.parts.length) throw new Error("Choose at least one score track");
  const { title, subtitle, composer, arranger } = score.layout;
  const creators = (composer ? '<creator type="composer">' + xml(composer) + "</creator>" : "")
    + (arranger ? '<creator type="arranger">' + xml(arranger) + "</creator>" : "");
  const result = ['<?xml version="1.0" encoding="UTF-8"?>\n<score-partwise version="4.0">',
    "<work><work-title>", xml(title), "</work-title></work>", subtitle ? "<movement-title>" + xml(subtitle) + "</movement-title>" : "",
    creators ? "<identification>" + creators + "</identification>" : "", partList(score)];
  const rests = new Map(scoreMeasureSpans(score).filter(s => s.count > 1).map(s => [s.start, s.count]));
  score.parts.forEach((part, index) => {
    const id = "P" + (index + 1), drums = part.instrument.id === "drums";
    result.push('<part id="', id, '">');
    score.bars.forEach((bar, i) => {
      const prior = score.bars[i - 1];
      const first = !i, writtenFifths = part.fifths[i];
      let attrs = first ? "<divisions>" + score.ticksPerBeat + "</divisions>" : "";
      const priorFifths = part.inlineFifths[i - 1]?.at(-1)?.fifths ?? part.fifths[i - 1];
      const priorMode = prior?.keyChanges.at(-1)?.key.mode ?? prior?.key.mode;
      if (!drums && (priorFifths !== writtenFifths || priorMode !== bar.key.mode))
        attrs += keyXml(writtenFifths, bar.key.mode);
      if (!prior || prior.meter.numerator !== bar.meter.numerator || prior.meter.denominator !== bar.meter.denominator)
        attrs += "<time><beats>" + bar.meter.numerator + "</beats><beat-type>" + bar.meter.denominator + "</beat-type></time>";
      if (first && part.staves.length > 1) attrs += "<staves>" + part.staves.length + "</staves><part-symbol>brace</part-symbol>";
      if (first) {
        attrs += part.staves.map((s, si) => '<clef number="' + (si + 1) + '">' + clefXml[s.clef] + "</clef>").join("");
        attrs += transposeXml(part);
      }
      if (rests.has(i)) attrs += "<measure-style><multiple-rest>" + rests.get(i) + "</multiple-rest></measure-style>";
      const partial = bar.durationTicks !== bar.meter.numerator * score.ticksPerBeat * 4 / bar.meter.denominator;
      result.push('<measure number="', String(bar.index + 1), partial ? '" implicit="yes">' : '">');
      if (attrs) result.push("<attributes>", attrs, "</attributes>");
      if (!drums) bar.keyChanges.forEach((change, ci) => {
        const tick = String(change.tick);
        result.push("<forward><duration>", tick, "</duration></forward><attributes>",
          keyXml(part.inlineFifths[i][ci].fifths, change.key.mode),
          "</attributes><backup><duration>", tick, "</duration></backup>");
      });
      for (const mark of bar.marks) result.push(markXml(mark, mark.tick - bar.startTick,
        score.view.kind === "part" ? writtenFifths : keyFifths(bar.key),
        score.view.kind === "part" ? part.transpose.chromatic : 0, index));
      result.push(musicXmlVoices(part.staves.map(s => s.measures[i]), drums ? {
        unpitched: true,
        pitchXml: n => {
          const { step, octave } = drumDisplayPitch(scoreDrum(n.pitch, part.settings.drumMap).position);
          return "<unpitched><display-step>" + step + "</display-step><display-octave>" + octave + "</display-octave></unpitched>";
        },
        notehead: n => drumHeads[scoreDrum(n.pitch, part.settings.drumMap).head],
        instrumentId: n => drumInstrument(id, n.pitch),
      } : {
        pitchXml: n => {
          if (n.octave < 0 || n.octave > maxXmlOctave) throw new RangeError("MusicXML cannot encode written octave " + n.octave);
          return "<pitch><step>" + n.step + "</step><alter>" + n.alter + "</alter><octave>" + n.octave + "</octave></pitch>";
        },
      }), "</measure>");
    });
    result.push("</part>");
  });
  return result.join("") + "</score-partwise>";
}
