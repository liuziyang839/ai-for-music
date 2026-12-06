import { useEffect, useState } from "react";
import { create } from "zustand";
import type { MixAuditionState, MixGoal, MixParameterChange, MixPlanResponse, MixTrackRole, Track } from "../bridge/types";
import { backend, cmd, useStore } from "../store";
import { Group, Readout } from "./device/kit";
import "./mix-assistant.css";
import { Select } from "./Select";

const GOALS: [MixGoal, string, string][] = [
  ["balanced", "均衡通透", "频谱自然衔接，保留原始动态余量与空间层次"],
  ["vocal_focus", "人声突出", "优先为人声让出 1–5 kHz 临场度，抑制伴奏掩蔽"],
  ["bright", "明亮清晰", "适度提升高频空气感与瞬态清晰度，控制齿音刺耳感"],
  ["warm", "温暖饱满", "充实中低频厚度，平滑高频毛刺"],
  ["punchy", "紧凑有力", "强化底鼓与贝斯瞬态冲击力，收紧低频拖尾"],
  ["wide", "宽广空间", "拓展中高音立体声宽度，保持 120 Hz 以下单声道聚焦"],
];

const ROLE_OPTIONS: [MixTrackRole, string][] = [
  ["auto", "自动识别"],
  ["vocal", "主唱 / 人声"],
  ["kick", "底鼓 (Kick)"],
  ["snare", "军鼓 (Snare)"],
  ["drums", "套鼓 / 打击乐"],
  ["bass", "贝斯 / 808"],
  ["keys", "键盘 / 钢琴"],
  ["guitar", "吉他"],
  ["pad", "铺底 / 弦乐"],
  ["synth", "合成器 / 主奏"],
  ["fx", "音效 / 氛围"],
  ["bus", "编组母线"],
];

const BAND_LABELS = ["超低频\n20-60Hz", "低频\n60-160Hz", "中低频\n160-500Hz", "中频\n0.5-2kHz", "临场\n2-6kHz", "空气\n6-18kHz"];

const CATEGORY_LABELS: Record<string, string> = {
  polarity: "极性对齐",
  balance: "电平平衡",
  pan: "立体声像",
  cleanup: "低频清理",
  eq: "频谱与去掩蔽",
  resonance: "窄带去共振",
  dynamics: "动态控制",
  saturation: "谐波染色",
  space: "空间发送",
  master: "母带总线",
};

type JobPollStatus = {
  running: boolean;
  progress?: number;
  message?: string;
  elapsedSeconds?: number;
  result?: { ok: boolean; cancelled?: boolean; error?: string };
};

const panel = create<{ open: boolean; jobId?: string }>(() => ({ open: false }));

export function openMixAssistant() {
  panel.setState({ open: true });
}

export function closeMixAssistant() {
  void cmd("mix.audition_stop");
  panel.setState({ open: false });
}

function fmtSignedDb(v: number | undefined, digits = 1) {
  if (v === undefined || !Number.isFinite(v) || v <= -115) return "-∞";
  return `${v > 0 ? "+" : ""}${v.toFixed(digits)}`;
}

function isEditableMixTrack(t: Track) {
  if (t.kind === "vca" || t.kind === "return") return false;
  if (t.kind === "folder" && t.folderType === "organizational") return false;
  if (t.muted) return false;
  return t.kind === "group" || t.kind === "folder" || t.kind === "instrument_output" || t.clips.some((c) => !c.muted);
}

function selectableChanges(changes: MixParameterChange[]) {
  // Inserting a device or creating a return follows from selecting any of its settings or sends.
  return changes.filter((ch) => ch.actionKind !== "insert_builtin" && ch.actionKind !== "create_return");
}

