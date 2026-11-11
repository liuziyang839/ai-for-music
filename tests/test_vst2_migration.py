"""Explicit Ildaeil migration acceptance using a private one-track project copy."""
import hashlib
import json
import shutil
import traceback
from pathlib import Path
from test_vst2 import ROOT, CASES, scan, warm_main
from test_v3 import native_host
from test_isolation_real_plugins import PROJECT_COPY, ILDAEIL_BUNDLE, load_template, wait_running, instance, scan as scan_named
from test_isolation_phase1 import render, compare


def main():
    report = {'executableSha256': hashlib.sha256((ROOT/'app/AIForMusic.exe').read_bytes()).hexdigest(), 'source': str(PROJECT_COPY), 'sourceSha256': hashlib.sha256(PROJECT_COPY.read_bytes()).hexdigest()}
    try:
        with native_host(ROOT/'app/AIForMusic.exe', inputs=True) as h:
            report['workspace'] = str(h.workspace)
            bundle = h.workspace/'Plugins/Ildaeil-Synth.vst3'
            shutil.copytree(ILDAEIL_BUNDLE, bundle)
            wrapper = scan_named(h, bundle, 'Ildaeil-Synth')
            scan(h, CASES['agml2'])
            track, device = load_template(h, wrapper, PROJECT_COPY, '3681', report)
            h.edit('plugin.builtin', {'trackId': track, 'type': 'eq'})
            h.edit('track.add', {'name': 'Position sentinel', 'kind': 'audio'})
            layout = {'tracks': [t['id'] for t in h.read()['tracks']], 'plugins': [p['id'] for p in h.track(track)['plugins']]}
            h.edit('automation.set', {'trackId': track, 'param': device+':wet level', 'points': [{'beat': 0, 'value': .8}, {'beat': 8, 'value': .6}]})
            h.edit('project.save')
            baseline_manifest = h.read()['projectPath']
            h.edit('project.save_as', {'path': str(h.workspace/'Converted')})
            warm_main(h)
            before = render(h)
            report['wrapperRepeat'] = compare(before, render(h))
            result = h.edit('plugin.convert_to_vst2', {'instanceId': device})
            report['conversion'] = result
            assert layout == {'tracks': [t['id'] for t in h.read()['tracks']], 'plugins': [p['id'] for p in h.track(track)['plugins']]}
            report['trackAndPluginPositionPreserved'] = True
            assert result['instanceId'] == device and result['format'] == 'VST2'
            wait_running(h, device)
            unchanged = h.read()
            try:
                h.edit('plugin.convert_to_vst2', {'instanceId': device})
                raise AssertionError('Native plugin conversion should be rejected')
            except RuntimeError as error:
                assert 'Ildaeil' in str(error)
            assert h.read()['revision'] == unchanged['revision'] and h.read()['undo'] == unchanged['undo']
            report['unsupportedLeavesProjectUnchanged'] = True
            native = render(h)
            report['conversionWaveform'] = compare(before, native)
            assert max(abs(x) for x in native[1]) > .001
            assert instance(h, device)['name'] == 'Ample Guitar M II Lite'
            h.edit('edit.undo')
            wait_running(h, device)
            assert 'Ildaeil' in instance(h, device)['name']
            report['undoWaveform'] = compare(before, render(h))
            h.edit('edit.redo')
            wait_running(h, device)
            assert instance(h, device)['name'] == 'Ample Guitar M II Lite'
            h.edit('project.save')
            manifest = h.read()['projectPath']
            h.edit('project.open', {'path': manifest})
            wait_running(h, device)
            warm_main(h)
            report['reopenWaveform'] = compare(native, render(h))
            h.edit('project.open', {'path': baseline_manifest})
            wait_running(h, device)
            h.edit('plugin.enable', {'instanceId': device, 'enabled': False})
            h.edit('plugin.convert_to_vst2', {'instanceId': device})
            assert not instance(h, device)['enabled']
            h.edit('edit.undo')
            assert 'Ildaeil' in instance(h, device)['name'] and not instance(h, device)['enabled']
            report['bypassPreservedAndUndoable'] = True
            report['undoRestoresWrapper'] = True
            report['stableInstanceId'] = True
            report['status'] = 'passed' if all(report[k]['differentSamples'] == 0 for k in ('conversionWaveform','undoWaveform','reopenWaveform')) else 'waveform_difference_requires_explanation'
    except Exception as error:
        report.update(status='failed', error=str(error), traceback=traceback.format_exc())
    assert report['sourceSha256'] == hashlib.sha256(PROJECT_COPY.read_bytes()).hexdigest(), 'Source project changed'
    (ROOT/'.runtime/vst2-migration.json').write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding='utf-8')
    print(report['status'], report.get('error',''), flush=True)
    return 0 if report['status'] == 'passed' else 1

if __name__ == '__main__':
    raise SystemExit(main())
