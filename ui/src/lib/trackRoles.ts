import type { Track } from "../bridge/types";
import { leafPlugins } from "../plugins";

const ROLE_COLORS = {
  drums: "#ed9043",
  bass: "#85b750",
  vocals: "#d66b9d",
  instrument: "#5797dd",
  fx: "#9d78d3",
  group: "#d9b751",
  instrumentOutput: "#8099b8",
  audio: "#49af9f",
};
type Role = keyof typeof ROLE_COLORS;

const NAME_ROLES = [
  ["drums", /\b(?:drums?|drum[\s_-]?kit|kick|snare|claps?|hi[\s_-]?hats?|hats?|cymbals?|toms?|percs?|percussion|shakers?|rimshots?)\b|鼓组|鼓点|鼓机|底鼓|军鼓|踩镲|打击乐|鼓垫/i],
  ["vocals", /\b(?:vocals?|vox|voice|acapella|a cappella)\b|人声|主唱|歌声|旁白/i],
  ["bass", /\b(?:bass(?:line)?|808|subbass|sub bass)\b|贝斯|低音/i],
  ["fx", /\b(?:s?fx|effects?|risers?|sweeps?|whoosh(?:es)?|impacts?|transitions?|uplifters?|downlifters?|glitch)\b|音效|特效|转场|扫频/i],
] as const satisfies readonly [Role, RegExp][];

function roleFromName(name: string) {
  // Sample names commonly use underscores as word separators.
  const words = name.replaceAll("_", " ");
  return NAME_ROLES.find(([, pattern]) => pattern.test(words))?.[0];
}

function trackRole(track: Track): Role {
  if (track.kind === "return") return "fx";
  if (track.kind === "group") return "group";
  if (track.kind === "instrument_output") return "instrumentOutput";
  if (track.drumRack || leafPlugins(track.plugins).some((plugin) => plugin.drumRack
    || (plugin.type === "instrument" && /\b(?:drums?|drummer|battery|groove agent|beat scholar|drum ?rack)\b/i.test(plugin.name))))
    return "drums";

  const namedRole = roleFromName(track.name);
  if (namedRole) return namedRole;
  if (track.kind === "instrument") return "instrument";

  const counts = new Map<Role, number>();
  let audioClips = 0;
  for (const clip of track.clips) {
    if (clip.type !== "audio") continue;
    audioClips++;
    const fileName = clip.file?.split(/[/\\]/).at(-1) ?? "";
    const role = roleFromName(clip.name) ?? roleFromName(fileName);
    if (role) counts.set(role, (counts.get(role) ?? 0) + 1);
  }
  for (const [role, count] of counts) if (count > audioClips / 2) return role;
  return "audio";
}

export function automaticTrackColors(tracks: Track[]) {
  return tracks.flatMap((track) => {
    const color = ROLE_COLORS[trackRole(track)];
    return color === track.color.toLowerCase() ? [] : [{ trackId: track.id, color }];
  });
}
