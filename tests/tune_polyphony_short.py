"""Independent short-note experiment; old analysis-B evidence is never replaced."""
import argparse
import hashlib
import itertools
import json
from pathlib import Path
import time

from test_analysis import ROOT, decode_polyphony_tensor
from tune_polyphony import corpus as sustained_corpus
from test_polyphony_short import corpus, digest, summarize
from polyphony_short_corpus import rapid_metrics, summarize_rapid

SELECTED = ROOT / '.runtime/polyphony-short-selected.json'
TUNING = ROOT / '.runtime/polyphony-short-tuning.json'
DECODER = ROOT / 'build/AFMBasicPitchTest_artefacts/Release/AFMBasicPitchTest.exe'
SOURCES = ['src/BasicPitch.cpp', 'src/AnalysisTypes.h', 'tests/BasicPitchTest.cpp',
           'tests/polyphony_short_corpus.py', 'tests/test_polyphony_short.py', 'tests/tune_polyphony_short.py',
           'tests/test_analysis.py']


def save(path, value):
    path.write_text(json.dumps(value, indent=2) + '\n', encoding='utf8')


def source_hashes():
    return {p: digest(ROOT / p) for p in SOURCES}


def evaluate(cases, settings):
    groups = [[] for _ in settings]
    for row in cases:
        print('DECODE', row['spec']['timbre'], row['spec']['progression'], row['spec'].get('rhythm', 'sustained'),
              len(settings), 'settings', flush=True)
        results = decode_polyphony_tensor(row['result']['tensorFile'], settings, Path(row['file']).parent)
        for group, result in zip(groups, results):
            group.append(dict(rapid_metrics(row['reference'], result['notes']), corpus=row['corpus'],
                              inputSha256=row['inputSha256'], decoderSettings=result['decoderSettings'],
                              suppressedHarmonics=result.get('suppressedHarmonics', 0)))
    return groups


def summary(rows):
    rapid = [r for r in rows if 'rhythm' in r['corpus']]
    sustained = [r for r in rows if 'rhythm' not in r['corpus']]
    result = summarize(rapid)
    result['sustainedByTimbre'] = summarize_rapid(sustained)
    result['minimumSustainedCaseF1'] = min(r['f1'] for r in sustained)
    result['passed'] = result['passed'] and result['minimumSustainedCaseF1'] >= .80
    result['macroF1'] = sum(r['f1'] for r in rows) / len(rows)
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--phase', choices=['tune', 'holdout'], required=True)
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    args = parser.parse_args()
    started = time.monotonic()
    if args.phase == 'tune':
        assert not SELECTED.exists(), 'Selection is frozen; do not retune this experiment'
        cases, fingerprint = corpus(args.exe, 'tuning')
        sustained, old_fingerprint = sustained_corpus(args.exe, 'tuning')
        settings = [dict(onsetThreshold=o, frameThreshold=f, minimumNoteFrames=m, independentOnsetThreshold=a)
                    for o, f, m, a in itertools.product([.3, .4, .5], [.2, .3, .4], [2, 3, 4, 6, 8, 11, 15], [.35, .5, .65])]
        groups = evaluate(cases + sustained, settings)
        candidates = []
        for config, rows in zip(settings, groups):
            distance = abs(config['onsetThreshold'] - .5) + abs(config['frameThreshold'] - .3) + \
                       abs(config['minimumNoteFrames'] - 11) / 100 + abs(config['independentOnsetThreshold'] - .5)
            candidates.append(dict(settings=config, **summary(rows), distanceFromOfficial=distance))
        best = max(range(len(candidates)), key=lambda i: (candidates[i]['passed'],
            candidates[i]['minimumShortRecall'], min(candidates[i]['minimumF1'], candidates[i]['minimumSustainedCaseF1']),
            candidates[i]['macroF1'], -candidates[i]['distanceFromOfficial']))
        report = dict(split='tuning', corpusSha256=fingerprint, sustainedCorpusSha256=old_fingerprint,
                      executableSha256=digest(args.exe), decoderSha256=digest(DECODER), sourceHashes=source_hashes(),
                      criterion='Both gates first; worst short recall; worst rapid/sustained F1; macro F1; distance from official',
                      candidates=candidates, selectedIndex=best, selected=candidates[best], cases=groups[best],
                      seconds=time.monotonic() - started)
        save(TUNING, report)
        print('BEST TUNING', json.dumps(report['selected']), flush=True)
        if not report['selected']['passed']:
            print('NO CANDIDATE PASSES; selection not frozen, holdout remains unopened', flush=True)
            return 1
        save(SELECTED, dict(settings=settings[best], tuningReportSha256=digest(TUNING),
                           tuningCorpusSha256=fingerprint, sustainedCorpusSha256=old_fingerprint,
                           selectedBeforeHoldout=True, gridCandidateCount=len(settings),
                           decoderSha256=digest(DECODER), sourceHashes=source_hashes(),
                           executableSha256=digest(args.exe)))
    else:
        frozen = digest(SELECTED)
        selection = json.loads(SELECTED.read_text(encoding='utf8'))
        assert selection['selectedBeforeHoldout'] and digest(TUNING) == selection['tuningReportSha256']
        assert digest(DECODER) == selection['decoderSha256'] and source_hashes() == selection['sourceHashes'], \
            'Decoder or corpus changed after selection'
        cases, fingerprint = corpus(args.exe, 'holdout')
        sustained, old_fingerprint = sustained_corpus(args.exe, 'holdout')
        rows = evaluate(cases + sustained, [selection['settings']])[0]
        report = dict(split='holdout', corpusSha256=fingerprint, sustainedCorpusSha256=old_fingerprint,
                      selectionSha256=frozen, settings=selection['settings'], minimumRequiredF1=.80,
                      minimumRequiredShortRecall=.90, cases=rows, **summary(rows), seconds=time.monotonic() - started)
        assert digest(SELECTED) == frozen and source_hashes() == selection['sourceHashes']
        save(ROOT / '.runtime/polyphony-short-holdout.json', report)
        print('HOLDOUT', json.dumps({k: v for k, v in report.items() if k != 'cases'}), flush=True)
        return 0 if report['passed'] else 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
