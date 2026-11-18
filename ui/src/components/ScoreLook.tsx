import { SCORE_PAPER, T, scoreColors, useTheme, type ScoreMode } from "../lib/theme";
import "./score.css";

const MODES: { id: ScoreMode; name: string; note: string }[] = [
  { id: "theme", name: "跟随主题", note: "换外观预设时一起变" },
  { id: "paper", name: "白纸", note: "米白纸面 · 黑色墨迹" },
  { id: "custom", name: "自定义", note: "自己选纸面和墨色" },
];

/** A tiny staff drawn in the given colours, so each choice previews itself. */
function Swatch({ paper, ink, dim, accent }: { paper: string; ink: string; dim: string; accent: string }) {
  return <svg className="score-look-sw" viewBox="0 0 64 34" aria-hidden="true" style={{ background: paper }}>
    {[9, 13, 17, 21, 25].map((y) => <line key={y} x1="4" x2="60" y1={y} y2={y} stroke={ink} strokeOpacity=".55" strokeWidth=".8" />)}
    <line x1="4" x2="4" y1="9" y2="25" stroke={ink} strokeWidth="1" />
    <line x1="60" x2="60" y1="9" y2="25" stroke={ink} strokeWidth="1" />
    <ellipse cx="18" cy="21" rx="3" ry="2.2" transform="rotate(-20 18 21)" fill={ink} /><line x1="20.8" x2="20.8" y1="20.5" y2="8" stroke={ink} strokeWidth=".9" />
    <ellipse cx="30" cy="15" rx="3" ry="2.2" transform="rotate(-20 30 15)" fill={accent} /><line x1="32.8" x2="32.8" y1="14.5" y2="3" stroke={accent} strokeWidth=".9" />
    <rect x="40" y="16" width="5" height="2" fill={dim} />
    <ellipse cx="52" cy="11" rx="3" ry="2.2" transform="rotate(-20 52 11)" fill={ink} /><line x1="49.2" x2="49.2" y1="11.5" y2="24" stroke={ink} strokeWidth=".9" />
  </svg>;
}

/** Score colour choice: follow the theme, classic white paper, or custom paper + ink. Used in Settings and the score toolbar. */
export function ScoreLookPicker({ compact }: { compact?: boolean }) {
  const look = useTheme((s) => s.score);
  const setScore = useTheme((s) => s.setScore);
  useTheme((s) => s.base); // re-render when the theme changes so "跟随主题" previews the live colours
  return <div className={"score-look" + (compact ? " compact" : "")}>
    <div className="score-look-modes" role="radiogroup" aria-label="乐谱配色">
      {MODES.map((m) => {
        const c = scoreColors(T, { ...look, mode: m.id, ...(m.id === "paper" ? SCORE_PAPER : {}) });
        const on = look.mode === m.id;
        return <button key={m.id} type="button" role="radio" aria-checked={on} className={"score-look-mode" + (on ? " on" : "")}
          onClick={() => setScore({ mode: m.id })}>
          <Swatch {...c} />
          <span className="nm">{m.name}</span>
          {!compact && <span className="nt">{m.note}</span>}
        </button>;
      })}
    </div>
    {look.mode === "custom" && <div className="score-look-custom">
      <label className="cpick"><input type="color" value={look.paper} onChange={(e) => setScore({ paper: e.target.value })} /><span>纸面</span></label>
      <label className="cpick"><input type="color" value={look.ink} onChange={(e) => setScore({ ink: e.target.value })} /><span>墨色</span></label>
      <button type="button" className="btn small" onClick={() => setScore({ paper: look.ink, ink: look.paper })} title="纸面和墨色互换">互换</button>
    </div>}
  </div>;
}
