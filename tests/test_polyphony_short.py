"""Rapid-note production acceptance; only frozen settings may open holdout."""
import argparse
import hashlib
import json
from pathlib import Path
import time

from test_analysis import ROOT, collect_polyphony_case, decode_polyphony_tensor, job, native_host
from polyphony_short_corpus import short_polyphony_cases, rapid_metrics, summarize_rapid


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def corpus(exe, split, selected=None):
    definitions = short_polyphony_cases(split)
    fingerprint = hashlib.sha256(json.dumps(definitions, sort_keys=True).encode()).hexdigest()
    root = ROOT / '.runtime' / f'polyphony-short-{split}-corpus-{fingerprint[:8]}'
    root.mkdir(exist_ok=True)
    rows = []
    for index, spec in enumerate(definitions):
        if selected is not None and index not in selected:
            continue
        manifest = root / f'{index:02d}.json'
        if manifest.exists():
            row = json.loads(manifest.read_text(encoding='utf8'))
            assert row['spec'] == spec and digest(Path(row['file'])) == row['inputSha256']
            assert digest(Path(row['result']['tensorFile'])) == row['tensorSha256']
        else:
            print('RENDER', split, spec['timbre'], spec['progression'], spec['rhythm'], flush=True)
            row = collect_polyphony_case(exe, root / f'{index:02d}', spec)
            row['tensorSha256'] = digest(Path(row['result']['tensorFile']))
            manifest.write_text(json.dumps(row, indent=2) + '\n', encoding='utf8')
        rows.append(row)
    return rows, fingerprint


def summarize(rows):
    by_timbre = summarize_rapid(rows)
    by_rhythm = summarize_rapid(rows, 'rhythm')
    return dict(byTimbre=by_timbre, byRhythm=by_rhythm,
                minimumF1=min(v['f1'] for v in by_timbre.values()),
                minimumShortRecall=min(v['shortRecall'] for v in by_timbre.values()),
                passed=all(v['f1'] >= .80 and v['shortRecall'] >= .90 for v in by_timbre.values()))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    parser.add_argument('--split', choices=['tuning', 'holdout'], default='holdout')
    parser.add_argument('--only', help='Comma-separated frozen corpus indices')
    parser.add_argument('--report', type=Path, default=ROOT / '.runtime/polyphony-short-production.json')
    args = parser.parse_args()
    started = time.monotonic()
    selection = ROOT / 'tests/fixtures/polyphony-short-selection.json'
    frozen = json.loads(selection.read_text(encoding='utf8'))
    assert frozen['selectedBeforeHoldout']
    selected = {int(value) for value in args.only.split(',')} if args.only else None
    if selected is not None and (not selected or not selected <= set(range(len(short_polyphony_cases(args.split))))):
        parser.error('Unknown frozen corpus index')
    rows, fingerprint = corpus(args.exe, args.split, selected)
    assert fingerprint == frozen[f'{args.split}CorpusSha256'], 'Corpus differs from the frozen split'
    scored = []
    # Reuse only immutable PCM/tensors, never cached production note results.
    # Every acceptance run executes the current application's real worker.
    with native_host(args.exe) as h:
        for row in rows:
            spec = row['spec']
            print('PRODUCTION', spec['timbre'], spec['progression'], spec['rhythm'], flush=True)
            result, _, _ = job(h, 'analysis.audio_to_midi', dict(path=row['file'], mode='harmony'))
            assert result['ok'] and result['sensitivity'] == .5, result
            settings_match = all(abs(result['decoderSettings'][k] - v) < 1e-6 for k, v in frozen['settings'].items())
            decoded = decode_polyphony_tensor(row['result']['tensorFile'], [frozen['settings']], Path(row['file']).parent)[0]
            same = result['notes'] == decoded['notes']
            scored.append(dict(rapid_metrics(row['reference'], result['notes']), corpus=row['corpus'],
                               inputSha256=row['inputSha256'], settingsMatchFrozen=settings_match,
                               productionNotesEqualFrozenDecoded=same, decoderSettings=result['decoderSettings']))
    result = dict(split=args.split, corpusSha256=fingerprint, executableSha256=digest(args.exe),
                  selectionSha256=digest(selection), cases=scored, **summarize(scored), seconds=time.monotonic() - started)
    result['passed'] = result['passed'] and all(r['settingsMatchFrozen'] and r['productionNotesEqualFrozenDecoded'] for r in scored)
    args.report.write_text(json.dumps(result, indent=2) + '\n', encoding='utf8')
    print(json.dumps({k: v for k, v in result.items() if k != 'cases'}), flush=True)
    return 0 if result['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
