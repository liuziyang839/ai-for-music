"""Offline acceptance for the multisample player (afm_multisample: SFZ + SF2).

Renders the production MultisampleEngine through the AFMBuiltinDSPTest fixture
(build with scripts/build.ps1 -BuiltinTests). The test writes its own WAV, FLAC,
SFZ and SF2 files, so no sample library is needed and no audio/MIDI device is
opened. Expected values come from theory: equal temperament and sample-rate
ratios, the velocity law gain = (v/127)^2, the SFZ/SF2 definitions of the
envelope (linear attack, 100 dB per decay/release time), Butterworth/SVF filter
responses (|H(fc)| = Q), SF2 unit conversions (timecents, centibels), exact
loop arithmetic - never from the engine's own output.

    python tests/test_builtin_multisample.py              # all groups
    python tests/test_builtin_multisample.py --only pitch,loops
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import traceback
import uuid
import wave

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / '.tools/python'))
import numpy as np

FIXTURE = ROOT / 'build/AFMBuiltinDSPTest_artefacts/Release/AFMBuiltinDSPTest.exe'
RATE = 48000
FLAT = {'gain': 0}   # unity output gain; the default is -3 dB


# ---------------- files ----------------
def write_wav(path: Path, data, rate=RATE, bits=24, loop=None, root=None):
    """PCM WAV (mono or stereo float data in -1..1); optional smpl chunk with one loop (inclusive end) and unity note."""
    data = np.asarray(data, dtype=np.float64)
    if data.ndim == 1:
        data = data[:, None]
    scale = 2 ** (bits - 1) - 1
    ints = np.clip(np.round(data * scale), -scale - 1, scale).astype(np.int64)
    if bits == 16:
        raw = ints.astype('<i2').tobytes()
    else:
        flat = ints.reshape(-1)
        b = np.empty((flat.size, 3), dtype=np.uint8)
        u = flat & 0xFFFFFF
        b[:, 0], b[:, 1], b[:, 2] = u & 0xFF, (u >> 8) & 0xFF, (u >> 16) & 0xFF
        raw = b.tobytes()
    with wave.open(str(path), 'wb') as w:
        w.setnchannels(data.shape[1]); w.setsampwidth(bits // 8); w.setframerate(rate); w.writeframes(raw)
    if loop is not None or root is not None:
        loops = [loop] if loop is not None else []
        chunk = struct.pack('<9I', 0, 0, int(1e9 / rate), root if root is not None else 60, 0, 0, 0, len(loops), 0)
        for start, end in loops:
            chunk += struct.pack('<6I', 0, 0, start, end, 0, 0)
        body = path.read_bytes() + b'smpl' + struct.pack('<I', len(chunk)) + chunk
        body = body[:4] + struct.pack('<I', len(body) - 8) + body[8:]
        path.write_bytes(body)
    return path


def sine(freq, seconds, rate=RATE, amp=.5, phase=0.0):
    t = np.arange(int(round(seconds * rate))) / rate
    return amp * np.sin(2 * np.pi * freq * t + phase)


def write_sf2(path: Path, samples, instruments, presets, name='Test'):
    """Minimal SoundFont 2.01 writer. samples: dicts(name, data int16, rate, root, correction, loop=(start, end_exclusive));
    instruments: dicts(name, zones=[[(gen, amount), ...]]); presets: dicts(name, preset, bank, zones). Range generators take (lo, hi)."""
    def gen_bytes(zone):
        order = sorted(zone, key=lambda g: (0 if g[0] == 43 else 1 if g[0] == 44 else 3 if g[0] in (41, 53) else 2))
        out = b''
        for op, amount in order:
            if isinstance(amount, tuple):
                out += struct.pack('<HBB', op, amount[0], amount[1])
            else:
                out += struct.pack('<Hh' if amount < 32768 else '<HH', op, amount)
        return out, len(order)

    def chunk(cid, data):
        return cid + struct.pack('<I', len(data)) + data + (b'\0' if len(data) % 2 else b'')

    def lst(kind, data):
        return chunk(b'LIST', kind + data)

    smpl, headers = b'', b''
    position = 0
    for s in samples:
        data = np.asarray(s['data'], dtype='<i2')
        start, end = position, position + len(data)
        ls, le = s.get('loop', (0, 0))
        headers += struct.pack('<20s5IBbHH', s['name'].encode()[:20], start, end, start + ls, start + le, s['rate'], s['root'],
                               s.get('correction', 0), 0, 1)
        smpl += data.tobytes() + b'\0' * 92
        position = end + 46
    headers += struct.pack('<20s5IBbHH', b'EOS', 0, 0, 0, 0, 0, 0, 0, 0, 0)

    def hydra(entries, header_fmt, bag_id, gen_id, mod_id, name_of):
        records, bags, gens = b'', b'', b''
        bag_index = gen_index = 0
        for entry in entries:
            records += name_of(entry, bag_index)
            for zone in entry['zones']:
                data, count = gen_bytes(zone)
                bags += struct.pack('<HH', gen_index, 0)
                gens += data
                gen_index += count
                bag_index += 1
        return records, bags + struct.pack('<HH', gen_index, 0), gens + struct.pack('<HH', 0, 0), b'\0' * 10

    phdr, pbag, pgen, pmod = hydra(presets, None, None, None, None,
                                   lambda p, bag: struct.pack('<20sHHHIII', p['name'].encode()[:20], p['preset'], p['bank'], bag, 0, 0, 0))
    phdr += struct.pack('<20sHHHIII', b'EOP', 0, 0, sum(len(p['zones']) for p in presets), 0, 0, 0)
    inst, ibag, igen, imod = hydra(instruments, None, None, None, None,
                                   lambda i, bag: struct.pack('<20sH', i['name'].encode()[:20], bag))
    inst += struct.pack('<20sH', b'EOI', sum(len(i['zones']) for i in instruments))
    info = lst(b'INFO', chunk(b'ifil', struct.pack('<HH', 2, 1)) + chunk(b'isng', b'EMU8000\0') + chunk(b'INAM', name.encode() + b'\0'))
    sdta = lst(b'sdta', chunk(b'smpl', smpl))
    pdta = lst(b'pdta', chunk(b'phdr', phdr) + chunk(b'pbag', pbag) + chunk(b'pmod', pmod) + chunk(b'pgen', pgen)
               + chunk(b'inst', inst) + chunk(b'ibag', ibag) + chunk(b'imod', imod) + chunk(b'igen', igen) + chunk(b'shdr', headers))
    body = b'sfbk' + info + sdta + pdta
    path.write_bytes(b'RIFF' + struct.pack('<I', len(body)) + body)
    return path


# ---------------- fixture ----------------
class Player:
    def __init__(self):
        assert FIXTURE.is_file(), 'Build with scripts/build.ps1 -BuiltinTests'
        self.directory = ROOT / '.runtime' / ('builtin-multisample-' + uuid.uuid4().hex[:8])
        self.directory.mkdir(parents=True)
        self.index = 0

    def path(self, name):
        return self.directory / name

    def sfz(self, name, text):
        p = self.directory / name
        p.write_text(text, encoding='utf8')
        return p

    def call(self, request, expect_ok=True):
        self.index += 1
        prefix = self.directory / f'request-{self.index}'
        prefix.with_suffix('.json').write_text(json.dumps(request, ensure_ascii=False), encoding='utf8')
        result = subprocess.run([str(FIXTURE), str(prefix.with_suffix('.json'))], cwd=ROOT, capture_output=True, text=True,
                                encoding='utf8', timeout=600, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        if not expect_ok:
            return result
        assert result.returncode == 0, result.stderr
        return json.loads(result.stdout)

    def info(self, path, **options):
        return self.call(dict(type='afm_multisample', mode='info', path=str(path), **options))

    def render(self, path, events, seconds=1.0, parameters=None, block=128, rate=RATE, **options):
        self.index += 1
        output = self.directory / f'{self.index}.f32'
        meta = self.call(dict(type='afm_multisample', mode='render', path=str(path), sampleRate=rate, blockSize=block,
                              frames=int(seconds * rate), parameters={**FLAT, **(parameters or {})}, events=events,
                              output=str(output), **options))
        audio = np.fromfile(output, dtype='<f4').reshape(-1, 2).astype(np.float64)
        output.unlink()
        assert meta['finite'] and np.all(np.isfinite(audio)), 'non-finite output'
        return audio, meta

    def close(self):
        shutil.rmtree(self.directory, ignore_errors=True)


def on(note, seconds=0.0, velocity=1.0):
    return dict(frame=at(seconds), type='on', note=note, velocity=velocity)


def off(note, seconds):
    return dict(frame=at(seconds), type='off', note=note)


def cc(number, value, seconds=0.0):
    return dict(frame=at(seconds), type='cc', number=number, value=value)


def at(seconds):
    return int(round(seconds * RATE))


def hz(note):
    return 440.0 * 2 ** ((note - 69) / 12)


def db(x):
    return 20 * np.log10(max(float(x), 1e-15))


def rms(x):
    return float(np.sqrt(np.mean(np.square(np.asarray(x, dtype=np.float64))))) if len(x) else 0.0


def cents(measured, expected):
    return 1200 * np.log2(measured / expected)


def check(condition, message, report, **values):
    report.append(dict(check=message, passed=bool(condition), **{k: (round(v, 4) if isinstance(v, float) else v) for k, v in values.items()}))
    assert condition, f'{message}: {values}'


def peak_frequency(signal, low=20, high=20000):
    """Strongest spectral peak: Hann window, 4x zero padding, parabolic interpolation on the log magnitude."""
    signal = np.asarray(signal) - np.mean(signal)
    n = len(signal)
    spectrum = np.abs(np.fft.rfft(signal * np.hanning(n), 4 * n)) + 1e-30
    frequencies = np.fft.rfftfreq(4 * n, 1 / RATE)
    band = np.flatnonzero((frequencies >= low) & (frequencies <= high))
    i = band[np.argmax(spectrum[band])]
    a, b, c = np.log(spectrum[i - 1:i + 2])
    delta = .5 * (a - c) / (a - 2 * b + c)
    return float(frequencies[i] + delta * (frequencies[1] - frequencies[0]))


def band_level(signal, low, high):
    spectrum = np.abs(np.fft.rfft(np.asarray(signal) * np.hanning(len(signal)))) ** 2
    frequencies = np.fft.rfftfreq(len(signal), 1 / RATE)
    return float(np.sum(spectrum[(frequencies >= low) & (frequencies <= high)]))


def envelope_db(x, window=.002):
    n = int(window * RATE)
    frames = len(x) // n
    return np.array([db(rms(x[i * n:(i + 1) * n]) * np.sqrt(2)) for i in range(frames)]), n


# ---------------- groups ----------------
def parsing(p, report):
    p.path('Samples').mkdir(exist_ok=True)
    write_wav(p.path('Samples/Piano C4 v1.wav'), sine(hz(60), .3))
    write_wav(p.path('Samples/D#1v16.wav'), sine(hz(27), .3))
    (p.path('Data')).mkdir(exist_ok=True)
    (p.path('Data/vel.txt')).write_text('#define $VEL v16\n#define $LAYER 2\n', encoding='utf8')
    (p.path('Data/region.txt')).write_text('<region> sample=D#1$VEL.wav lokey=c#1 hikey=e1 pitch_keycenter=d#1 tune=$TUNE // tail comment\n',
                                           encoding='utf8')
    path = p.sfz('parse.sfz', r'''
/* block comment <region> sample=nothing.wav */
#define $TUNE -7
<control> default_path=Samples\ set_cc1=64 set_hdcc11=0.25 label_cc1=Mod note_offset=0
<global> ampeg_release=0.5 // the release
<group> #include "Data/vel.txt" lovel=1 hivel=100 #include "Data/region.txt"
<group> lovel=101 hivel=127 seq_length=2
<region> sample=Piano C4 v1.wav key=c4 seq_position=2 lfo01_freq=3 xfin_lovel=10
<region> sample=missing file.wav key=60
<region> sample=Piano C4 v1.wav lokey=db4 hikey=c5 pitch_keycenter=60 amplitude_oncc7=100 amplitude_curvecc7=4 locc1=10 hicc1=100
''')
    info = p.info(path)
    regions = info['regions']
    check(len(regions) == 3 and info['missingSamples'] == 1, 'regions parsed, missing sample reported and dropped', report,
          regions=len(regions), missing=info['missingSamples'], problems=info['problems'][:3])
    first = regions[0]
    check(first['sample'] == 'D#1v16.wav' and first['keys'] == [25, 28] and first['keycenter'] == 27 and first['tune'] == -7,
          '#define/#include expansion mid-line, note names (c#1=25, d#1=27, e1=28)', report, region=str(first)[:200])
    check(first['velocities'] == [1, 100] and abs(first['amp'][5] - .5) < 1e-6, 'global/group inheritance', report)
    second = regions[1]
    check(second['sample'] == 'Piano C4 v1.wav' and second['keys'] == [60, 60] and second['seq'] == [2, 2] and second['velocities'] == [101, 127],
          'default_path with backslash, file name with spaces, key=c4 is 60, seq', report)
    third = regions[2]
    check(third['keys'] == [61, 72] and third['conditions'] == [[1, 10 / 127, 100 / 127]] or abs(third['conditions'][0][1] - 10 / 127) < 1e-6,
          'db4 = 61, c5 = 72, locc/hicc', report, conditions=third['conditions'])
    check(third['modulations'] and third['modulations'][0][1] == 7 and third['modulations'][0][3] == 4, 'amplitude_oncc7 with curve 4', report)
    unsupported = dict(info['unsupported'])
    check('lfo01_freq' in unsupported and 'xfin_lovel' in unsupported, 'unknown opcodes are counted, not fatal', report, unsupported=unsupported)
    check(abs(info['initialCc'][1] - 64 / 127) < 1e-6 and abs(info['initialCc'][11] - .25) < 1e-6 and abs(info['initialCc'][7] - 100 / 127) < 1e-6,
          'set_cc / set_hdcc and the CC7=100 default', report)
    junk = p.sfz('junk.sfz', 'this is <not an sfz> == = <region> =\n<region> sample=\x00 lokey==3\n')
    info = p.info(junk)
    check(info['regionCount'] == 0, 'garbage text loads without crashing (no regions)', report, problems=info['problems'][:3])
    bad = p.path('bad.sf2'); bad.write_bytes(b'RIFF\x10\x00\x00\x00sfbkLIST\x04\x00\x00\x00pdta')
    result = p.call(dict(type='afm_multisample', mode='info', path=str(bad)), expect_ok=False)
    check(result.returncode != 0 and 'SoundFont' in result.stderr, 'truncated SF2 is rejected with a message', report, stderr=result.stderr.strip()[:120])


def pitch(p, report):
    write_wav(p.path('c4.wav'), sine(hz(60), 2.0))
    write_wav(p.path('c4-44k.wav'), sine(hz(60), 2.0, rate=44100), rate=44100)
    base = p.sfz('pitch.sfz', '<region> sample=c4.wav pitch_keycenter=60\n')
    worst = 0.0
    for note in (36, 48, 60, 67, 72, 84):
        y, _ = p.render(base, [on(note)], .6)
        f = peak_frequency(y[at(.05):at(.55), 0])
        worst = max(worst, abs(cents(f, hz(note))))
    check(worst < .5, 'equal temperament across 4 octaves from one keycentre (cubic)', report, worst_cents=worst)
    y, _ = p.render(base, [on(67)], .6, {'interpolation': 0})
    check(abs(cents(peak_frequency(y[at(.05):at(.55), 0]), hz(67))) < .5, 'linear interpolation keeps the pitch', report)
    resampled = p.sfz('resample.sfz', '<region> sample=c4-44k.wav pitch_keycenter=60\n')
    y, _ = p.render(resampled, [on(64)], .6)
    check(abs(cents(peak_frequency(y[at(.05):at(.55), 0]), hz(64))) < .5, '44.1 kHz sample at a 48 kHz output: rate ratio applied', report)
    cases = [('tune=50', {}, 60, 50), ('transpose=12', {}, 60, 1200), ('pitch_keytrack=0', {}, 72, 0), ('pitch_keytrack=50', {}, 72, 600),
             ('', {'tune': -30}, 60, -30), ('', {'transpose': 2}, 60, 200)]
    for opcode, parameters, note, expected in cases:
        path = p.sfz('pitch-case.sfz', f'<region> sample=c4.wav pitch_keycenter=60 {opcode}\n')
        y, _ = p.render(path, [on(note)], .6, parameters)
        measured = cents(peak_frequency(y[at(.05):at(.55), 0]), hz(60))
        check(abs(measured - expected) < .6, f'{opcode or parameters} shifts the pitch by {expected} cents', report, measured_cents=float(measured))
    y, _ = p.render(base, [on(60), dict(frame=0, type='bend', value=1.0)], .6, {'bendRange': 7})
    check(abs(cents(peak_frequency(y[at(.05):at(.55), 0]), hz(67))) < .6, 'full pitch bend = bend range (7 st)', report)
    y, _ = p.render(base, [on(60), dict(frame=0, type='bend', value=-.5)], .6, {'bendRange': 2})
    check(abs(cents(peak_frequency(y[at(.05):at(.55), 0]), hz(59))) < .6, 'half bend down = -1 st', report)


def velocity(p, report):
    write_wav(p.path('a440.wav'), sine(440, 1.0))
    write_wav(p.path('a880.wav'), sine(880, 1.0))
    layers = p.sfz('layers.sfz', '<region> sample=a440.wav pitch_keycenter=69 lovel=1 hivel=63\n'
                                 '<region> sample=a880.wav pitch_keycenter=69 lovel=64 hivel=127\n')
    low, _ = p.render(layers, [on(69, velocity=63 / 127)], .4)
    high, _ = p.render(layers, [on(69, velocity=64 / 127)], .4)
    check(abs(peak_frequency(low[at(.05):, 0]) - 440) < 1 and abs(peak_frequency(high[at(.05):, 0]) - 880) < 2,
          'velocity layers switch exactly between 63 and 64', report)
    single = p.sfz('single.sfz', '<region> sample=a440.wav pitch_keycenter=69\n')
    loud, _ = p.render(single, [on(69, velocity=1.0)], .4)
    for v in (96, 64, 32):
        soft, _ = p.render(single, [on(69, velocity=v / 127)], .4)
        expected = 40 * np.log10(v / 127)
        got = db(rms(soft[at(.1):at(.3), 0])) - db(rms(loud[at(.1):at(.3), 0]))
        check(abs(got - expected) < .1, f'amp_veltrack 100: velocity {v} is 40*log10(v/127) dB', report, measured_db=got, expected_db=float(expected))
    flat = p.sfz('flat.sfz', '<region> sample=a440.wav pitch_keycenter=69 amp_veltrack=0\n')
    a, _ = p.render(flat, [on(69, velocity=20 / 127)], .4)
    check(abs(db(rms(a[at(.1):at(.3), 0])) - db(rms(loud[at(.1):at(.3), 0]))) < .05, 'amp_veltrack 0: velocity has no effect on level', report)
    half = p.sfz('half.sfz', '<region> sample=a440.wav pitch_keycenter=69 amp_veltrack=50\n')
    a, _ = p.render(half, [on(69, velocity=64 / 127)], .4)
    expected = db(.5 + .5 * (64 / 127) ** 2)
    got = db(rms(a[at(.1):at(.3), 0])) - db(rms(loud[at(.1):at(.3), 0]))
    check(abs(got - expected) < .1, 'amp_veltrack 50: gain = 0.5 + 0.5*(v/127)^2', report, measured_db=got, expected_db=float(expected))
    a, _ = p.render(single, [on(69, velocity=64 / 127)], .4, {'velocity': 0})
    check(abs(db(rms(a[at(.1):at(.3), 0])) - db(rms(loud[at(.1):at(.3), 0]))) < .05, 'host velocity sensitivity 0 removes dynamics', report)
    curve = p.sfz('curve.sfz', '<region> sample=a440.wav pitch_keycenter=69 amp_velcurve_64=0.25 amp_velcurve_127=1\n')
    a, _ = p.render(curve, [on(69, velocity=32 / 127)], .4)
    expected = db(.25 * 32 / 64)  # linear between (0, 0) and (64, 0.25)
    got = db(rms(a[at(.1):at(.3), 0])) - db(rms(loud[at(.1):at(.3), 0]))
    check(abs(got - expected) < .1, 'amp_velcurve_N points interpolate linearly', report, measured_db=got, expected_db=float(expected))


def round_robin(p, report):
    for f in (400, 500, 600):
        write_wav(p.path(f'rr{f}.wav'), sine(f, .3))
    path = p.sfz('rr.sfz', ''.join(f'<region> sample=rr{f}.wav key=60 pitch_keycenter=60 seq_length=3 seq_position={i + 1}\n'
                                   for i, f in enumerate((400, 500, 600))))
    events = [on(60, i * .25) for i in range(6)] + [off(60, i * .25 + .2) for i in range(6)]

    def order(y, count):
        return [int(round(peak_frequency(y[at(i * .25 + .02):at(i * .25 + .18), 0], 300, 700) / 100) * 100) for i in range(count)]
    y, _ = p.render(path, events, 1.6)
    check(order(y, 6) == [400, 500, 600, 400, 500, 600], 'seq_length/seq_position cycle in file order', report, order=order(y, 6))
    y, _ = p.render(path, events, 1.6, {'roundRobin': 2})
    check(order(y, 6) == [400] * 6, 'round robin off: always position 1', report)
    events = [on(60, i * .25) for i in range(24)] + [off(60, i * .25 + .2) for i in range(24)]
    y, _ = p.render(path, events, 6.2, {'roundRobin': 1})
    seen = order(y, 24)
    counts = {f: seen.count(f) for f in (400, 500, 600)}
    check(all(c >= 3 for c in counts.values()) and sum(counts.values()) == 24 and seen[:6] != [400, 500, 600] * 2,
          'random round robin: exactly one region per note, all used', report, counts=counts)
    write_wav(p.path('r1.wav'), sine(300, .3)); write_wav(p.path('r2.wav'), sine(700, .3))
    path = p.sfz('rand.sfz', '<region> sample=r1.wav key=60 lorand=0 hirand=0.5\n<region> sample=r2.wav key=60 lorand=0.5 hirand=1\n')
    y, _ = p.render(path, events, 6.2)
    levels = [rms(y[at(i * .25 + .02):at(i * .25 + .18), 0]) for i in range(24)]
    which = [int(round(peak_frequency(y[at(i * .25 + .02):at(i * .25 + .18), 0], 200, 800) / 100) * 100) for i in range(24)]
    check(max(levels) / min(levels) < 1.05 and 300 in which and 700 in which, 'lorand/hirand: exactly one of two regions per note', report,
          counts={f: which.count(f) for f in (300, 700)})


def release(p, report):
    write_wav(p.path('body.wav'), sine(440, 4.0))
    write_wav(p.path('rel.wav'), sine(660, 1.0))
    path = p.sfz('release.sfz', '<region> sample=body.wav key=69 ampeg_release=0.05\n'
                                '<region> sample=rel.wav key=69 trigger=release rt_decay=6 ampeg_release=0.05\n')
    y, _ = p.render(path, [on(69), off(69, 1.0)], 2.0)
    x = y[:, 0]
    pre = band_level(x[at(.5):at(.98)], 640, 680)
    post = band_level(x[at(1.01):at(1.5)], 640, 680)
    check(post / max(pre, 1e-20) > 1e6, 'trigger=release sounds only after note-off', report)
    without, _ = p.render(path, [on(69), off(69, 1.0)], 2.0, {'releaseTriggers': 0})
    onset = np.flatnonzero(np.abs(x - without[:, 0]) > 1e-4)[0] / RATE
    check(abs(onset - 1.0) < .002, 'release sample starts at the note-off', report, onset_s=onset)
    short, _ = p.render(path, [on(69), off(69, .25)], 1.0)
    level_short = rms(short[at(.3):at(.4), 0]); level_long = rms(y[at(1.05):at(1.15), 0])
    got = db(level_long) - db(level_short)
    check(abs(got - (-6 * .75)) < .2, 'rt_decay 6 dB/s: 0.75 s more hold is 4.5 dB quieter', report, measured_db=got)
    y2, _ = p.render(path, [on(69), off(69, .25)], 1.0, {'releaseGain': -6})
    check(abs(db(rms(y2[at(.3):at(.4), 0])) - db(level_short) + 6) < .1, 'host release-sample gain', report)
    y3, _ = p.render(path, [on(69), off(69, .25)], 1.0, {'releaseTriggers': 0})
    check(band_level(y3[at(.3):at(.8), 0], 640, 680) < 1e-12, 'release samples can be switched off', report)
    pedal, _ = p.render(path, [cc(64, 1.0, .1), on(69, .2), off(69, .4), cc(64, 0.0, .8)], 1.5)
    plain, _ = p.render(path, [cc(64, 1.0, .1), on(69, .2), off(69, .4), cc(64, 0.0, .8)], 1.5, {'releaseTriggers': 0})
    x = pedal[:, 0] - plain[:, 0]  # the release sample alone
    check(np.max(np.abs(x[:at(.8)])) == 0 and abs(peak_frequency(x[at(.81):at(1.2)]) - 660) < 2,
          'with the pedal down, trigger=release waits for pedal up', report)
    keyed = p.sfz('release-key.sfz', '<region> sample=body.wav key=69\n<region> sample=rel.wav key=69 trigger=release_key\n')
    y, _ = p.render(keyed, [cc(64, 1.0, .1), on(69, .2), off(69, .4)], 1.0)
    check(band_level(y[at(.42):at(.8), 0], 640, 680) > 1e-3, 'trigger=release_key fires at note-off even with the pedal down', report)
    first = p.sfz('first.sfz', '<region> sample=body.wav lokey=0 hikey=127 pitch_keycenter=69 trigger=first\n'
                               '<region> sample=rel.wav lokey=0 hikey=127 pitch_keycenter=69 trigger=legato\n')
    y, _ = p.render(first, [on(69), on(69 + 5, .3)], .8)
    a = peak_frequency(y[at(.05):at(.28), 0]); b = band_level(y[at(.35):at(.75), 0], hz(74) * 1.5 - 20, hz(74) * 1.5 + 20)
    check(abs(a - 440) < 1 and b > 1e-3, 'trigger=first for the first key, legato while another is held', report)


def loops(p, report):
    period = 128  # 375 Hz at 48 kHz: integer samples per period, so loops of whole periods are seamless
    f = RATE / period
    body = sine(f, .5)
    tail = sine(2 * f, .2)
    write_wav(p.path('loop.wav'), np.concatenate([body, tail]))
    start, end = 12000, 12000 + 30 * period - 1
    path = p.sfz('loop.sfz', f'<region> sample=loop.wav key=60 loop_mode=loop_continuous loop_start={start} loop_end={end} ampeg_release=0.05\n')
    y, _ = p.render(path, [on(60), off(60, 2.5)], 2.7, {'interpolation': 0})
    x = y[at(.02):at(2.45), 0]
    t = np.arange(len(x)) / RATE + .02
    ideal = .5 * np.sin(2 * np.pi * f * t)
    error = db(rms(x - ideal)) - db(rms(ideal))
    check(error < -80, 'loop_continuous over whole periods is seamless for 2.4 s (5x the sample)', report, error_db=error)
    check(band_level(x, 2 * f - 10, 2 * f + 10) / band_level(x, f - 10, f + 10) < 1e-8, 'the tail after loop_end is never reached', report)
    write_wav(p.path('smpl.wav'), np.concatenate([body, tail]), loop=(start, end), root=60)
    auto = p.sfz('smpl.sfz', '<region> sample=smpl.wav key=60 pitch_keycenter=sample\n')
    info = p.info(auto)['regions'][0]
    y2, _ = p.render(auto, [on(60), off(60, 2.5)], 2.7, {'interpolation': 0})
    check(info['loop'] == 'loop_continuous' and info['loopPoints'] == [start, end] and info['keycenter'] == 60
          and np.max(np.abs(y2[:at(2.45)] - y[:at(2.45)])) < 1e-6, 'loop and unity note read from the WAV smpl chunk', report, region=str(info)[:160])
    sustain = p.sfz('sustain.sfz', f'<region> sample=loop.wav key=60 loop_mode=loop_sustain loop_start={start} loop_end={end} ampeg_release=5\n')
    y, _ = p.render(sustain, [on(60), off(60, 1.0)], 2.0)
    held = y[at(.3):at(.95), 0]; after = y[at(1.0):at(2.0), 0]
    check(band_level(held, 2 * f - 10, 2 * f + 10) / band_level(held, f - 10, f + 10) < 1e-8 and band_level(after, 2 * f - 10, 2 * f + 10) > 1e-3,
          'loop_sustain loops while held, then plays on to the sample end', report)
    tail_end = next(i for i in range(len(y) - 1, 0, -1) if abs(y[i, 0]) > 1e-6) / RATE
    expected_end = 1.0 + ((len(body) + len(tail)) - (start + ((at(1.0) - start) % (30 * period)))) / RATE
    check(abs(tail_end - expected_end) < .03, 'after release the sample runs to its end and the voice stops', report,
          end_s=tail_end, expected_s=float(expected_end))
    shot = p.sfz('oneshot.sfz', '<region> sample=loop.wav key=60 loop_mode=one_shot\n')
    y, _ = p.render(shot, [on(60), off(60, .05)], 1.0)
    last = next(i for i in range(len(y) - 1, 0, -1) if abs(y[i, 0]) > 1e-6) / RATE
    check(abs(last - (len(body) + len(tail)) / RATE) < .003, 'one_shot ignores note-off and plays the whole sample', report, last_s=last)
    offset = p.sfz('offset.sfz', '<region> sample=loop.wav key=60 offset=24000 end=26399\n')
    y, _ = p.render(offset, [on(60)], .2)
    x = y[:, 0]
    nz = np.flatnonzero(np.abs(x) > 1e-6)
    check(abs((nz[-1] - nz[0] + 1) - 2400) <= 2 and abs(peak_frequency(x[nz[0]:nz[-1]]) - 2 * f) < 2,
          'offset/end play exactly frames 24000..26399 (the tail)', report, frames=int(nz[-1] - nz[0] + 1))


def envelopes(p, report):
    write_wav(p.path('dc.wav'), np.full(RATE * 4, .5))  # constant: the output is 0.5 x envelope exactly

    def env(opcodes, events, seconds, parameters=None):
        path = p.sfz('env.sfz', f'<region> sample=dc.wav key=60 {opcodes}\n')
        y, _ = p.render(path, events, seconds, {'interpolation': 0, **(parameters or {})})
        return y[:, 0] / .5
    e = env('ampeg_attack=0.1', [on(60)], .3)
    check(abs(e[at(.05)] - .5) < .01 and abs(e[at(.1) + 5] - 1) < .001, 'attack is linear: 50% at half the attack time', report,
          half=float(e[at(.05)]))
    e = env('ampeg_delay=0.1 ampeg_attack=0', [on(60)], .3)
    check(np.max(np.abs(e[:at(.099)])) == 0 and abs(e[at(.11)] - 1) < 1e-3, 'ampeg_delay: silence, then the note', report)
    e = env('ampeg_attack=0 ampeg_hold=0.1 ampeg_decay=1 ampeg_sustain=50', [on(60)], .5)
    dt = 20 * np.log10(.5) / -100 * 1.0  # 100 dB per decay time -> reaches -6.02 dB after 60.2 ms
    check(abs(e[at(.09)] - 1) < 1e-3, 'hold keeps full level', report)
    check(abs(20 * np.log10(e[at(.1 + .03)]) - (-3.0)) < .1, 'decay is linear in dB (100 dB per decay time): -3 dB after 30 ms', report,
          level_db=float(20 * np.log10(e[at(.13)])))
    check(abs(e[at(.1 + dt + .01)] - .5) < 1e-3 and abs(e[at(.45)] - .5) < 1e-3, 'decay stops at the sustain level (50% = -6.02 dB)', report)
    e = env('ampeg_attack=0 ampeg_release=0.5', [on(60), off(60, .2)], 1.0)
    check(abs(20 * np.log10(e[at(.2 + .25)]) - (-50)) < .3 and abs(20 * np.log10(e[at(.2 + .1)]) - (-20)) < .2,
          'release falls 100 dB per release time (-20 dB at 0.1 s, -50 dB at 0.25 s)', report)
    check(np.max(np.abs(e[at(.71):])) == 0, 'the voice ends at -100 dB (release time)', report)
    e = env('ampeg_attack=0 ampeg_release=0.5', [on(60), off(60, .2)], 1.0, {'releaseScale': 2})
    check(abs(20 * np.log10(e[at(.2 + .25)]) - (-25)) < .3, 'release scale 2x halves the dB slope', report)
    e = env('ampeg_attack=0.1', [on(60)], .3, {'attackScale': 2})
    check(abs(e[at(.1)] - .5) < .01, 'attack scale 2x: 50% at 0.1 s', report)
    e = env('ampeg_attack=0.1 ampeg_release=2', [on(60), off(60, .5)], 1.0,
            {'ampMode': 1, 'attack': 20, 'hold': 0, 'decay': 100, 'sustain': 25, 'release': 200})
    check(abs(e[at(.01)] - .5) < .02 and abs(e[at(.3)] - .25) < 1e-3 and abs(20 * np.log10(e[at(.6)] / .25) - (-50)) < .5,
          'custom envelope overrides the file (20 ms attack, 25% sustain, 200 ms release)', report)
    e = env('ampeg_attack=0 ampeg_start=40 ampeg_attack=0.1', [on(60)], .3)
    check(abs(e[1] - .4) < .01 and abs(e[at(.05)] - .7) < .01, 'ampeg_start begins the attack at 40%', report)


def pedal(p, report):
    write_wav(p.path('dc.wav'), np.full(RATE * 4, .5))
    path = p.sfz('pedal.sfz', '<region> sample=dc.wav key=60 ampeg_release=0.1\n')
    y, _ = p.render(path, [cc(64, 1.0, .1), on(60, .2), off(60, .3), cc(64, 0.0, .8)], 1.2, {'interpolation': 0})
    x = y[:, 0] / .5
    check(abs(x[at(.7)] - 1) < 1e-4 and 20 * np.log10(max(x[at(.85)], 1e-9)) < -45, 'sustain pedal holds after note-off, releases at pedal up', report)
    y, _ = p.render(path, [cc(64, 1.0, .1), on(60, .2), off(60, .3), cc(64, 0.0, .8)], 1.2, {'interpolation': 0, 'pedal': 0})
    x = y[:, 0] / .5
    check(20 * np.log10(max(x[at(.36)], 1e-9)) < -55, 'pedal can be ignored', report)
    y, _ = p.render(path, [on(60, .2), cc(64, 1.0, .25), off(60, .3), on(60, .5), off(60, .55), cc(64, 0.0, .8)], 1.2, {'interpolation': 0})
    check(abs(y[at(.7), 0] / .5 - 2) < 1e-3, 'a key struck again under the pedal adds a voice (both ring)', report, level=float(y[at(.7), 0] / .5))


def keymap(p, report):
    write_wav(p.path('a.wav'), sine(300, 1.0)); write_wav(p.path('b.wav'), sine(500, 1.0))
    path = p.sfz('ks.sfz', '<global> sw_lokey=c1 sw_hikey=d1 sw_default=c1\n'
                           '<group> sw_last=c1 sw_label=Arco\n<region> sample=a.wav lokey=48 hikey=72 pitch_keycenter=60\n'
                           '<group> sw_last=d1 sw_label=Pizz\n<region> sample=b.wav lokey=48 hikey=72 pitch_keycenter=60\n')
    info = p.info(path)
    check(info['keyswitch'] == [24, 26, 24] and [l[1] for l in info['keyswitchLabels']] == ['Arco', 'Pizz'], 'keyswitch range, default and labels', report)
    y, _ = p.render(path, [on(60), off(60, .3), on(26, .35), off(26, .4), on(60, .45), off(60, .8), on(24, .85), on(60, .9)], 1.2)
    a = peak_frequency(y[at(.05):at(.28), 0], 200, 700); b = peak_frequency(y[at(.5):at(.78), 0], 200, 700)
    c = peak_frequency(y[at(.95):at(1.15), 0], 200, 700)
    check(abs(a - 300) < 2 and abs(b - 500) < 2 and abs(c - 300) < 2, 'sw_last selects articulation; keyswitch keys are silent', report,
          frequencies=[a, b, c])
    y, _ = p.render(path, [on(47), on(73, .1)], .3)
    check(np.max(np.abs(y)) == 0, 'keys outside lokey..hikey are silent', report)


def choke(p, report):
    write_wav(p.path('open.wav'), sine(800, 2.0)); write_wav(p.path('closed.wav'), sine(300, .2))
    path = p.sfz('hats.sfz', '<region> sample=open.wav key=46 group=1 off_by=2\n<region> sample=closed.wav key=42 group=2\n')
    y, _ = p.render(path, [on(46), on(42, .5)], 1.0)
    x = y[:, 0]
    before = band_level(x[at(.3):at(.49)], 760, 840); after = band_level(x[at(.51):at(.7)], 760, 840)
    check(10 * np.log10(after / before) < -40, 'closed hat (group 2) chokes the open hat (off_by=2) fast', report, drop_db=float(10 * np.log10(after / before)))
    timed = p.sfz('hats-time.sfz', '<region> sample=open.wav key=46 group=1 off_by=2 off_mode=time off_time=0.2\n'
                                   '<region> sample=closed.wav key=42 group=2 volume=-144\n')
    y, _ = p.render(timed, [on(46), on(42, .5)], 1.0)
    level = db(rms(y[at(.6) - 240:at(.6) + 240, 0]) * np.sqrt(2)) - db(.5)
    check(abs(level - (-50)) < 1.5, 'off_mode=time: 100 dB over off_time (-50 dB after 0.1 s)', report, level_db=level)
    mono = p.sfz('notepoly.sfz', '<region> sample=open.wav key=60 note_polyphony=1\n')
    _, meta = p.render(mono, [on(60), on(60, .2), on(60, .4)], .6)
    check(meta['activeVoicesAtEnd'] == 1, 'note_polyphony=1: a repeated note replaces the previous voice', report, voices=meta['activeVoicesAtEnd'])
    poly = p.sfz('poly.sfz', '<region> sample=open.wav lokey=0 hikey=127 pitch_keycenter=60\n')
    _, meta = p.render(poly, [on(40 + i, i * .01) for i in range(12)], .5, {'polyphony': 4})
    check(meta['activeVoicesAtEnd'] == 4, 'host polyphony limits sounding voices', report, voices=meta['activeVoicesAtEnd'])


def controllers(p, report):
    write_wav(p.path('a.wav'), sine(440, 1.0)); write_wav(p.path('b.wav'), sine(660, 1.0))
    path = p.sfz('cc.sfz', '<control> set_cc1=0\n<region> sample=a.wav key=69 locc1=64 hicc1=127\n<region> sample=b.wav key=69 locc1=0 hicc1=63\n')
    y0, _ = p.render(path, [on(69)], .3)
    y1, _ = p.render(path, [cc(1, 100 / 127), on(69, .01)], .3)
    check(abs(peak_frequency(y0[at(.05):, 0]) - 660) < 2 and abs(peak_frequency(y1[at(.06):, 0]) - 440) < 2, 'locc/hicc select regions by CC1', report)
    volume = p.sfz('ccvol.sfz', '<region> sample=a.wav key=69 amplitude_oncc7=100 volume_oncc11=-12\n')
    ref, _ = p.render(volume, [cc(7, 1.0), cc(11, 0.0), on(69, .01)], .3)
    half, _ = p.render(volume, [cc(7, 64 / 127), cc(11, 0.0), on(69, .01)], .3)
    gained, _ = p.render(volume, [cc(7, 1.0), cc(11, 1.0), on(69, .01)], .3)
    level = lambda y: db(rms(y[at(.1):at(.25), 0]))
    check(abs(level(half) - level(ref) - db(64 / 127)) < .05, 'amplitude_oncc7 (linear curve) multiplies by cc/127', report, measured=level(half) - level(ref))
    check(abs(level(gained) - level(ref) + 12) < .05, 'volume_oncc11=-12 at full CC is -12 dB', report)
    live, _ = p.render(volume, [cc(7, 1.0), on(69, .01), cc(7, 0.0, .15)], .3)
    check(rms(live[at(.2):at(.3), 0]) < 1e-6, 'CC volume also applies to sounding voices', report)
    panned = p.sfz('ccpan.sfz', '<region> sample=a.wav key=69 pan_oncc10=100\n')
    y, _ = p.render(panned, [cc(10, 0.0), on(69, .01)], .3)
    check(rms(y[at(.1):, 1]) < 1e-6 and rms(y[at(.1):, 0]) > .3, 'pan_oncc10 (bipolar curve): CC10 = 0 is hard left', report)
    trig = p.sfz('cctrig.sfz', '<region> sample=b.wav lokey=-1 hikey=-1 pitch_keycenter=69 on_locc64=64 on_hicc64=127\n')
    y, _ = p.render(trig, [cc(64, 1.0, .1)], .4)
    check(rms(y[:at(.09), 0]) == 0 and abs(peak_frequency(y[at(.12):, 0]) - 660) < 2, 'on_locc64 triggers a region when the pedal goes down', report)
    curve = p.sfz('curve.sfz', '<region> sample=a.wav key=69 amplitude_oncc20=100 amplitude_curvecc20=7\n<curve> curve_index=7 v000=0 v001=1 v127=1\n')
    y, _ = p.render(curve, [cc(20, 1 / 127), on(69, .01)], .3)
    check(abs(level(y) - level(ref)) < .05, '<curve> definitions (v000/v001/v127 step curve)', report)


def filters(p, report):
    rng = np.random.default_rng(7)
    noise = rng.uniform(-.5, .5, RATE * 4)
    write_wav(p.path('noise.wav'), noise)
    raw = p.sfz('raw.sfz', '<region> sample=noise.wav key=60\n')
    ref, _ = p.render(raw, [on(60)], 3.0, {'interpolation': 0})

    def response(y, f):
        a = band_level(y[at(.1):at(2.9), 0], f / 1.03, f * 1.03); b = band_level(ref[at(.1):at(2.9), 0], f / 1.03, f * 1.03)
        return 10 * np.log10(a / b)
    lp = p.sfz('lp.sfz', '<region> sample=noise.wav key=60 fil_type=lpf_2p cutoff=1000 resonance=0\n')
    y, _ = p.render(lp, [on(60)], 3.0, {'interpolation': 0})
    check(abs(response(y, 1000) + 3.01) < .4 and abs(response(y, 4000) + 24.1) < 1.2, 'lpf_2p: -3 dB at cutoff, -12 dB/oct', report,
          at_fc=response(y, 1000), at_4fc=response(y, 4000))
    res = p.sfz('res.sfz', '<region> sample=noise.wav key=60 fil_type=lpf_2p cutoff=1000 resonance=6\n')
    y, _ = p.render(res, [on(60)], 3.0, {'interpolation': 0})
    expected = db(.70710678 * 10 ** (6 / 20))
    check(abs(response(y, 1000) - expected) < .5, 'resonance 6 dB: |H(fc)| = Q = 0.707*10^(6/20)', report, at_fc=response(y, 1000), expected=float(expected))
    hp = p.sfz('hp.sfz', '<region> sample=noise.wav key=60 fil_type=hpf_2p cutoff=1000\n')
    y, _ = p.render(hp, [on(60)], 3.0, {'interpolation': 0})
    check(abs(response(y, 1000) + 3.01) < .4 and abs(response(y, 250) + 24.1) < 1.2, 'hpf_2p: -3 dB at cutoff', report)
    one = p.sfz('one.sfz', '<region> sample=noise.wav key=60 fil_type=lpf_1p cutoff=1000\n')
    y, _ = p.render(one, [on(60)], 3.0, {'interpolation': 0})
    check(abs(response(y, 1000) + 3.01) < .4 and abs(response(y, 8000) + 18.1) < 1.2, 'lpf_1p: -3 dB at cutoff, -6 dB/oct', report,
          at_8fc=response(y, 8000))
    y, _ = p.render(raw, [on(60)], 3.0, {'interpolation': 0, 'filter': 3, 'cutoff': 1000})
    check(abs(response(y, 1000) + 3.01) < .4 and abs(response(y, 4000) + 48.2) < 2, 'host low-pass 24: Butterworth 4th order', report,
          at_4fc=response(y, 4000))
    y, _ = p.render(lp, [on(60)], 3.0, {'interpolation': 0, 'brightness': 12})
    check(abs(response(y, 2000) + 3.01) < .4, 'brightness +12 st doubles the file cutoff', report)
    y, _ = p.render(lp, [on(60)], 3.0, {'interpolation': 0, 'filter': 1})
    check(abs(response(y, 4000)) < .2, 'filter off bypasses the file filter', report)
    kt = p.sfz('kt.sfz', '<region> sample=noise.wav lokey=0 hikey=127 pitch_keycenter=72 pitch_keytrack=0 fil_type=lpf_2p cutoff=1000 fil_keytrack=100 fil_keycenter=60\n')
    y, _ = p.render(kt, [on(72)], 3.0, {'interpolation': 0})
    check(abs(response(y, 2000) + 3.01) < .4, 'fil_keytrack 100 cents/key: an octave up doubles the cutoff', report)
    eg = p.sfz('eg.sfz', '<region> sample=noise.wav key=60 fil_type=lpf_2p cutoff=500 fileg_depth=2400 fileg_attack=0 fileg_decay=0 fileg_sustain=100\n')
    y, _ = p.render(eg, [on(60)], 3.0, {'interpolation': 0})
    check(abs(response(y, 2000) + 3.01) < .5, 'fileg_depth 2400 cents at full envelope: cutoff x4', report)


def streaming(p, report):
    t = np.arange(RATE * 12) / RATE
    stereo = np.stack([.4 * np.sin(2 * np.pi * 220 * t) * np.exp(-t / 6), .4 * np.sin(2 * np.pi * 330 * t + .3) * np.exp(-t / 6)], axis=1)
    write_wav(p.path('long.wav'), stereo)
    p.call(dict(type='afm_multisample', mode='convert', input=str(p.path('long.wav')), output=str(p.path('long.flac')), bits=24))
    for name in ('long.wav', 'long.flac'):
        path = p.sfz('stream.sfz', f'<region> sample={name} lokey=0 hikey=127 pitch_keycenter=60\n')
        info = p.info(path, preloadFrames=4096)
        events = [on(60), on(67, .5), on(72, 1.0, .7), off(60, 5), on(60, 5.5)] + [on(48 + i, 2 + i * .05) for i in range(8)]
        streamed, meta = p.render(path, events, 9.0, preloadFrames=4096)
        memory, _ = p.render(path, events, 9.0, stream=False)
        check(info['streamedSamples'] == 1 and info['residentBytes'] == 4096 * 2 * 4 and meta['underruns'] == 0
              and np.max(np.abs(streamed - memory)) < 1e-7, f'{name}: disk streaming from a 4096-frame preload equals the in-memory render', report,
              max_diff=float(np.max(np.abs(streamed - memory))), underruns=meta['underruns'])
    path = p.sfz('stream-offset.sfz', '<region> sample=long.flac lokey=0 hikey=127 pitch_keycenter=60 offset=100000\n')
    streamed, _ = p.render(path, [on(64)], 2.0, preloadFrames=4096)
    memory, _ = p.render(path, [on(64)], 2.0, stream=False)
    check(np.max(np.abs(streamed - memory)) < 1e-7, 'a start offset past the preload streams from the offset', report)
    path = p.sfz('stream-rt.sfz', '<region> sample=long.flac lokey=0 hikey=127 pitch_keycenter=60\n')
    events = [on(40 + i * 2, i * .1) for i in range(24)]
    _, meta = p.render(path, events, 6.0, preloadFrames=16384, realtime=True, offline=False, block=256)
    check(meta['underruns'] == 0 and meta['maxVoices'] == 24, 'real-time pacing: 24 FLAC streams, no underruns', report, underruns=meta['underruns'])


def soundfont(p, report):
    rate = 22050
    n = int(rate * .5)
    period = 50  # 441 Hz at 22050 Hz: whole periods loop seamlessly
    data = np.round(16000 * np.sin(2 * np.pi * np.arange(n) / period)).astype(np.int16)
    samples = [dict(name='sine441', data=data, rate=rate, root=69, correction=0, loop=(2000, 2000 + 100 * period))]
    lead_zone = [(43, (0, 127)), (54, 1), (48, 60), (17, -250), (58, 57), (52, 50), (53, 0)]
    instruments = [dict(name='Lead', zones=[[(38, 1200)], lead_zone]),
                   dict(name='Hat', zones=[[(43, (42, 42)), (57, 1), (53, 0)], [(43, (46, 46)), (57, 1), (53, 0)]])]
    presets = [dict(name='Pad', preset=0, bank=1, zones=[[(48, 60), (51, 1)], [(41, 0)]]),
               dict(name='Lead', preset=5, bank=0, zones=[[(41, 0)]]),
               dict(name='Kit', preset=0, bank=128, zones=[[(41, 1)]])]
    path = write_sf2(p.path('test.sf2'), samples, instruments, presets)
    info = p.info(path)
    check([x[0] for x in info['presets']] == ['Lead', 'Pad', 'Kit'] and info['presets'][0][1:] == [0, 5], 'presets sorted by bank/program', report,
          presets=info['presets'])
    r = info['regions'][0]
    check(r['keycenter'] == 57 and abs(r['tune'] - 50) < 1e-6 and abs(r['volume'] + 6) < 1e-6 and abs(r['pan'] + 50) < 1e-6
          and r['loop'] == 'loop_continuous' and abs(r['amp'][5] - 2.0) < 1e-3,
          'generators: overridingRootKey, fineTune, attenuation 60 cB = -6 dB, pan -250 = -50%, release 1200 tc = 2 s', report, region=str(r)[:240])
    y, _ = p.render(path, [on(69), off(69, 1.0)], 3.0, {'interpolation': 0})
    expected = 441 * 2 ** ((69 - 57) / 12) * 2 ** (50 / 1200)
    f = peak_frequency(y[at(.1):at(.9), 0])
    check(abs(cents(f, expected)) < .5, 'SF2 pitch: (69 - root 57) + 50 cents, 22.05 kHz sample at 48 kHz', report, measured=f, expected=float(expected))
    left, right = rms(y[at(.2):at(.8), 0]), rms(y[at(.2):at(.8), 1])
    peak = 16000 / 32768
    cc7 = 40 * np.log10(100 / 127)  # default modulator CC7 -> 960 cB concave; MIDI CC7 starts at 100
    check(abs(db(left) - db(peak / np.sqrt(2)) - (-6 + cc7)) < .1 and abs(db(right) - db(left) - db(np.sqrt(.5))) < .1,
          'SF2 level: attenuation -6 dB, CC7=100 default -4.15 dB, pan -50% (left full, right -3.01 dB)', report,
          left_db=db(left), right_db=db(right))
    full, _ = p.render(path, [cc(7, 1.0), on(69, .01)], .5, {'interpolation': 0})
    check(abs(db(rms(full[at(.2):at(.45), 0])) - db(peak / np.sqrt(2)) + 6) < .1, 'SF2 at CC7 = 127: exactly the -6 dB attenuation', report)
    ideal_len = at(.9) - at(.1)
    check(band_level(y[at(.1):at(.9), 0], 1500, 20000) / band_level(y[at(.1):at(.9), 0], 100, 1500) < 1e-6,
          'SF2 loop (sampleModes 1) over whole periods stays a pure tone past the sample end', report, frames=ideal_len)
    tail = 20 * np.log10(max(rms(y[at(1.5) - 240:at(1.5) + 240, 0]), 1e-12) / left)
    check(abs(tail + 25) < 1, 'SF2 release 2 s: -25 dB 0.5 s after note-off', report, level_db=float(tail))
    y, _ = p.render(path, [on(69)], .8, {'interpolation': 0}, program=1)
    pad = p.info(path, program=1)['regions'][0]
    check(abs(pad['volume'] + 12) < 1e-6 and abs(pad['tune'] - 150) < 1e-6 and abs(cents(peak_frequency(y[at(.1):at(.7), 0]), expected) - 100) < .6,
          'preset-level generators add to the instrument (attenuation +60 cB, coarseTune +1)', report, region=str(pad)[:200])
    y, _ = p.render(path, [on(46), on(42, .3)], .6, program=2)
    drop = band_level(y[at(.32):at(.55), 0], 1000, 3000)
    hat = p.info(path, program=2)['regions']
    check(len(hat) == 2 and hat[0]['offBy'] == hat[0]['group'] and np.isfinite(drop), 'exclusiveClass becomes a self-choking group', report)
    one, _ = p.render(path, [on(46)], .6, program=2)
    both, _ = p.render(path, [on(46), on(42, .3)], .6, program=2)
    check(abs(rms(both[at(.4):at(.55), 0]) - rms(one[at(.4):at(.55), 0])) / rms(one[at(.4):at(.55), 0]) < .01,
          'exclusive class: the second hat replaces the first (no sum)', report)


def analytic(x):
    """Analytic signal (FFT Hilbert transform). It wraps circularly: keep measurements away from the ends."""
    n = len(x)
    h = np.zeros(n); h[0] = 1; h[1:(n + 1) // 2] = 2
    if n % 2 == 0: h[n // 2] = 1
    return np.fft.ifft(np.fft.fft(x) * h)


def instantaneous_cents(x, reference):
    """Pitch trajectory (cents vs `reference`) of a near-pure tone: analytic-signal phase slope, 1 ms moving average."""
    phase = np.unwrap(np.angle(analytic(x)))
    f = np.convolve(np.diff(phase) * RATE / (2 * np.pi), np.ones(48) / 48, mode='same')
    return 1200 * np.log2(np.maximum(f, 1e-9) / reference)


def instantaneous_db(x):
    """Level trajectory (dB) of a near-pure tone: analytic-signal magnitude, 1 ms moving average."""
    return 20 * np.log10(np.convolve(np.abs(analytic(x)), np.ones(48) / 48, mode='same') + 1e-15)


def modulation(p, report):
    # A seamless looped 480 Hz tone (100 samples per period) isolates each modulator.
    write_wav(p.path('tone.wav'), sine(480, 1.0), loop=(0, RATE - 1))
    tone = '<region> sample=tone.wav key=60 loop_mode=loop_continuous '
    plain, _ = p.render(p.sfz('plain.sfz', tone + '\n'), [on(60)], 2.0, {'interpolation': 0})
    tone_env = lambda y: instantaneous_db(y[:, 0])
    base = float(np.median(tone_env(plain)[at(.1):at(1.9)]))
    level = lambda env, t: float(env[at(t)]) - base

    # amplfo: triangle starting at 0 rising, 5 Hz, +-6 dB: peaks at 0.05 + k*0.2 s, troughs at 0.15 + k*0.2 s.
    y, _ = p.render(p.sfz('amplfo.sfz', tone + 'amplfo_freq=5 amplfo_depth=6\n'), [on(60)], 2.0, {'interpolation': 0})
    env = tone_env(y)
    check(abs(level(env, 1.05) - 6) < .4 and abs(level(env, 1.15) + 6) < .4 and abs(level(env, .25) - 6) < .4,
          'amplfo 5 Hz, 6 dB: triangle from 0 rising, +6 dB at 0.05 + k/5 s, -6 dB half a period later', report,
          peak=level(env, 1.05), trough=level(env, 1.15))
    # delay 0.5 s then fade 0.5 s: flat before 0.5 s; the depth grows linearly (3 dB at 0.75 s), full from 1 s.
    y, _ = p.render(p.sfz('amplfo_delay.sfz', tone + 'amplfo_freq=5 amplfo_depth=6 amplfo_delay=0.5 amplfo_fade=0.5\n'), [on(60)], 2.0,
                    {'interpolation': 0})
    env = tone_env(y)
    flat = env[at(.05):at(.49)] - base
    # The LFO starts at the end of the delay: peaks at 0.55 + k/5 s, troughs at 0.65 + k/5 s.
    check(float(np.ptp(flat)) < .05 and abs(level(env, .75) - 3) < .4 and abs(level(env, 1.15) - 6) < .4 and abs(level(env, 1.05) + 6) < .4,
          'amplfo_delay 0.5 s holds the level, then the LFO starts at 0; amplfo_fade 0.5 s: half depth at 0.75 s, full after 1 s', report,
          before=float(np.ptp(flat)), at_075=level(env, .75), at_115=level(env, 1.15), at_105=level(env, 1.05))

    # pitchlfo: 4 Hz, +-100 cents; peak at 1/16 s + k/4 s.
    y, _ = p.render(p.sfz('pitchlfo.sfz', tone + 'pitchlfo_freq=4 pitchlfo_depth=100\n'), [on(60)], 2.0, {'interpolation': 0})
    c = instantaneous_cents(y[:, 0], 480)
    swing = c[at(.3):at(1.7)]
    check(abs(swing.max() - 100) < 3 and abs(swing.min() + 100) < 3 and abs(c[at(1.0625)] - 100) < 4 and abs(c[at(1.1875)] + 100) < 4,
          'pitchlfo 4 Hz, 100 cents: pitch swings +-100 cents, +100 at 1/16 s + k/4 s', report,
          high=float(swing.max()), low=float(swing.min()), at_peak=float(c[at(1.0625)]))

    # fillfo: lpf_2p at 480 Hz swept +-1200 cents at 2 Hz. |H(480)| = 1/sqrt((1-x^2)^2 + (x/Q)^2), x = 480/fc:
    # fc 960 (LFO +1, t = 0.125 + k/2) -> -0.26 dB; fc 240 (LFO -1, t = 0.375 + k/2) -> -12.30 dB.
    H = lambda x: -10 * np.log10((1 - x * x) ** 2 + (x / .70710678) ** 2)
    y, _ = p.render(p.sfz('fillfo.sfz', tone + 'fil_type=lpf_2p cutoff=480 fillfo_freq=2 fillfo_depth=1200\n'), [on(60)], 2.0,
                    {'interpolation': 0})
    env = tone_env(y)
    check(abs(level(env, 1.125) - H(.5)) < .4 and abs(level(env, 1.375) - H(2)) < .6,
          'fillfo 1200 cents: the cutoff swings an octave each way (-0.26 dB / -12.3 dB at 480 Hz)', report,
          high=level(env, 1.125), low=level(env, 1.375), expected=[float(H(.5)), float(H(2))])

    # pitcheg (SFZ: 100 dB per decay/release time): depth 1200, decay 0.5 s to 25 % (-12.04 dB at 60 ms) -> 300 cents.
    # At 30 ms the level is -6 dB (0.501): 601 cents. Release 0.2 s from note-off at 0.5 s: -10 dB after 20 ms -> 95 cents.
    # (The amp release is 1 s: the pitch envelope must use its own release time.)
    y, _ = p.render(p.sfz('pitcheg.sfz', tone + 'pitcheg_decay=0.5 pitcheg_sustain=25 pitcheg_depth=1200 pitcheg_release=0.2 ampeg_release=1\n'),
                    [on(60), off(60, .5)], 2.0, {'interpolation': 0})  # long render: the FFT phase estimate wraps at the ends
    c = instantaneous_cents(y[:, 0], 480)
    check(abs(c[at(.03)] - 1200 * 10 ** (-6 / 20)) < 20 and abs(c[at(.3)] - 300) < 2 and abs(c[at(.52)] - 300 * 10 ** (-10 / 20)) < 10
          and abs(c[at(.8)]) < 2,
          'pitcheg: depth 1200 cents, decay 100 dB per 0.5 s to sustain 25 % (300 cents); own release 0.2 s', report,
          at_30ms=float(c[at(.03)]), sustain=float(c[at(.3)]), release_20ms=float(c[at(.52)]), after=float(c[at(.8)]))

    # fileg uses its own release: cutoff 120 Hz, depth 2400 -> 480 Hz while held (-3.01 dB); fileg_release 0.05 s closes it
    # (fc 120: x = 4 -> -24.10 dB) while the amp releases over 2 s (-15 dB after 0.3 s): -36.1 dB vs the held level.
    y, _ = p.render(p.sfz('filegrel.sfz', tone + 'fil_type=lpf_2p cutoff=120 fileg_depth=2400 fileg_sustain=100 fileg_release=0.05 '
                                                  'ampeg_release=2\n'), [on(60), off(60, 1.0)], 2.0, {'interpolation': 0})
    env = tone_env(y)
    change = float(env[at(1.3)] - env[at(.9)])
    check(abs(change - (-15 + H(4) - H(1))) < .6, 'fileg_release is the filter envelope\'s own release time (not the amp\'s)', report,
          change=change, expected=float(-15 + H(4) - H(1)))

    # SF2: modulation LFO -> volume (60 cB = +-6 dB at 8.176 Hz), vibrato LFO -> pitch (+-50 cents), modulation envelope
    # -> pitch (1200 cents, decay 1 s to 0 %: linear, so 900 cents at 0.25 s and 600 at 0.5 s).
    rate = 22050
    data = np.round(16000 * np.sin(2 * np.pi * np.arange(rate) / 50)).astype(np.int16)  # 441 Hz, whole periods
    samples = [dict(name='sine441', data=data, rate=rate, root=69, loop=(1000, 1000 + 400 * 50))]
    zone = [(43, (0, 127)), (54, 1), (53, 0)]
    instruments = [dict(name='Plain', zones=[zone]), dict(name='Tremolo', zones=[[(13, 60)] + zone]),
                   dict(name='Vibrato', zones=[[(6, 50)] + zone]), dict(name='Sweep', zones=[[(7, 1200), (28, 0), (29, 1000)] + zone])]
    presets = [dict(name=i['name'], preset=n, bank=0, zones=[[(41, n)]]) for n, i in enumerate(instruments)]
    path = write_sf2(p.path('mod.sf2'), samples, instruments, presets)
    info = [p.info(path, program=n) for n in range(4)]
    check(all(not x['unsupported'] for x in info) and abs(info[1]['regions'][0]['lfos'][0][3] - 6) < 1e-6
          and abs(info[1]['regions'][0]['lfos'][0][2] - 8.176) < 1e-3 and abs(info[2]['regions'][0]['lfos'][1][4] - 50) < 1e-6
          and info[3]['regions'][0]['pitcheg'][6] == 1200 and info[3]['regions'][0]['pitcheg'][7] is True,
          'SF2 modLfoToVolume / vibLfoToPitch / modEnvToPitch are read (LFO at 8.176 Hz for 0 cents; linear modulation envelope)', report,
          tremolo=info[1]['regions'][0]['lfos'][0], sweep=info[3]['regions'][0]['pitcheg'])
    ref, _ = p.render(path, [on(69)], 1.5, {'interpolation': 0}, program=0)
    base = float(np.median(tone_env(ref)[at(.1):at(1.4)]))
    y, _ = p.render(path, [on(69)], 1.5, {'interpolation': 0}, program=1)
    env = tone_env(y)
    period = 1 / 8.176
    check(abs(level(env, period * 4.25) - 6) < .5 and abs(level(env, period * 4.75) + 6) < .5,
          'SF2 tremolo: modLfoToVolume 60 cB = +-6 dB at 8.176 Hz', report, peak=level(env, period * 4.25), trough=level(env, period * 4.75))
    y, _ = p.render(path, [on(69)], 1.5, {'interpolation': 0}, program=2)
    c = instantaneous_cents(y[:, 0], 441)[at(.3):at(1.2)]
    check(abs(c.max() - 50) < 3 and abs(c.min() + 50) < 3, 'SF2 vibrato: vibLfoToPitch 50 cents', report, high=float(c.max()), low=float(c.min()))
    y, _ = p.render(path, [on(69)], 1.5, {'interpolation': 0}, program=3)
    c = instantaneous_cents(y[:, 0], 441)
    check(abs(c[at(.25)] - 900) < 10 and abs(c[at(.5)] - 600) < 10 and abs(c[at(1.2)]) < 3,
          'SF2 modEnvToPitch 1200 cents with a linear 1 s decay: 900 cents at 0.25 s, 600 at 0.5 s, 0 after 1 s', report,
          at_025=float(c[at(.25)]), at_05=float(c[at(.5)]), after=float(c[at(1.2)]))


def large_library(p, report):
    # Libraries such as Salamander expand includes into half a megabyte of text; parsing must stay linear.
    folder = p.path('big'); folder.mkdir(exist_ok=True)
    write_wav(folder / 's.wav', sine(hz(60), .05))
    (folder / 'regions.txt').write_text(''.join(f'<region> key={k} sample=$NAME.wav tune=$T{k % 8} // region {k}\n' for k in range(128)),
                                        encoding='utf8')
    text = '#define $NAME s\n' + ''.join(f'#define $T{i} {i}\n' for i in range(8))
    text += ''.join(f'<group> lovel={2 * i + 1} hivel={2 * i + 2} #include "regions.txt"\n' for i in range(63))
    import time
    started = time.perf_counter()
    info = p.info(p.sfz('big/big.sfz', text))
    elapsed = time.perf_counter() - started
    tunes = {r['tune'] for r in info['regions'] if r['keys'][0] == 13}
    check(info['regionCount'] == 63 * 128 and info['sampleCount'] == 1 and tunes == {5.0} and not info['problems'] and elapsed < 10,
          '63 mid-line #includes of 128 regions (8064 regions, #define per region) load in well under 10 s', report,
          seconds=elapsed, regions=info['regionCount'])
    # Old Mac line endings (lone CR) still separate #define lines.
    path = p.path('big/cr.sfz')
    path.write_bytes(b'#define $K 64\r<region> key=$K sample=s.wav\r<region> key=65 sample=s.wav\r')
    info = p.info(path)
    check(info['regionCount'] == 2 and info['regions'][0]['keys'] == [64, 64], 'lone CR line endings', report, regions=info['regionCount'])


def specs(p, report):
    meta = p.call(dict(type='afm_multisample', mode='specs'))
    ids = [s['id'] for s in meta['specs']]
    check(len(ids) == meta['parameterCount'] == len(set(ids)), 'unique parameter IDs', report, count=len(ids))
    for s in meta['specs']:
        assert s['minimum'] <= s['initial'] <= s['maximum'], s['id']
        if s['choices']:
            assert len(s['choices']) == s['maximum'] - s['minimum'] + 1 and s['step'] == 1, s['id']
    check(True, 'defaults in range, choice counts match ranges', report)
    meta = p.call(dict(type='afm_multisample', mode='presets'))
    check(len(meta['presets']) >= 12 and not meta['problems'], 'factory playing styles are valid', report, count=len(meta['presets']))


def performance(p, report):
    t = np.arange(RATE * 6) / RATE
    write_wav(p.path('st.wav'), np.stack([.2 * np.sin(2 * np.pi * 261.63 * t), .2 * np.sin(2 * np.pi * 261.63 * t + 1)], axis=1))
    path = p.sfz('poly.sfz', '<region> sample=st.wav lokey=0 hikey=127 pitch_keycenter=60 fil_type=lpf_2p cutoff=3000 fileg_depth=1200 fileg_decay=1'
                             ' loop_mode=loop_continuous loop_start=1000 loop_end=200000\n')
    events = [cc(64, 1.0)] + [on(24 + (i * 7) % 80, i * .02, .3 + .7 * ((i * 37) % 100) / 100) for i in range(64)]
    y, meta = p.render(path, events, 4.0, {'polyphony': 64})
    check(meta['maxVoices'] == 64 and meta['peak'] < 16, '64 stereo voices with filters are finite and bounded', report, peak=meta['peak'])
    check(meta['blockMicrosMedian'] < meta['blockMicrosBudget'] * .25, '64 voices: median block < 25% of the real-time budget', report,
          median_us=meta['blockMicrosMedian'], budget_us=meta['blockMicrosBudget'])
    events = [cc(64, 1.0)] + [on(i % 128, i * .004) for i in range(256)]
    _, meta = p.render(path, events, 2.0, {'polyphony': 256})
    check(meta['blockMicrosMedian'] < meta['blockMicrosBudget'], '256 voices render faster than real time', report,
          median_us=meta['blockMicrosMedian'], budget_us=meta['blockMicrosBudget'], voices=meta['maxVoices'])
    _, meta = p.render(path, [on(60), dict(frame=at(.1), type='panic')], .3)
    check(meta['activeVoicesAtEnd'] == 0, 'panic silences every voice', report)


GROUPS = dict(specs=specs, parsing=parsing, pitch=pitch, velocity=velocity, roundrobin=round_robin, release=release, loops=loops,
              envelopes=envelopes, pedal=pedal, keymap=keymap, choke=choke, controllers=controllers, filters=filters,
              streaming=streaming, soundfont=soundfont, modulation=modulation, largelibrary=large_library, performance=performance)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--only', default=','.join(GROUPS))
    parser.add_argument('--report', type=Path, default=ROOT / '.runtime/builtin-multisample.json')
    args = parser.parse_args()
    player, results, failed = Player(), {}, []
    try:
        for name in args.only.split(','):
            report = []
            try:
                GROUPS[name](player, report)
            except Exception:
                failed.append(name)
                report.append(dict(error=traceback.format_exc()))
            results[name] = report
            print(f"{'FAIL' if name in failed else 'ok  '} {name}: " + '; '.join(
                f"{r['check']}" + ('' if r.get('passed', True) else ' [FAILED]') for r in report if 'check' in r), flush=True)
    finally:
        player.close()
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(results, ensure_ascii=False, indent=1), encoding='utf8')
    if failed:
        for name in failed:
            print(results[name][-1].get('error', ''))
        sys.exit(1)
    print('all multisample checks passed')


if __name__ == '__main__':
    main()
