"""MCU acceptance uses only private injected ports and captured output bytes."""
import argparse
import hashlib
import json
from pathlib import Path
import time
import traceback

from test_midi_learn import cc, entries, inject, settled, target
from test_fader_live import setup_signal
from test_track_macros import configure as configure_macro
from test_v3 import ROOT, native_host, wait_until

REPORT = ROOT/'.runtime/midi-learn.json'


def configure(h, count=1):
    units = [{'id': 'unit'+str(i+1), 'name': 'MCU '+str(i+1), 'input': 'test:'+str(i+1),
              'output': 'test:out:'+str(i+1), 'extender': i > 0, 'enabled': True} for i in range(count)]
    h.client.call('midi_controller.configure', {'controllers': units})
    return units


def templates(exe):
    with native_host(exe, inputs=True, test_midi=True) as h:
        data = h.read('midi_controller.list')
        assert {t['id'] for t in data['templates']} == {'eight_knobs_transport', 'eight_faders'}
        tracks = [h.edit('track.add', {'kind': 'audio', 'name': 'T'+str(i)})['trackId'] for i in range(8)]
        h.client.call('midi_controller.apply_template', {'templateId': 'eight_faders', 'input': 'test:1'})
        assert len(entries(h)) == 8 and all(r['scope'] == 'global' for r in entries(h))
        cc(h, 7, 127, 0); settled(h)
        assert abs(h.track(tracks[7])['gainDb']+60) < .02
        row = entries(h)[7]
        h.edit('midi_map.update', {'id': row['id'], 'min': -24, 'takeover': 'jump'})
        cc(h, 7, 0); settled(h)
        assert abs(h.track(tracks[7])['gainDb']+24) < .02
        return {'workspace': str(h.workspace), 'globalEditableMappings': 8}


def knob_template(exe):
    with native_host(exe, inputs=True, test_midi=True) as h:
        tracks = [h.edit('track.add',{'kind':'audio','name':'Focus '+str(i)})['trackId'] for i in range(2)]
        macros = [[configure_macro(h,t,'Macro '+str(i),[]) for i in range(8)] for t in tracks]
        h.client.call('midi_map.focus',{'trackId':tracks[0]})
        h.client.call('midi_controller.apply_template',{'templateId':'eight_knobs_transport','input':'test:1'})
        assert len(entries(h)) == 14 and all(r['scope']=='global' for r in entries(h))
        cc(h,7,0,127); settled(h)
        assert abs(value(h,tracks[0],'macro:'+macros[0][7])-1) < 1e-6
        h.client.call('midi_map.focus',{'trackId':tracks[1]})
        cc(h,7,0,127); settled(h)
        assert abs(value(h,tracks[1],'macro:'+macros[1][7])-1) < 1e-6
        cc(h,80,127,0); assert h.read()['playing']
        cc(h,81,127,0); assert not h.read()['playing']
        return {'workspace':str(h.workspace),'globalEditableMappings':14,'focusTracks':tracks,'transportCC':[80,81]}


def value(h, track, lane='volume'):
    return next(p['value'] for p in h.read('automation.params', {'trackId': track}) if p['param'] == lane)


def note(h, number, device='test:1'):
    inject(h, (144, number, 127), (144, number, 0), device=device, spacing=10)
    time.sleep(.08)


def fader(h, strip, raw, device='test:1'):
    inject(h, (144, 104+strip, 127), (224+strip, raw & 127, raw >> 7), (144, 104+strip, 0), device=device, spacing=10)
    time.sleep(.1)


def capture(h):
    return h.read('test.midi.capture')['output']


