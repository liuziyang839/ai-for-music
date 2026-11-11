"""Write must retain the source time of the first input on a constant plateau."""
import argparse
import json
from pathlib import Path
import time
import uuid

from test_automation_modes import live, target
from test_v3 import ROOT, native_host


def contract(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        track = h.edit('track.add', {'kind': 'audio', 'name': 'Constant Write'})['trackId']
        h.edit('track.pan', {'trackId': track, 'pan': .6})
        h.edit('automation.set', {'trackId': track, 'param': 'pan', 'points': [{'beat': 0, 'value': .8}, {'beat': 20, 'value': .8}]})
        h.edit('track.automation_mode', {'trackId': track, 'mode': 'write'})
        h.edit('transport.play')
        time.sleep(.25)
        revision = h.read()['revision']; key = uuid.uuid4().hex
        live(h, key, 'begin', target(track, 'track.pan'), revision=revision)
        reply = live(h, key, 'update', value=.6, revision=revision)
        time.sleep(.08)
        live(h, key, 'end', value=.6, revision=revision)
        time.sleep(.1)
        h.edit('transport.stop')
        points = next(p['points'] for p in h.track(track)['automation'] if p['param'] == 'pan')
        error = min(abs(p['beat']/2-reply['automationTimeSeconds']) for p in points if abs(p['value']-.8) < 1e-6)
        assert error <= .010001, ('Write timing exceeds 480 samples on constant first input', error, reply, points)
        return {'workspace': str(h.workspace), 'maxTimingErrorSamples': error*48000, 'points': points}


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT/'app/AIForMusic.exe')
    args = parser.parse_args()
    print(json.dumps(contract(args.exe), indent=2))
