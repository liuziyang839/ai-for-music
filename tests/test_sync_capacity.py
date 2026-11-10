"""Exercise ordinary command-layer edits after the project already has 200 tracks."""
import json
import struct
import subprocess
import sys
import time
import uuid
from sync_benchmark import ROOT, generate
sys.path.insert(0,str(ROOT/'ai'))
from client import HostClient


def main():
    workspace=ROOT/'.runtime'/('sync-capacity-'+uuid.uuid4().hex[:8])
    project=workspace/'Projects/Large';generate(project,200,200,8000)
    runtime=workspace/'.runtime';runtime.mkdir(parents=True)
    (runtime/'recent.txt').write_text(str(project/'project.aimusic'),encoding='utf-8')
    child=subprocess.Popen([str(ROOT/'app/AIForMusic.exe'),'--headless','--workspace',str(workspace),
        '--settings-dir',str(runtime/'settings')],cwd=ROOT,creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        endpoint=runtime/'session.json';deadline=time.monotonic()+45
        while not endpoint.exists():
            assert child.poll() is None and time.monotonic()<deadline
            time.sleep(.05)
        client=HostClient(endpoint);revision=client.call('session.get')['revision']
        initial=client.call('session.sync')['result']['state']
        def edit(method,params):
            nonlocal revision
            reply=client.call(method,params,expected_revision=revision)
            revision=reply['revision'];return reply['result']
        added=edit('track.add',{'name':'Added at 200','kind':'audio'})['trackId']
        edit('track.duplicate',{'trackId':added})
        track=b'\x00\x90\x3c\x60\x83\x60\x80\x3c\x00\x00\xff\x2f\x00'
        source=workspace/'capacity.mid'
        source.write_bytes(struct.pack('>4sIHHH',b'MThd',6,0,1,480)+b'MTrk'+struct.pack('>I',len(track))+track)
        imported=edit('midi.import',{'path':str(source)})
        assert imported['trackIds']
        full=client.call('session.get')['result'];assert len(full['tracks'])==203
        patch=client.call('session.sync',{'baseRevision':initial['syncRevision']})['result']
        assert patch['kind']=='patch' and len(patch['state']['tracks'])==3
        report={'ok':True,'tracks':len(full['tracks']),'checks':['add at 200 tracks','duplicate above 200 tracks','MIDI import above 200 tracks','only three new track metadata upserts in coalesced patch'],'workspace':str(workspace)}
        (ROOT/'.runtime/sync-capacity-verification.json').write_text(json.dumps(report,indent=2))
        print(json.dumps(report))
    finally:
        child.terminate()
        try:child.wait(15)
        except subprocess.TimeoutExpired:child.kill();child.wait()


if __name__=='__main__':main()
