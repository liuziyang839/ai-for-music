# Built-in device design system

The built-in devices (dynamics, spectral EQ, loudness meter, analyzer, sampler,
drum machine, vocal pitch editor) are part of the host, not third-party plugins.
They use the host's tokens and type, and add a small set of device-specific
tokens and components. Every built-in panel is built only from these parts.

## Principles

1. **One host, one look.** Same surfaces, type and accent as the arranger and
   mixer. No skeuomorphic hardware, no per-plugin colour themes.
2. **Show the sound, then the knobs.** Each device leads with a display that
   shows what it is doing (transfer curve, EQ curve, gain reduction, waveform,
   loudness history). Controls sit in labelled groups underneath.
3. **Direct manipulation first.** The display is also the main control surface:
   drag nodes, thresholds, markers and crossovers directly. Knobs mirror the
   same values for precision, automation and MIDI Learn.
4. **Same gestures everywhere.** Drag = coarse, Shift-drag = fine, double-click
   = default, wheel = step, right-click = automation / macro / MIDI Learn menu.
   One drag = one undo step.
5. **Quiet until it matters.** Neutral greys at rest, accent only on values the
   user is changing or the signal that is active; warnings use the host's
   semantic colours.

## Tokens (in addition to the host `:root` tokens)

| Token | Value | Use |
|---|---|---|
| `--dev-display` | `var(--inset)` | display backgrounds |
| `--dev-grid` | text at 6% | grid hairlines |
| `--dev-grid-strong` | text at 12% | 0 dB line, octave lines |
| `--dev-axis` | `var(--text-3)` | axis labels |
| `--dev-curve` | `var(--accent)` | primary curve / active value |
| `--dev-curve-fill` | accent at 14% | area under curve |
| `--dev-signal` | text at 22% | spectrum / waveform body |
| `--dev-signal-peak` | text at 45% | peak hold, waveform outline |
| `--dev-gr` | `#ffb347` | gain reduction |
| `--dev-ok` / `--dev-warn` / `--dev-over` | play green / cycle amber / rec red | meters, loudness target |
| `--band-1..8` | `#ff7a2f #f2c94c #7bd88f #3fc7c0 #4fb3ff #8f8cff #d77bff #ff6fa8` | EQ bands, multiband bands, drum pads, pitch blobs |

Band colours share one lightness so no band looks more important; band 1 is the
host accent.

## Type and spacing

| Role | Font | Size | Weight |
|---|---|---|---|
| Group label | `--font` | 10px | 600, `--text-3` |
| Control label | `--font` | 11px | 450, `--text-2` |
| Value | `--mono` | 11px | 500, `--text` |
| Readout (LUFS, GR, note) | `--mono` | 20px | 600 |
| Axis label | `--mono` | 9px | 450, `--dev-axis` |

Spacing is a 4 px grid: 4 inside controls, 8 between controls, 12 between
groups, 16 panel padding when floating. Radius 4 px (host `--r`), displays 6 px.

## Components (`ui/src/components/device/`)

- `DeviceLayout` - display slot + control groups; docked and floating sizes.
- `DeviceDisplay` - canvas host with HiDPI scaling, grid, axes, pointer capture.
- `ControlGroup` - titled column/row of controls.
- `DeviceKnob` - ring knob (S 28 / M 36 / L 48), unipolar or bipolar arc,
  label and value, wraps the host `Knob` gesture logic (live updates, undo,
  automation badge, MIDI Learn).
- `DeviceSlider` - vertical or horizontal trim using the same gesture logic.
- `Segmented` - segmented switch for choice parameters (replaces `<select>`).
- `Toggle` - on/off pill for boolean parameters.
- `LevelMeter` - peak + RMS bar with peak hold and dB scale.
- `GainReductionMeter` - top-down GR bar with numeric readout.
- `Readout` - big tabular number with unit and optional target colour.
- `FrequencyAxis` / `DbAxis` helpers - log frequency 20 Hz-20 kHz, dB ranges.

## Device layouts

| Device | Display | Groups |
|---|---|---|
| Limiter | input/output level + GR history; drag ceiling line | 增益 · 天花板 · 释放 · 检测 |
| Gate | level history with threshold + hysteresis band; drag threshold | 阈值 · 时间 · 侧链 |
| Saturator | transfer curve with live dot; drag drive | 曲线 · 驱动 · 输出 |
| Multiband | spectrum with draggable crossovers, per-band GR bars | per-band strip (下压/上压/增益/独奏/旁路) |
| Spectral EQ | big figure (Pro-Q style workflow): spectrum, per-band contours, summed curve, numbered nodes, note keyboard strip; click empty space to add (ghost point shows where), drag, wheel Q, Alt audition, right-click menu | floating band panel (‹ › band, type, slope, channel, freq/gain/Q, solo, remove; a strip under the figure when docked) · output rail (meter, gain) · bottom bar (phase, analyser source, freeze, match EQ) |
| Loudness | big M/S/I readouts, history graph, target | 目标 · 测量 |
| Analyzer | spectrum with peak hold | 显示 |
| Sampler | waveform with start/end/loop markers, ADSR graph | 播放 · 音量包络 · 滤波 · 力度 |
| Drum machine | pad grid + step lane | selected pad strip |
| Pitch editor | note blobs on piano grid (existing) | tool bar restyled with Segmented/DeviceKnob |
| Reverb | energy-time figure (early-reflection stems on a broken time axis, mid / bass / treble decay); decay-vs-frequency figure (drag: crossover x, bass multiplier y) | 空间（类型 · 大小 · 预延迟 · 早期反射 · 扩散） · 衰减（时间 · 高频 · 低频倍率 · 分频） · 湿声 · 输出（干湿比 · 闪避表 · 冻结） |

## Effect windows and the dock (2026-12-06)

- Every built-in effect (`.fx-device`) wears the Solarized-plastic look in the dock and in its window alike: plastic
  module, inset plate, paper figure displays, LCD readouts and meters (device.css, last block).
- The window is the device itself at its docked design width, zoomed as a whole: the corner grip scales everything
  (per-type scale in `afm.effectWindowScale.<type>`; double-click the grip to fit again), so a bigger window never
  leaves empty space and a smaller one never pushes a knob off its card. The device header is the drag handle.
- The design width is a minimum: an effect grows to `max-content` if its controls need more, so nothing clips.
- Selected states follow the shared `--sel-*` rule: a raised light key with bold ink text. No underline, no side bar,
  no coloured strip along the top of a card or display (a reduction edge is drawn only while reducing).
- Group contents sit centred in the height under the group title, so tall plates have no empty band.
