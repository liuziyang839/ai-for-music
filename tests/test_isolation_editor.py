"""Native owned-window and deferred-close check; no mouse/keyboard automation."""
import argparse
import ctypes
from ctypes import wintypes
import json
import hashlib
from pathlib import Path
import subprocess
import sys
import time
import uuid
from concurrent.futures import ThreadPoolExecutor

from test_isolation_phase1 import ROOT,scan,add_effect,isolation,mode
from test_v3 import Bridge,wait_until
sys.path.insert(0,str(ROOT/'ai'))
from client import HostClient

u=ctypes.windll.user32
CALLBACK=ctypes.WINFUNCTYPE(wintypes.BOOL,wintypes.HWND,wintypes.LPARAM)
u.EnumWindows.argtypes=[CALLBACK,wintypes.LPARAM]
u.GetWindowThreadProcessId.argtypes=[wintypes.HWND,ctypes.POINTER(wintypes.DWORD)]
u.GetWindow.argtypes=[wintypes.HWND,wintypes.UINT];u.GetWindow.restype=wintypes.HWND
u.IsWindowVisible.argtypes=[wintypes.HWND];u.IsWindow.argtypes=[wintypes.HWND]
u.PostMessageW.argtypes=[wintypes.HWND,wintypes.UINT,wintypes.WPARAM,wintypes.LPARAM]

def windows(pid):
    result=[]
    @CALLBACK
    def collect(hwnd,_):
        found=wintypes.DWORD();u.GetWindowThreadProcessId(hwnd,ctypes.byref(found))
        if found.value==pid and u.IsWindowVisible(hwnd):result.append(int(hwnd))
        return True
    u.EnumWindows(collect,0)
    return result


def main():
    parser=argparse.ArgumentParser();parser.add_argument('--exe',type=Path,default=ROOT/'app/AIForMusic.exe');args=parser.parse_args()
    fixture=next((ROOT/'build/AFMCrashTest_artefacts').glob('**/AFM Crash Test.vst3'))
    workspace=ROOT/'.runtime'/('isolation-editor-'+uuid.uuid4().hex[:8]);workspace.mkdir()
    endpoint=workspace/'.runtime/session.json'
    process=subprocess.Popen([str(args.exe),'--test-inputs','--workspace',str(workspace),
        '--settings-dir',str(workspace/'.runtime/settings')],cwd=ROOT,creationflags=subprocess.CREATE_NO_WINDOW)
    report=dict(workspace=str(workspace),passed=False,executableSha256=hashlib.sha256(args.exe.read_bytes()).hexdigest())
    try:
        wait_until(lambda:endpoint.exists(),'GUI host did not start',timeout=30)
        host=Bridge(HostClient(endpoint),workspace)
        parent=wait_until(lambda:windows(process.pid),'Host main window unavailable',timeout=20)[0]
        assert host.read()['audioDevice']=='Hosted Device'
        desc=scan(host,fixture,'AFM Crash Test');track,instance=add_effect(host,desc,'per_instance')
        child=isolation(host,instance)['pid'];undo=host.read()['undo']
        host.edit('plugin.editor',{'instanceId':instance})
        wait_until(lambda:isolation(host,instance).get('editorOpen'),'Child editor did not open',timeout=15)
        popup=wait_until(lambda:[h for h in windows(child) if int(u.GetWindow(h,4) or 0)==parent],
                         'Child window is not owned by real host HWND',timeout=10)[0]
        assert child!=process.pid and host.read()['undo']==undo
        host.edit('plugin.editor',{'instanceId':instance,'open':False})
        wait_until(lambda:not u.IsWindow(popup),'Child editor did not close',timeout=10)
        mode(host,instance,'in_process')
        revision=host.read()['revision']
        with ThreadPoolExecutor(max_workers=1) as pool:
            pending=pool.submit(host.client.request,'plugin.isolation.set',{'instanceId':instance,'mode':'per_instance'},
                                expected_revision=revision)
            time.sleep(.01)
            # WM_CLOSE only targets this test's main HWND. It exercises deferred
            # quit while remote creation pumps messages, with no desktop clicks.
            u.PostMessageW(parent,0x0010,0,0)
            response=pending.result(timeout=45)
            assert response.get('ok'),response
        process.wait(timeout=35);assert process.returncode==0,process.returncode
        report.update(passed=True,parentPid=process.pid,childPid=child,parentHwnd=parent,childHwnd=popup,
                      nativeOwnerVerified=True,editorClosed=True,deferredQuit=True)
    except Exception as error:
        report['error']=str(error);raise
    finally:
        if process.poll() is None:process.terminate();process.wait(timeout=15)
        (ROOT/'.runtime/isolation-phase1-editor.json').write_text(json.dumps(report,indent=2),encoding='utf-8')

if __name__=='__main__':main()
