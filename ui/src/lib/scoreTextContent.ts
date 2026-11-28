import type { ScorePageLayout, ScoreTrackSettings } from "../bridge/types";
import type { ScoreInstrument } from "./scoreInstruments";
import type { ScoreMark } from "./scoreModel";

export function scoreInstrumentNames(trackName: string, settings: Pick<ScoreTrackSettings, "name" | "abbreviation">,
  instrument: ScoreInstrument, mode: ScorePageLayout["instrumentNames"]) {
  const useTrack = (mode === "track" || instrument.id === "treble") && !!trackName;
  const useChinese = mode === "zh";
  const full = useChinese ? instrument.nameZh : instrument.name;
  const short = useChinese ? instrument.abbreviationZh : instrument.abbreviation;
  // Keep section numbers such as "Violin II" distinct in either language.
  const suffix = /^(?:\s+(?:[IVX]+|\d+)|[一二三四五六七八九十])$/;
  const matchingName = [instrument.name, instrument.nameZh].find(name => trackName.startsWith(name)
    && suffix.test(trackName.slice(name.length)));
  const section = matchingName ? trackName.slice(matchingName.length) : "";
  return { name: settings.name ?? (useTrack ? trackName : full + section),
    abbreviation: settings.abbreviation ?? (useTrack ? trackName : short + section) };
}

export function scoreHeaderText(layout: ScorePageLayout, partName?: string) {
  return [layout.title, [layout.subtitle, partName].filter(Boolean).join(" · "),
    [layout.composer, layout.arranger ? "Arr. " + layout.arranger : ""].filter(Boolean).join(" · ")];
}

export function scoreChordText(chord: Extract<ScoreMark, { kind: "chord" }>["chord"], transpose: number) {
  if (!transpose) return chord.symbol;
  const names = ["C", "C♯", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B"];
  const name = (pitch: number) => names[((pitch - transpose) % 12 + 12) % 12];
  const quality = chord.symbol.replace(/^[A-G][#b♯♭]?/, "").replace(/\/[A-G][#b♯♭]?$/, "");
  return name(chord.root) + quality + (chord.bass === null ? "" : "/" + name(chord.bass));
}

export function scoreTempoText(bpm: number, text?: string) {
  return (text ? text + " " : "") + "♩ = " + Math.round(bpm * 10) / 10;
}

export function scoreMarkText(mark: ScoreMark, transpose: number) {
  return mark.kind === "tempo" ? scoreTempoText(mark.bpm, mark.text)
    : mark.kind === "chord" ? scoreChordText(mark.chord, transpose) : mark.name;
}
