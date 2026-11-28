import type { Backend, SaveScoreBatchResult, SaveTextResult, ScoreExportFile } from "../bridge/types";
import { createScorePageEngine, getScoreTracks } from "./scorePages";
import type { ScorePages } from "./scorePages";
import { buildProjectScore } from "./scoreModel";
import type { ProjectScore, ScoreBuildOptions, ScoreSession, ScoreView } from "./scoreModel";
import { projectScoreToMusicXml } from "./scoreMusicXml";
import { scorePagesToPdf } from "./scorePdf";
import { prepareScoreGlyphs } from "./scoreFonts";
import { scoreInstrumentNames } from "./scoreTextContent";

export { projectScoreToMusicXml, scorePagesToPdf };
export type ScoreExportFormat = "musicxml" | "pdf";
const partName = (score: ProjectScore) => {
  const part = score.parts[0];
  return part ? scoreInstrumentNames(part.trackName, part.settings, part.instrument, score.layout.instrumentNames).name : "Part";
};

function toBase64(bytes: Uint8Array) {
  let raw = "";
  for (let i = 0; i < bytes.length; i += 32768)
    raw += String.fromCharCode(...bytes.subarray(i, i + 32768));
  return btoa(raw);
}

export async function saveScorePages(backend: Backend, pages: ScorePages, format: ScoreExportFormat, suggestedName?: string) {
  const { score } = pages;
  const name = suggestedName ?? (score.view.kind === "part"
    ? (score.layout.title || "Score") + " - " + partName(score) : score.layout.title || "Score");
  return format === "musicxml"
    ? backend.request<SaveTextResult>("file.save_text", { suggestedName: name.slice(0, 180), extension: "musicxml", text: projectScoreToMusicXml(score) })
    : backend.request<SaveTextResult>("file.save_binary", { suggestedName: name.slice(0, 180), extension: "pdf", base64: toBase64(scorePagesToPdf(pages)) });
}

/** Export the full score and every included track in score order with one directory chooser. */
export async function saveScoreSet(backend: Backend, session: ScoreSession, format: ScoreExportFormat, options: Omit<ScoreBuildOptions, "view"> = {}) {
  const views: ScoreView[] = [{ kind: "score" }, ...getScoreTracks(session, options.settings)
    .filter(t => t.settings.included).map(({ track }) => ({ kind: "part", trackId: track.id } as const))];
  const engine = format === "pdf" ? createScorePageEngine() : undefined;
  if (engine && backend.native) await prepareScoreGlyphs(backend, session, options.settings, views);
  const files: ScoreExportFile[] = views.map(view => {
    const pages = engine?.build(session, { ...options, view });
    const score = pages?.score ?? buildProjectScore(session, { ...options, view });
    const title = score.layout.title || session.projectName || "Score";
    const suggestedName = (view.kind === "score" ? title : title + " - " + partName(score)).slice(0, 180);
    return pages ? { suggestedName, extension: "pdf", base64: toBase64(scorePagesToPdf(pages)) }
      : { suggestedName, extension: "musicxml", text: projectScoreToMusicXml(score) };
  });
  return backend.request<SaveScoreBatchResult>("file.save_score_batch", { files });
}