def controls_feedback(exe):
    with native_host(exe, inputs=True, test_midi=True) as h:
        tracks = [h.edit('track.add', {'kind': 'audio', 'name': 'Alpha' if i == 0 else 'Ch'+str(i+1)})['trackId'] for i in range(8)]
        for track in tracks: h.edit('track.gain', {'trackId': track, 'db': 0})
        h.edit('transport.loop', {'enabled': False, 'startBeat': 0, 'endBeat': 16})
        h.edit('transport.metronome', {'enabled': False})
        configure(h)
        initial = capture(h)
        expected_motor = round(value(h, tracks[0])*16383)
        assert any(m['bytes'] == [224, expected_motor & 127, expected_motor >> 7] for m in initial), initial
        lcd = next(m['bytes'] for m in initial if m['bytes'][:7] == [240, 0, 0, 102, 20, 18, 0])
        assert len(lcd) == 120 and lcd[-1] == 247
        assert bytes(lcd[7:14]) == b'Alpha  ' and bytes(lcd[63:70]) == b'0.0    ', lcd
        assert any(m['bytes'] == [144, 93, 127] for m in initial)
        fader(h, 7, 8192)
        assert abs(value(h, tracks[7])-8192/16383) < 2e-6
        cc(h, 16, 1)
        assert abs(value(h, tracks[0], 'pan')-(.5+1/127)) < .0001
        cc(h, 16, 65)
        assert abs(value(h, tracks[0], 'pan')-.5) < .0001
        for n, field in ((0,'armed'), (8,'solo'), (16,'muted')):
            note(h, n)
            assert h.track(tracks[0])[field], (field, h.track(tracks[0]))
        note(h, 24)
        assert h.read('midi_map.list')['focus']['trackId'] == tracks[0]
        output = capture(h)
        for n in (0, 8, 16, 24): assert any(m['bytes'] == [144, n, 127] for m in output), (n, output)
        note(h, 86); assert h.read()['loop']['enabled']
        note(h, 89); assert h.read()['metronome']
        note(h, 94); assert h.read()['playing']
        note(h, 93); assert not h.read()['playing']
        note(h, 95); assert h.read()['recording']
        note(h, 93); assert not h.read()['recording']
        h.edit('transport.seek', {'beat': 4})
        cc(h, 60, 4); assert abs(h.read()['positionBeats']-5) < .01
        cc(h, 60, 68); assert abs(h.read()['positionBeats']-4) < .01
        diagnostics = h.read('midi_controller.list')
        assert diagnostics['droppedInput'] == diagnostics['droppedOutput'] == 0
        return {'workspace': str(h.workspace), 'fader': 8192, 'lcdBytes': lcd, 'ledNotes': [0,8,16,24], 'vpot': True, 'transportJog': True}


def touch_automation(exe):
    with native_host(exe, inputs=True, test_midi=True) as h:
        track = h.edit('track.add', {'kind': 'audio', 'name': 'Touch'})['trackId']
        h.edit('automation.set', {'trackId': track, 'param': 'volume', 'points': [{'beat': 0,'value':.5},{'beat':20,'value':.5}]})
        h.edit('track.automation_mode', {'trackId': track, 'mode':'touch'})
        configure(h)
        before = h.track(track)['automation']
        h.edit('transport.play'); time.sleep(.15); capture(h)
        inject(h, (144,104,127), (224,0,96), spacing=10)
        time.sleep(.7)
        assert h.track(track)['automationWriting'], 'Physical touch ended on a timeout'
        assert not any(m['bytes'][0] == 224 for m in capture(h)), 'Motor feedback moved a touched fader'
        release = h.read()['positionBeats']
        inject(h, (144,104,0))
        wait_until(lambda: not h.track(track)['automationWriting'], 'Physical release did not end Touch', timeout=.3)
        time.sleep(.1); h.edit('transport.stop')
        after = h.track(track)['automation']
        points = next(p['points'] for p in after if p['param'] == 'volume')
        end = max(p['beat'] for p in points if abs(p['value']-.5) > 1e-5)
        assert abs(end-release) < .1, (release,end,points)
        h.edit('edit.undo'); assert h.track(track)['automation'] == before
        h.edit('edit.redo'); assert h.track(track)['automation'] == after
        return {'workspace': str(h.workspace), 'heldSeconds': .7, 'endedWithout500msTimeout': True, 'undoSteps': 1, 'points': points}


