"""Acceptance tests for the sampler's per-zone reverse and velocity-to-cutoff (src/SamplerDSP.*), through the
AFMBuiltinDSPTest sampler fixture (the production SamplerEngine):

* reverse plays the start..end range backwards, sample for sample;
* with a loop, a reversed voice keeps looping the region the loop markers show (mirrored in its own time line);
* velocity -> cutoff lowers the filter's cutoff by filterVelocity * (1 - velocity) octaves: a half-velocity note with
  2 octaves renders exactly like the same note with the cutoff an octave lower and no velocity tracking.

    python tests/test_sampler_features.py
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_sampler_drums import SamplerDSP, np, stereo, tone  # noqa: E402


def check(ok, name, **values):
    print(('ok   ' if ok else 'FAIL ') + name, {k: (round(v, 6) if isinstance(v, float) else v) for k, v in values.items()}, flush=True)
    assert ok, name


def main():
    dsp = SamplerDSP()
    rate = 48000
    ramp = stereo(np.linspace(-.5, .5, rate, endpoint=False).astype('<f4'))   # value tells the position read
    forward, _ = dsp.run([(ramp, dict(root=60, release=0))], frames=rate // 2, events=[dict(frame=0, kind='on', note=60)])
    check(float(np.max(np.abs(forward[:, 0] - ramp[:rate // 2, 0]))) < 1e-6, 'forward playback reads the sample as it is')
    backward, _ = dsp.run([(ramp, dict(root=60, release=0, reverse=1))], frames=rate // 2, events=[dict(frame=0, kind='on', note=60)])
    expected = ramp[::-1, 0][:rate // 2]
    error = float(np.max(np.abs(backward[:, 0] - expected)))
    check(error < 1e-6, 'reverse plays start..end backwards, sample for sample', max_error=error)
    trimmed, _ = dsp.run([(ramp, dict(root=60, release=0, reverse=1, start=.25, end=.75))], frames=rate // 4, events=[dict(frame=0, kind='on', note=60)])
    expected = ramp[int(.25 * rate):int(.75 * rate), 0][::-1][:rate // 4]
    check(float(np.max(np.abs(trimmed[:, 0] - expected))) < 1e-6, 'reverse respects the start and end points')
    looped, _ = dsp.run([(ramp, dict(root=60, release=0, reverse=1, loop=1, loopStart=.2, loopEnd=.4, crossfade=0))], frames=rate * 2,
                        events=[dict(frame=0, kind='on', note=60)])
    later = looped[int(1.0 * rate):, 0]
    low, high = -.5 + .2, -.5 + .4
    check(float(later.min()) >= low - 1e-4 and float(later.max()) <= high + 1e-4 and np.mean(np.diff(later) < 0) > .9,
          'a reversed loop keeps playing the marked region (.2-.4 s), backwards', min=float(later.min()), max=float(later.max()))
    sine = tone(1000, 1, rate)
    tracked, _ = dsp.run([(sine, dict(root=60, filter=1, cutoff=2000, filterVelocity=2))], frames=rate // 2,
                         events=[dict(frame=0, kind='on', note=60, velocity=.5)])
    reference, _ = dsp.run([(sine, dict(root=60, filter=1, cutoff=1000, filterVelocity=0))], frames=rate // 2,
                           events=[dict(frame=0, kind='on', note=60, velocity=.5)])
    error = float(np.max(np.abs(tracked - reference)))
    check(error < 1e-5, 'velocity -> cutoff: half velocity with 2 octaves = the cutoff one octave down', max_error=error)
    full, _ = dsp.run([(sine, dict(root=60, filter=1, cutoff=2000, filterVelocity=2))], frames=rate // 2,
                      events=[dict(frame=0, kind='on', note=60, velocity=1.0)])
    plain, _ = dsp.run([(sine, dict(root=60, filter=1, cutoff=2000, filterVelocity=0))], frames=rate // 2,
                       events=[dict(frame=0, kind='on', note=60, velocity=1.0)])
    check(float(np.max(np.abs(full - plain))) < 1e-6, 'a full-velocity note keeps the set cutoff')
    print('all sampler feature checks passed')


if __name__ == '__main__':
    main()
