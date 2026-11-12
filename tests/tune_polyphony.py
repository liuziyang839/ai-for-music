"""Tune on the declared tuning split, freeze selection, then open the holdout.

Uses production native sampler/ORT tensors and the production C++ decoder.
No Python model implementation, dataset download, or held-out parameter selection.
"""
import argparse
import hashlib
import itertools
import json
from pathlib import Path
import time

from test_analysis import ROOT, collect_polyphony_case, decode_polyphony_tensor, note_metrics, polyphony_cases

SELECTED=ROOT/'.runtime/analysis-B-selected.json'
DECODER=ROOT/'build/AFMBasicPitchTest_artefacts/Release/AFMBasicPitchTest.exe'

def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()

def save(path,value):
    path.write_text(json.dumps(value,ensure_ascii=False,indent=2)+'\n',encoding='utf8')

def corpus(exe,split):
    # Tuning cannot instantiate or inspect the held-out split.
    definitions=polyphony_cases(split)
    fingerprint=hashlib.sha256(json.dumps(definitions,sort_keys=True).encode()).hexdigest()
    root=ROOT/'.runtime'/f'analysis-B-{split}-corpus-{fingerprint[:8]}'
    root.mkdir(exist_ok=True)
    cases=[]
    for index,spec in enumerate(definitions):
        manifest=root/f'{index:02d}.json'
        if manifest.exists():
            row=json.loads(manifest.read_text(encoding='utf8'))
            assert row['spec']==spec and digest(Path(row['file']))==row['inputSha256']
        else:
            print('RENDER',split,spec['timbre'],spec['progression'],flush=True)
            row=collect_polyphony_case(exe,root/f'{index:02d}',spec)
            save(manifest,row)
        cases.append(row)
    return cases,fingerprint

def decode(row,settings):
    return decode_polyphony_tensor(row['result']['tensorFile'],settings,Path(row['file']).parent)

def summarize(rows):
    by_timbre={}
    for row in rows:
        name=row['corpus']['timbre']
        sums=by_timbre.setdefault(name,dict(truePositives=0,referenceCount=0,predictedCount=0))
        for key in sums:sums[key]+=row[key]
    for sums in by_timbre.values():
        tp,ref,pred=[sums[k] for k in ['truePositives','referenceCount','predictedCount']]
        sums.update(precision=tp/max(1,pred),recall=tp/max(1,ref),f1=2*tp/max(1,ref+pred))
    return by_timbre

def evaluate(cases,settings):
    groups=[[] for _ in settings]
    for row in cases:
        print('DECODE',row['spec']['timbre'],row['spec']['progression'],len(settings),'settings',flush=True)
        for group,result in zip(groups,decode(row,settings)):
            metrics=note_metrics(row['reference'],result['notes'])
            metrics.update(corpus=row['corpus'],inputSha256=row['inputSha256'],
                           suppressedHarmonics=result.get('suppressedHarmonics',0))
            group.append(metrics)
    return groups

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--phase',choices=['tune','holdout'],required=True)
    parser.add_argument('--exe',type=Path,default=ROOT/'app/AIForMusic.exe')
    args=parser.parse_args();began=time.monotonic()
    if args.phase=='tune':
        assert not SELECTED.exists(),'Selection is already frozen; archive an experiment explicitly before retuning'
        cases,fingerprint=corpus(args.exe,'tuning')
        settings=[dict(onsetThreshold=o,frameThreshold=f,minimumNoteFrames=m,independentOnsetThreshold=a)
                  for o,f,m,a in itertools.product([.4,.5,.6],[.25,.3,.4],[8,11,15],[.35,.5,.65])]
        groups=evaluate(cases,settings)
        candidates=[]
        for config,rows in zip(settings,groups):
            summary=summarize(rows)
            distance=abs(config['onsetThreshold']-.5)+abs(config['frameThreshold']-.3)+abs(config['minimumNoteFrames']-11)/100+abs(config['independentOnsetThreshold']-.5)
            candidates.append(dict(settings=config,byTimbre=summary,minimumF1=min(v['f1'] for v in summary.values()),
                macroF1=sum(v['f1'] for v in summary.values())/len(summary),distanceFromOfficial=distance))
        best=max(range(len(candidates)),key=lambda i:(candidates[i]['minimumF1'],candidates[i]['macroF1'],-candidates[i]['distanceFromOfficial']))
        report=dict(split='tuning',corpusSha256=fingerprint,executableSha256=digest(args.exe),decoderSha256=digest(DECODER),
            criterion='Max worst-timbre F1, then macro F1, then smallest distance from official thresholds',
            candidates=candidates,selectedIndex=best,selected=candidates[best],cases=groups[best],seconds=time.monotonic()-began)
        path=ROOT/'.runtime/analysis-B-tuning.json';save(path,report)
        save(SELECTED,dict(settings=settings[best],tuningReportSha256=digest(path),tuningCorpusSha256=fingerprint,
                           selectedBeforeHoldout=True,gridCandidateCount=len(settings)))
        print('FROZEN',json.dumps(report['selected']),flush=True)
    else:
        frozen=digest(SELECTED);selection=json.loads(SELECTED.read_text(encoding='utf8'))
        assert selection['selectedBeforeHoldout'] and digest(ROOT/'.runtime/analysis-B-tuning.json')==selection['tuningReportSha256']
        cases,fingerprint=corpus(args.exe,'holdout')
        rows=evaluate(cases,[selection['settings']])[0];summary=summarize(rows)
        passed=all(v['f1']>=.80 for v in summary.values()) and all(v['f1']>=.80 for v in rows)
        report=dict(split='holdout',corpusSha256=fingerprint,selectionSha256=frozen,settings=selection['settings'],
            minimumF1=.80,byTimbre=summary,cases=rows,passed=passed,seconds=time.monotonic()-began)
        assert digest(SELECTED)==frozen,'Selection changed after opening holdout'
        save(ROOT/'.runtime/analysis-B-holdout.json',report)
        print('HOLDOUT',passed,json.dumps(summary),flush=True)
        return 0 if passed else 1
    return 0

if __name__=='__main__':raise SystemExit(main())