def two_units(exe):
    with native_host(exe, inputs=True, test_midi=True) as h:
        tracks = [h.edit('track.add', {'kind':'audio','name':f'T{i+1:02d}'})['trackId'] for i in range(32)]
        configure(h, 2)
        first = capture(h)
        assert any(m['device'] == 'test:out:2' and m['bytes'][:6] == [240,0,0,102,21,18] for m in first)
        inject(h, [240,0,0,102,21,1,247], device='test:2'); time.sleep(.1)
        assert any(m['device']=='test:out:2' and m['bytes'][:7]==[240,0,0,102,21,18,0] for m in capture(h)), 'Device-ready did not resend LCD'
        fader(h, 7, 5000, 'test:2'); assert abs(value(h,tracks[15])-5000/16383) < 2e-6
        # Same burst: the bank change must precede the subsequent touch/fader.
        inject(h, (144,47,127), (144,47,0), (144,104,127), (224,32,96), (144,104,0))
        time.sleep(.15)
        assert h.read('midi_controller.list')['bank'] == 16
        assert abs(value(h,tracks[16])-12320/16383) < 2e-6
        fader(h,7,6000,'test:2'); assert abs(value(h,tracks[31])-6000/16383) < 2e-6
        note(h,49,'test:2'); assert h.read('midi_controller.list')['bank'] == 17
        fader(h,0,7000); assert abs(value(h,tracks[17])-7000/16383) < 2e-6
        note(h,48); assert h.read('midi_controller.list')['bank'] == 16
        note(h,24,'test:2'); assert h.read('midi_map.list')['focus']['trackId'] == tracks[24]
        note(h,46); assert h.read('midi_controller.list')['bank'] == 0
        return {'workspace': str(h.workspace), 'units':2, 'channels':16, 'bankStep':16, 'channelStep':1, 'sameBurstBankThenFader':True}


def persistence_validation(exe):
    settings = None
    with native_host(exe, inputs=True, test_midi=True) as h:
        track = h.edit('track.add',{'kind':'audio','name':'Persist'})['trackId']
        config = configure(h,2)
        before = h.read('midi_controller.list')['controllers']
        for invalid in ([config[0], {**config[1], 'input':'test:1'}], [{**config[0],'output':'unknown'}], [{**config[0],'enabled':'yes'}]):
            response = h.client.request('midi_controller.configure',{'controllers':invalid})
            assert not response['ok'], response
            assert h.read('midi_controller.list')['controllers'] == before
        h.edit('project.save'); project = h.read()['projectPath']; settings = h.workspace/'.runtime/settings'
        h.edit('project.open',{'path':project})
        fader(h,0,9000); assert abs(value(h,track)-9000/16383) < 2e-6
    with native_host(exe, inputs=True, test_midi=True, settings_dir=settings) as h:
        h.edit('project.open',{'path':project})
        assert len(h.read('midi_controller.list')['controllers']) == 2
        fader(h,0,10000); assert abs(value(h,track)-10000/16383) < 2e-6
        inject(h,(144,104,127),(224,0,64),spacing=10); time.sleep(.04)
        h.client.call('midi_controller.configure',{'controllers':[]})
        assert h.read('midi_controller.list')['controllers'] == []
        assert h.read('midi_controller.list')['bank'] == 0
        return {'workspace':str(h.workspace),'reopened':True,'malformedConfigAtomic':True,'removeWhileTouched':True}