export function MixAssistantTask({ jobId }: { jobId: string }) {
  const [status, setStatus] = useState<JobPollStatus>();
  useEffect(() => {
    let alive = true;
    let timer: ReturnType<typeof setTimeout>;
    async function poll() {
      try {
        const res = await backend.request<JobPollStatus>("jobs.get", { jobId });
        if (!alive || !res.ok || !res.result) return;
        setStatus(res.result);
        if (res.result.running) timer = setTimeout(poll, 220);
      } catch {
        // Ignore transient poll error in footer badge
      }
    }
    void poll();
    return () => { alive = false; clearTimeout(timer); };
  }, [jobId]);

  const pct = Math.round((status?.progress ?? 0) * 100);
  return (
    <span className="item job" role="status">
      <button className="btn flat small" onClick={openMixAssistant}>
        正在分析混音 {pct}%{status?.message ? ` · ${status.message}` : ""}
      </button>
      <button className="btn flat small" onClick={() => void backend.request("mix.cancel", { jobId })}>取消</button>
    </span>
  );
}

export function MixAssistantDialog() {
  const { open } = panel();
  const project = useStore((s) => s.session?.projectPath);
  return open ? <MixAssistantModal key={project || "default"} /> : null;
}

function MixAssistantModal() {
  const session = useStore((s) => s.session);
  const { jobId } = panel();

  const [goal, setGoal] = useState<MixGoal>("balanced");
  const [ceilingDbTp, setCeilingDbTp] = useState(-1.0);
  const [useTargetLufs, setUseTargetLufs] = useState(false);
  const [targetLufs, setTargetLufs] = useState(-14.0);
  const [refMode, setRefMode] = useState<"none" | "file" | "clip">("none");
  const [referencePath, setReferencePath] = useState("");
  const [referenceClipId, setReferenceClipId] = useState("");
  const [showRoles, setShowRoles] = useState(false);
  const [roles, setRoles] = useState<Record<string, MixTrackRole>>({});

  const [planState, setPlanState] = useState<MixPlanResponse>();
  const [status, setStatus] = useState<JobPollStatus>();
  const [selectedIds, setSelectedIds] = useState<Set<string>>(new Set());
  const [loudnessMatch, setLoudnessMatch] = useState(true);
  const [auditionOverride, setAuditionOverride] = useState<MixAuditionState | null>(null);
  const [blindMap, setBlindMap] = useState<{ X: "before" | "after"; Y: "before" | "after"; revealed: boolean } | null>(null);
  const [submitting, setSubmitting] = useState(false);
  const [error, setError] = useState("");
  const [notice, setNotice] = useState("");

  const activeTracks = (session?.tracks ?? []).filter(isEditableMixTrack);
  const audioClips = (session?.tracks ?? []).flatMap((t) =>
    t.clips.filter((c) => c.type === "audio" && !c.muted).map((c) => ({ id: c.id, label: `${t.name} · ${c.name}` }))
  );

  async function refreshPlan(requestedJobId?: string, resetSelection = false) {
    const res = await backend.request<MixPlanResponse>("mix.get_plan", requestedJobId ? { jobId: requestedJobId } : {});
    if (!res.ok || !res.result) {
      throw new Error(res.error || "无法读取智能混音方案");
    }
    setPlanState(res.result);
    if (res.result.audition !== undefined) setAuditionOverride(res.result.audition ?? null);
    if (res.result.available && res.result.plan && resetSelection) {
      const defaults = selectableChanges(res.result.plan.changes).map((c) => c.changeId);
      setSelectedIds(new Set(defaults));
    }
    return res.result;
  }

  useEffect(() => {
    let alive = true;
    const runningMixJob = session?.jobs.slice().reverse().find((j) => j.kind === "mix" && j.running);
    if (runningMixJob && runningMixJob.jobId !== jobId) {
      panel.setState({ jobId: runningMixJob.jobId });
    }
    void refreshPlan(jobId, !planState?.plan).catch((err) => {
      if (alive) setError(err instanceof Error ? err.message : String(err));
    });
    return () => { alive = false; };
  }, [session?.revision, session?.jobs?.length]);

  useEffect(() => {
    if (!jobId) return;
    let alive = true;
    let timer: ReturnType<typeof setTimeout>;
    async function poll() {
      try {
        const res = await backend.request<JobPollStatus>("jobs.get", { jobId });
        if (!alive) return;
        if (!res.ok || !res.result) throw new Error(res.error || "无法读取混音分析进度");
        setStatus(res.result);
        if (res.result.running) {
          timer = setTimeout(poll, 180);
        } else if (res.result.result?.ok) {
          await refreshPlan(jobId, true);
          if (alive) {
            setError("");
            setNotice("白盒混音与母带方案已生成，可先进行固定响度匹配 A/B 试听再选择性应用。");
          }
        } else if (res.result.result?.cancelled) {
          setNotice("已取消智能混音分析。");
        } else {
          setError(res.result.result?.error || "智能混音分析失败");
        }
      } catch (err) {
        if (alive) setError(err instanceof Error ? err.message : String(err));
      }
    }
    void poll();
    return () => { alive = false; clearTimeout(timer); };
  }, [jobId]);

  if (!session) return null;

  const busy = submitting || Boolean(jobId && (!status || status.running)) || Boolean(planState?.running);
  const plan = planState?.available ? planState.plan : undefined;
  const audition = auditionOverride ?? session.mixAudition ?? planState?.audition ?? null;
  const actionable = plan ? selectableChanges(plan.changes) : [];
  const canApply = Boolean(
    plan && !busy && !session.recording && !planState?.stale && !planState?.applied && selectedIds.size > 0
  );

  async function chooseReferenceFile() {
    const chosen = await backend.dialog("import_audio", "选择混音参考音频");
    if (chosen) {
      setRefMode("file");
      setReferencePath(chosen);
      setReferenceClipId("");
    }
  }

  async function startAnalyze() {
    if (busy) return;
    setSubmitting(true);
    setError("");
    setNotice("");
    setBlindMap(null);
    try {
      const roleOverrides: Record<string, string> = {};
      for (const [tid, role] of Object.entries(roles)) {
        if (role && role !== "auto") roleOverrides[tid] = role;
      }
      const params: Record<string, unknown> = {
        goal,
        ceilingDbTp: Math.max(-6.0, Math.min(-0.1, Number(ceilingDbTp) || -1.0)),
      };
      if (useTargetLufs) params.targetLoudnessLufs = Math.max(-30.0, Math.min(-5.0, Number(targetLufs) || -14.0));
      if (Object.keys(roleOverrides).length > 0) params.roles = roleOverrides;
      if (refMode === "file" && referencePath.trim()) params.referencePath = referencePath.trim();
      if (refMode === "clip" && referenceClipId) params.referenceClipId = referenceClipId;

      const res = await backend.request<{ jobId: string }>("mix.analyze", params);
      if (!res.ok || !res.result) throw new Error(res.error || "无法启动智能混音分析");
      setStatus({ running: true, progress: 0.01, message: "正在准备离线分轨渲染…" });
      panel.setState({ jobId: res.result.jobId });
    } catch (err) {
      setError(err instanceof Error ? err.message : String(err));
    } finally {
      setSubmitting(false);
    }
  }

  async function cancelAnalyze() {
    const activeId = jobId || planState?.jobId;
    if (!activeId) return;
    const res = await backend.request("mix.cancel", { jobId: activeId });
    if (!res.ok) setError(res.error || "取消分析失败");
  }

  async function switchAudition(mode: "before" | "after" | "reference" | "off", nextMatch = loudnessMatch) {
    setError("");
    if (mode === "off") {
      await cmd("mix.audition_stop");
      setAuditionOverride(null);
      return;
    }
    const activeJobId = planState?.jobId || jobId;
    const res = await cmd<MixAuditionState>("mix.audition", {
      ...(activeJobId ? { jobId: activeJobId } : {}),
      mode,
      loudnessMatch: nextMatch,
    });
    if (res) setAuditionOverride(res);
  }

  function startBlindTest() {
    const flip = Math.random() >= 0.5;
    const next = {
      X: (flip ? "after" : "before") as "before" | "after",
      Y: (flip ? "before" : "after") as "before" | "after",
      revealed: false,
    };
    setBlindMap(next);
    void switchAudition(next.X, true);
    setLoudnessMatch(true);
  }

  function toggleChange(id: string) {
    setSelectedIds((prev) => {
      const next = new Set(prev);
      if (next.has(id)) next.delete(id);
      else next.add(id);
      return next;
    });
  }

  function selectOnlyGainPanPolarity() {
    if (!plan) return;
    const basic = actionable
      .filter((c) => c.actionKind === "track_gain" || c.actionKind === "track_pan" || c.actionKind === "track_polarity")
      .map((c) => c.changeId);
    setSelectedIds(new Set(basic));
  }

  async function applySelected() {
    if (!plan || !planState?.jobId) return;
    setSubmitting(true);
    setError("");
    try {
      const changeIds = actionable.filter((c) => selectedIds.has(c.changeId)).map((c) => c.changeId);
      const res = await cmd<{ appliedChanges: number }>(
        "mix.apply",
        { jobId: planState.jobId, changeIds },
        planState.currentRevision ?? session?.revision
      );
      if (res) {
        setAuditionOverride(null);
        setNotice(`已应用 ${res.appliedChanges} 项白盒混音建议（支持 Ctrl+Z 单步撤销）。`);
        await refreshPlan(planState.jobId, false);
      } else {
        setError("应用混音建议失败，请检查工程状态或重新分析");
      }
    } finally {
      setSubmitting(false);
    }
  }

  async function undoApplied() {
    const ok = await cmd("edit.undo");
    if (ok) {
      setNotice("已撤销上一步操作。");
      await refreshPlan(planState?.jobId, false);
    }
  }

  const goalHint = GOALS.find(([id]) => id === goal)?.[2] ?? "";

  return (
    <div className="modal-back">
      <section className="modal mix-assistant" role="dialog" aria-modal="true" aria-label="AI 混音与母带助手">
        <div className="phead">
          <span className="title">AI 混音与母带助手 · 白盒可解释求解器</span>
          <button className="btn small" onClick={closeMixAssistant}>关闭</button>
        </div>

        <div className="mix-assistant-body">
          <div className="mix-config-grid">
            <Group title="混音风格目标">
              <div className="dev-seg" role="group" aria-label="混音风格目标">
                {GOALS.map(([id, label]) => (
                  <button key={id} type="button" disabled={busy} aria-pressed={goal === id} onClick={() => setGoal(id)}>
                    {label}
                  </button>
                ))}
              </div>
              <small>{goalHint}</small>
            </Group>

            <Group title="母带上限与参考曲">
              <div className="mix-inline-fields">
                <label>
                  真峰值上限
                  <input
                    type="number"
                    aria-label="真峰值上限"
                    min={-6.0}
                    max={-0.1}
                    step={0.1}
                    disabled={busy}
                    value={ceilingDbTp}
                    onChange={(e) => setCeilingDbTp(e.currentTarget.valueAsNumber)}
                    style={{ width: 64 }}
                  />
                  dBTP
                </label>
                <button
                  type="button"
                  className="dev-toggle"
                  disabled={busy}
                  aria-pressed={useTargetLufs}
                  onClick={() => setUseTargetLufs(!useTargetLufs)}
                >
                  指定目标响度
                </button>
                {useTargetLufs && (
                  <label>
                    <input
                      type="number"
                      aria-label="目标综合响度"
                      min={-30}
                      max={-5}
                      step={0.5}
                      disabled={busy}
                      value={targetLufs}
                      onChange={(e) => setTargetLufs(e.currentTarget.valueAsNumber)}
                      style={{ width: 64 }}
                    />
                    LUFS
                  </label>
                )}
              </div>

              <div className="mix-inline-fields" style={{ marginTop: 6 }}>
                <label>
                  参考源
                  <Select
                    aria-label="参考音频来源"
                    disabled={busy}
                    value={refMode}
                    onChange={(e) => setRefMode(e.currentTarget.value as "none" | "file" | "clip")}
                  >
                    <option value="none">不使用参考曲（按风格目标求解）</option>
                    <option value="file">外部参考音频文件</option>
                    {audioClips.length > 0 && <option value="clip">工程内音频片段</option>}
                  </Select>
                </label>
                {refMode === "file" && (
                  <>
                    <button type="button" className="btn small" disabled={busy || !backend.native} onClick={() => void chooseReferenceFile()}>
                      选择音频…
                    </button>
                    <small title={referencePath}>
                      {referencePath ? referencePath.split(/[\\/]/).pop() : "尚未选择文件"}
                    </small>
                  </>
                )}
                {refMode === "clip" && (
                  <Select
                    aria-label="参考音频片段"
                    disabled={busy}
                    value={referenceClipId}
                    onChange={(e) => setReferenceClipId(e.currentTarget.value)}
                  >
                    <option value="">请选择音频片段…</option>
                    {audioClips.map((c) => <option key={c.id} value={c.id}>{c.label}</option>)}
                  </Select>
                )}
              </div>
            </Group>
          </div>

          <Group title="分轨角色与分析启动">
            <div className="mix-actions-bar">
              <button
                type="button"
                className="btn on"
                disabled={!backend.native || busy || !!session.recording || activeTracks.length === 0}
                onClick={() => void startAnalyze()}
              >
                开始智能分析 ({activeTracks.length} 轨)
              </button>
              {busy && (
                <button type="button" className="btn" onClick={() => void cancelAnalyze()}>
                  取消分析
                </button>
              )}
              <button type="button" className="btn small" disabled={busy} onClick={() => setShowRoles(!showRoles)}>
                {showRoles ? "收起轨道角色确认" : "轨道角色确认（可选）"}
              </button>
              {busy && (
                <>
                  <progress aria-label="智能混音分析进度" max={1} value={status?.progress ?? planState?.progress ?? 0.02} />
                  <small role="status">{status?.message || planState?.message || "正在分析混音…"}</small>
                </>
              )}
            </div>

            {showRoles && (
              <div className="mix-role-grid">
                {activeTracks.map((t) => (
                  <div key={t.id} className="mix-role-row">
                    <span className="tname" title={t.name}>
                      <i className="mix-role-dot" style={{ background: t.color }} />
                      {t.name}
                    </span>
                    <Select
                      aria-label={`${t.name} 角色`}
                      disabled={busy}
                      value={roles[t.id] ?? "auto"}
                      onChange={(e) => setRoles({ ...roles, [t.id]: e.currentTarget.value as MixTrackRole })}
                    >
                      {ROLE_OPTIONS.map(([val, label]) => <option key={val} value={val}>{label}</option>)}
                    </Select>
                  </div>
                ))}
              </div>
            )}
          </Group>

          {error && <div className="mix-banner error" role="alert"><span>{error}</span></div>}
          {notice && !error && <div className="mix-banner ok" role="status"><span>{notice}</span></div>}

          {plan && planState?.stale && (
            <div className="mix-banner warn" role="status">
              <span>{planState.staleReason || "工程在分析后已发生改动，当前方案已过期，请重新分析后再应用。"}</span>
              <div className="mix-inline-fields">
                {session.canUndo && (
                  <button type="button" className="btn small" onClick={() => void undoApplied()}>
                    撤销上一步
                  </button>
                )}
                <button type="button" className="btn small on" disabled={busy} onClick={() => void startAnalyze()}>
                  重新分析当前工程
                </button>
              </div>
            </div>
          )}

          {plan && (
            <>
              {plan.arrangementMismatchWarning && (
                <div className="mix-banner warn" role="alert">
                  <span>⚠ 参考曲编曲差异提示：{plan.arrangementMismatchReason}（已自动切换为保守松弛对齐，防止过度均衡失真）</span>
                </div>
              )}

              <Group title="固定响度匹配 A/B 试听与盲听对比">
                <div className="mix-audition-box">
                  <div className="mix-actions-bar">
                    {!blindMap ? (
                      <div className="dev-seg" role="group" aria-label="A/B 试听切换">
                        <button
                          type="button"
                          aria-pressed={Boolean(audition?.playing && audition.mode === "before")}
                          onClick={() => void switchAudition("before")}
                        >
                          A 原版混音
                        </button>
                        <button
                          type="button"
                          aria-pressed={Boolean(audition?.playing && audition.mode === "after")}
                          onClick={() => void switchAudition("after")}
                        >
                          B 混音方案
                        </button>
                        {plan.hasReference && (
                          <button
                            type="button"
                            aria-pressed={Boolean(audition?.playing && audition.mode === "reference")}
                            onClick={() => void switchAudition("reference")}
                          >
                            参考曲 ({plan.referenceName || "Ref"})
                          </button>
                        )}
                      </div>
                    ) : (
                      <div className="dev-seg" role="group" aria-label="X/Y 盲听切换">
                        <button
                          type="button"
                          aria-pressed={Boolean(audition?.playing && audition.mode === blindMap.X)}
                          onClick={() => void switchAudition(blindMap.X, true)}
                        >
                          盲听 X{blindMap.revealed ? `（${blindMap.X === "after" ? "混音方案" : "原版"}）` : ""}
                        </button>
                        <button
                          type="button"
                          aria-pressed={Boolean(audition?.playing && audition.mode === blindMap.Y)}
                          onClick={() => void switchAudition(blindMap.Y, true)}
                        >
                          盲听 Y{blindMap.revealed ? `（${blindMap.Y === "after" ? "混音方案" : "原版"}）` : ""}
                        </button>
                      </div>
                    )}

                    {audition?.playing && (
                      <button type="button" className="btn small" onClick={() => void switchAudition("off")}>
                        停止试听
                      </button>
                    )}

                    <button
                      type="button"
                      className="dev-toggle"
                      aria-pressed={loudnessMatch}
                      disabled={Boolean(blindMap && !blindMap.revealed)}
                      onClick={() => {
                        const next = !loudnessMatch;
                        setLoudnessMatch(next);
                        if (audition?.playing && audition.mode !== "off") void switchAudition(audition.mode, next);
                      }}
                    >
                      固定响度匹配
                    </button>

                    {!blindMap ? (
                      <button type="button" className="btn small" onClick={startBlindTest}>
                        开启盲听 X/Y
                      </button>
                    ) : (
                      <>
                        {!blindMap.revealed && (
                          <button
                            type="button"
                            className="btn small"
                            onClick={() => setBlindMap({ ...blindMap, revealed: true })}
                          >
                            揭晓 X/Y 身份
                          </button>
                        )}
                        <button type="button" className="btn small" onClick={() => setBlindMap(null)}>
                          退出盲听
                        </button>
                      </>
                    )}
                  </div>

                  <small>
                    匹配基准响度 {plan.audition.matchedLufs.toFixed(1)} LUFS（防削波余量衰减 {fmtSignedDb(plan.audition.commonHeadroomTrimDb)} dB · 15 ms 采样同步交叉淡化）
                    {audition?.playing ? ` · 当前补偿 ${fmtSignedDb(audition.appliedGainDb)} dB` : ""}
                  </small>
                </div>
              </Group>

              <Group title={`总线声学指标对比 · 目标「${plan.goalLabel}」`}>
                <div className="dev-row">
                  <Readout
                    label="综合响度"
                    value={`${fmtSignedDb(plan.beforeMaster.integratedLufs)} → ${fmtSignedDb(plan.afterMaster.integratedLufs)}`}
                    unit="LUFS"
                  />
                  <Readout
                    label="真峰值"
                    value={`${fmtSignedDb(plan.beforeMaster.truePeakDbTp)} → ${fmtSignedDb(plan.afterMaster.truePeakDbTp)}`}
                    unit="dBTP"
                    tone={plan.afterMaster.truePeakDbTp <= ceilingDbTp + 0.1 ? "ok" : "warn"}
                  />
                  <Readout
                    label="响度范围 LRA"
                    value={`${plan.beforeMaster.lraLu.toFixed(1)} → ${plan.afterMaster.lraLu.toFixed(1)}`}
                    unit="LU"
                  />
                  <Readout
                    label="峰值响度比 PLR"
                    value={`${plan.beforeMaster.plrDb.toFixed(1)} → ${plan.afterMaster.plrDb.toFixed(1)}`}
                    unit="dB"
                  />
                  <Readout
                    label="低频单声道相关"
                    value={`${plan.beforeMaster.lowMonoCorrelation.toFixed(2)} → ${plan.afterMaster.lowMonoCorrelation.toFixed(2)}`}
                    tone={plan.afterMaster.lowMonoCorrelation >= 0.65 ? "ok" : "warn"}
                  />
                  <Readout
                    label="限制器最大衰减"
                    value={plan.limiterMaxReductionDb.toFixed(1)}
                    unit="dB"
                    tone={plan.limiterMaxReductionDb <= 4.5 ? "ok" : "warn"}
                  />
                </div>

                <div className="mix-inline-fields" style={{ marginTop: 4 }}>
                  <span className={"mix-badge " + (plan.holdoutImprovedOrNeutral ? "ok" : "warn")}>
                    {plan.holdoutImprovedOrNeutral ? "✓ 留出段泛化校验通过" : "已按留出段保守剪枝"}
                  </span>
                  <small>
                    拟合段代价 {plan.fitBeforeObjective.total.toFixed(2)} → {plan.fitAfterObjective.total.toFixed(2)} ·
                    留出段代价 {plan.holdoutBeforeObjective.total.toFixed(2)} → {plan.holdoutAfterObjective.total.toFixed(2)} ·
                    评估候选 {plan.candidateEvaluations} 组
                    {plan.pruned.length > 0 ? ` · 自动剔除 ${plan.pruned.length} 项过拟合微调` : ""}
                  </small>
                </div>

                <div className="mix-spectrum-grid" aria-label="六频段能量对比">
                  {BAND_LABELS.map((name, i) => {
                    const bRel = plan.beforeMaster.bandRelDb?.[i] ?? -18;
                    const aRel = plan.afterMaster.bandRelDb?.[i] ?? -18;
                    const rRel = plan.referenceMetrics?.bandRelDb?.[i] ?? -18;
                    const toH = (v: number) => `${Math.round(Math.max(6, Math.min(100, ((v + 26) / 30) * 100)))}%`;
                    const delta = aRel - bRel;
                    return (
                      <div key={name} className="mix-band-col">
                        <span style={{ whiteSpace: "pre-line", color: "var(--text-2)" }}>{name}</span>
                        <div className="mix-band-bars">
                          <div className="mix-band-bar before" style={{ height: toH(bRel) }} title={`原混音相对能量 ${fmtSignedDb(bRel)} dB`} />
                          <div className="mix-band-bar after" style={{ height: toH(aRel) }} title={`方案后相对能量 ${fmtSignedDb(aRel)} dB`} />
                          {plan.hasReference && (
                            <div className="mix-band-bar ref" style={{ height: toH(rRel) }} title={`参考曲相对能量 ${fmtSignedDb(rRel)} dB`} />
                          )}
                        </div>
                        <small>{delta >= 0 ? `+${delta.toFixed(1)}` : delta.toFixed(1)} dB</small>
                      </div>
                    );
                  })}
                </div>
              </Group>

              {(plan.lowEndPhaseReports.length > 0 || plan.maskingConflicts.length > 0 || plan.warnings.length > 0) && (
                <Group title="声学诊断摘要（相位对齐 · 方向性掩蔽 · 共振检测）">
                  <div className="mix-diag-list">
                    {plan.lowEndPhaseReports.map((lp) => (
                      <div key={lp.anchorTrackId + ":" + lp.targetTrackId} className="mix-diag-card">
                        <div className="mix-diag-head">
                          <span>低频相位诊断：{lp.anchorTrackName} ↔ {lp.targetTrackName}</span>
                          <span className={"mix-badge " + (lp.recommendPolarityFlip ? "warn" : "ok")}>
                            {lp.recommendPolarityFlip
                              ? `建议反相 180°（低频恢复 +${lp.polarityFlipGainDb.toFixed(1)} dB）`
                              : `相关性 ${lp.zeroLagCorrelation.toFixed(2)}`}
                          </span>
                        </div>
                        <small>{lp.summary}</small>
                      </div>
                    ))}

                    {plan.maskingConflicts.slice(0, 6).map((mc, idx) => (
                      <div key={`${mc.maskerTrackId}-${mc.maskedTrackId}-${idx}`} className="mix-diag-card">
                        <div className="mix-diag-head">
                          <span>频谱掩蔽：{mc.maskerTrackName} → {mc.maskedTrackName}（约 {Math.round(mc.centerFrequencyHz)} Hz）</span>
                          <span className="mix-badge warn">
                            强度 {Math.round(mc.severity * 100)}% · {mc.dynamicConflict ? "瞬态动态冲突" : "持续频段重叠"}
                          </span>
                        </div>
                        <small>{mc.summary}</small>
                      </div>
                    ))}

                    {plan.tracks.some((tr) => tr.before.resonances?.length > 0) && (
                      <div className="mix-diag-card">
                        <div className="mix-diag-head">
                          <span>分轨角色与持续窄带共振</span>
                          <span className="mix-badge">仅抑制全曲持续尖峰，保护音高旋律基频</span>
                        </div>
                        <small>
                          {plan.tracks
                            .map((tr) => {
                              const resText = tr.before.resonances?.length
                                ? `（共振 ${tr.before.resonances.map((r) => `${Math.round(r.frequencyHz)} Hz`).join(" / ")}）`
                                : "";
                              return `${tr.trackName}：${tr.roleLabel}${resText}`;
                            })
                            .join(" ； ")}
                        </small>
                      </div>
                    )}

                    {plan.warnings.map((w, i) => (
                      <div key={i} className="mix-diag-card">
                        <small>提示：{w}</small>
                      </div>
                    ))}
                  </div>
                </Group>
              )}

              <Group title={`可解释参数修改建议（已选 ${selectedIds.size} / ${actionable.length} 项）`}>
                {actionable.length === 0 ? (
                  <small>当前工程电平与频谱平衡良好，无需额外修改。</small>
                ) : (
                  <>
                    <div className="mix-actions-bar" style={{ marginBottom: 6 }}>
                      <button
                        type="button"
                        className="btn small"
                        onClick={() => setSelectedIds(new Set(actionable.map((c) => c.changeId)))}
                      >
                        全选 ({actionable.length})
                      </button>
                      <button type="button" className="btn small" onClick={selectOnlyGainPanPolarity}>
                        仅增益、声像与极性
                      </button>
                      <button type="button" className="btn small" onClick={() => setSelectedIds(new Set())}>
                        清空选择
                      </button>
                    </div>

                    <div className="mix-changes-wrap">
                      <table className="mix-changes-table" aria-label="混音参数建议列表">
                        <thead>
                          <tr>
                            <th style={{ width: 32 }}>选</th>
                            <th>轨道</th>
                            <th>类别</th>
                            <th>参数</th>
                            <th>调整范围</th>
                            <th>置信度</th>
                            <th>声学依据</th>
                          </tr>
                        </thead>
                        <tbody>
                          {actionable.map((ch) => {
                            const checked = selectedIds.has(ch.changeId);
                            return (
                              <tr key={ch.changeId}>
                                <td>
                                  <input
                                    type="checkbox"
                                    aria-label={`选择 ${ch.trackName} ${ch.parameterName}`}
                                    checked={checked}
                                    disabled={Boolean(planState?.stale || planState?.applied)}
                                    onChange={() => toggleChange(ch.changeId)}
                                  />
                                </td>
                                <td><strong>{ch.trackName}</strong></td>
                                <td><span className="mix-badge">{CATEGORY_LABELS[ch.category] || ch.category}</span></td>
                                <td>{ch.parameterName}</td>
                                <td className="mix-change-val">
                                  <span>{ch.beforeText}</span>
                                  <span className="mix-change-arrow">→</span>
                                  <strong>{ch.afterText}</strong>
                                </td>
                                <td>{Math.round(ch.confidence * 100)}%</td>
                                <td><small>{ch.evidence}</small></td>
                              </tr>
                            );
                          })}
                        </tbody>
                      </table>
                    </div>
                  </>
                )}

                <div className="mix-footer">
                  <div className="mix-inline-fields">
                    <button type="button" className="btn" onClick={closeMixAssistant}>
                      原版更好（不改动并关闭）
                    </button>
                    {session.canUndo && (
                      <button type="button" className="btn" disabled={busy} onClick={() => void undoApplied()}>
                        撤销上一步
                      </button>
                    )}
                  </div>
                  <button
                    type="button"
                    className="btn on"
                    disabled={!canApply}
                    onClick={() => void applySelected()}
                  >
                    应用选中建议 ({selectedIds.size} 项 · 一步可撤销)
                  </button>
                </div>
              </Group>
            </>
          )}
        </div>
      </section>
    </div>
  );
}
