"""Load production React App against a private copy of Project-4-01. No desktop automation."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import uuid
from sync_benchmark import ROOT, generate, run


def hashes(folder):
    return {str(p.relative_to(folder)): hashlib.sha256(p.read_bytes()).hexdigest() for p in folder.rglob('*') if p.is_file()}


from realtime_lock import realtime_suite


@realtime_suite()
def main():
    parser=argparse.ArgumentParser();parser.add_argument('--synthetic',action='store_true');args=parser.parse_args()
    original=Path('E:/Workplace/AI for music/Project-4-01-Import/Project-4-01')
    before=hashes(original) if not args.synthetic else None
    workspace=ROOT/'.runtime'/('sync-project-ui-'+uuid.uuid4().hex[:8])
    project=workspace/'Projects/Project-4-01'
    if args.synthetic:generate(project,200,5000,200000)
    else:shutil.copytree(original,project)
    runtime=workspace/'.runtime';runtime.mkdir(parents=True)
    (runtime/'recent.txt').write_text(str(project/'project.aimusic'),encoding='utf-8')
    # Bundle production components/store together with the test, preserving one store instance.
    bundle=runtime/'harness.js'
    subprocess.run(['node',str(ROOT/'ui/node_modules/esbuild/bin/esbuild'),str(ROOT/'tests/sync_ui_harness.tsx'),
        '--bundle','--format=esm','--jsx=automatic','--jsx-import-source='+str(ROOT/'ui/node_modules/react'),
        '--define:process.env.NODE_ENV="production"','--outfile='+str(bundle)],check=True,cwd=ROOT)
    page='<!doctype html><html><head><link rel="stylesheet" href="/styles.css"></head><body><div id="root"></div><script type="module" src="/harness.js"></script></body></html>'
    try:
        result = run(ROOT/'app/AIForMusic.exe', workspace, page=page, project=project/'project.aimusic',
                     resources={'/harness.js': bundle.read_bytes(), '/styles.css': (ROOT/'ui/src/styles.css').read_bytes()})
        result.update(workspace=str(workspace),originalUnchanged=before is None or before==hashes(original))
        assert result['originalUnchanged'],'Original project changed'
        report='sync-large-ui-verification.json' if args.synthetic else 'sync-project-ui-verification.json'
        (ROOT/'.runtime'/report).write_text(json.dumps(result,indent=2),encoding='utf-8')
        print(json.dumps(result))
    finally:
        assert before is None or before==hashes(original),'Original project changed'


if __name__=='__main__':main()