def meters(exe):
    with native_host(exe, inputs=True, test_midi=True,audio_config={}) as h:
        setup_signal(h); configure(h)
        time.sleep(.2); output=capture(h)
        assert any(m['bytes']==[208,1] for m in output), output
        assert any(m['bytes']==[208,17] for m in output), output
        h.edit('transport.stop'); time.sleep(.1)
        output=capture(h)
        for code in (0,16): assert any(m['bytes']==[208,code] for m in output), output
        return {'workspace':str(h.workspace),'playingMeterBytes':[[208,1],[208,17]],'stoppedMeterBytes':[[208,0],[208,16]]}


def recording_restrictions(exe):
    with native_host(exe, inputs=True, test_midi=True) as h:
        track=h.edit('track.add',{'kind':'audio','name':'Record safely'})['trackId']
        h.edit('track.arm',{'trackId':track,'enabled':True}); configure(h)
        note(h,95); assert h.read()['recording']
        cc(h,60,1)
        state=h.read('midi_controller.list')
        assert state['controllers'][0]['error'], 'Rejected jog must be reported without escaping the input dispatcher'
        assert h.read()['recording'], 'Rejected navigation interrupted recording'
        note(h,93); assert not h.read()['recording']
        cc(h,60,1)
        assert not h.read('midi_controller.list')['controllers'][0]['error'], 'Valid control did not clear the prior rejection'
        return {'workspace':str(h.workspace),'recordingPreserved':True,'rejectionReported':True,'nextControlAccepted':True}


def pending_shutdown(exe):
    with native_host(exe, inputs=True, test_midi=True) as h:
        track=h.edit('track.add',{'kind':'audio','name':'Pending shutdown'})['trackId']
        configure(h)
        before=h.track(track)['gainDb']
        inject(h, {'bytes':[144,104,127],'delayMs':200}, {'bytes':[224,0,96],'delayMs':210},
               {'bytes':[144,104,0],'delayMs':60000})
        started=time.monotonic()
        h.client.call('test.midi.quiesce')
        elapsed=time.monotonic()-started
        assert elapsed < .5, ('Shutdown waited for a future MIDI event',elapsed)
        time.sleep(.25)
        assert h.track(track)['gainDb'] == before
        response=h.client.request('test.midi.inject',{'messages':[{'bytes':[224,0,64]}]})
        assert not response['ok'] and 'stopped' in response['error'], response
        h.edit('project.save')
        return {'workspace':str(h.workspace),'pendingEventDelayMs':60000,'stopSeconds':elapsed,'noPostStopInput':True}


CASES = {'templates': templates, 'knob_template':knob_template, 'controls_feedback':controls_feedback,'touch_automation':touch_automation,
         'two_units':two_units,'persistence_validation':persistence_validation,'meters':meters,'recording_restrictions':recording_restrictions,
         'pending_shutdown':pending_shutdown}


from realtime_lock import realtime_suite


@realtime_suite('pending_shutdown')
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--only')
    args = parser.parse_args()
    report = json.loads(REPORT.read_text(encoding='utf8')) if REPORT.exists() else {}
    report['executableSha256'] = hashlib.sha256(args.exe.read_bytes()).hexdigest()
    if not args.only:
        report['stageB'] = {'passed': False, 'cases': {}, 'executableSha256': report['executableSha256']}
    stage = report.setdefault('stageB', {'passed': False, 'cases': {}})
    stage.setdefault('cases', {})
    for name in (args.only.split(',') if args.only else CASES):
        print('START', name, flush=True)
        try:
            stage['cases'][name] = {'passed': True, 'result': CASES[name](args.exe)}
            print('PASS', name, flush=True)
        except Exception:
            stage['cases'][name] = {'passed': False, 'error': traceback.format_exc()}
            print(stage['cases'][name]['error'], flush=True)
        stage['passed'] = all(stage['cases'].get(k, {}).get('passed', False) for k in CASES)
        REPORT.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
    selected = args.only.split(',') if args.only else list(CASES)
    return 0 if selected and all(stage['cases'][name]['passed'] for name in selected) else 1


if __name__ == '__main__':
    raise SystemExit(main())
