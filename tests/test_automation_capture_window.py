"""Exercise audio-window calibration while a private metrics file cannot be replaced."""
import argparse
import ast
from contextlib import contextmanager
import ctypes as c
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import threading
import time
import traceback
from unittest.mock import patch

import test_automation_modes as automation
from test_v3 import ROOT, native_host


def run(exe, legacy=False):
    owned=[];threads=[];leases=[];injected=False
    @contextmanager
    def leased_host(*args,**kwargs):
        nonlocal injected
        with native_host(*args,**kwargs) as h:
            owned.append(h.workspace)
            request=h.client.request
            def intercept(method,params=None,**kw):
                nonlocal injected
                if not injected and method=='parameter.live' and (params or {}).get('phase')=='update':
                    injected=True
                    ready=threading.Event();lease={};leases.append(lease)
                    def hold():
                        kernel=c.WinDLL('kernel32',use_last_error=True)
                        kernel.CreateFileW.argtypes=[c.c_wchar_p,c.c_uint32,c.c_uint32,c.c_void_p,c.c_uint32,c.c_uint32,c.c_void_p]
                        kernel.CreateFileW.restype=c.c_void_p
                        kernel.CloseHandle.argtypes=[c.c_void_p]
                        path=h.workspace/'.runtime/test-inputs.json'
                        handle=kernel.CreateFileW(str(path),0x80000000,3,None,3,0x80,None)
                        if handle==c.c_void_p(-1).value:
                            lease['error']=str(c.WinError(c.get_last_error()));ready.set();return
                        try:
                            lease.update(path=str(path),begin=time.perf_counter())
                            ready.set();time.sleep(.35)
                            lease['end']=time.perf_counter()
                        finally:kernel.CloseHandle(handle)
                    thread=threading.Thread(target=hold);threads.append(thread);thread.start()
                    assert ready.wait(3) and 'error' not in lease,lease
                return request(method,params,**kw)
            h.client.request=intercept
            yield h
    if legacy:
        source=subprocess.check_output(['git','show','c7075df:tests/test_automation_modes.py'],cwd=ROOT,text=True,encoding='utf8')
        node=next(n for n in ast.parse(source).body if isinstance(n,ast.FunctionDef) and n.name=='audio_contract')
        namespace=dict(automation.__dict__,native_host=leased_host)
        exec(compile(ast.Module(body=[node],type_ignores=[]),'legacy_automation_audio_contract','exec'),namespace)
        function=namespace['audio_contract']
    else:function=automation.audio_contract
    try:
        with patch.object(automation,'native_host',leased_host):
            try:result=dict(passed=True,measurements=function(exe))
            except Exception as error:
                result=dict(passed=False,error=traceback.format_exc(),measurements=getattr(error,'measurements',{}))
                if legacy and isinstance(error,AssertionError) and len(error.args)==1:
                    failure=error.args[0]
                    if (isinstance(failure,tuple) and len(failure)==2 and failure[0]=='off'
                            and isinstance(failure[1],list) and failure[1]
                            and all(isinstance(row,dict) and 'db' in row and 'frame' in row for row in failure[1])):
                        result['measurements']=dict(mode=failure[0],during=failure[1],
                            maximumDuringErrorDb=max(abs(row['db']+24) for row in failure[1]))
                        result['expectedLegacyHoldFailure']=result['measurements']['maximumDuringErrorDb']>=.1
    finally:
        for thread in threads:thread.join(timeout=3);assert not thread.is_alive()
        for directory in owned:
            assert directory.resolve().is_relative_to((ROOT/'.runtime').resolve())
            shutil.rmtree(directory)
    assert injected and all('error' not in row and row['end']-row['begin']>=.34 for row in leases),leases
    result.update(executableSha256=hashlib.sha256(exe.read_bytes()).hexdigest(),
                  legacySampling=legacy,leases=leases,thresholdsChanged=False)
    return result


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--exe',type=Path,default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--legacy',action='store_true')
    parser.add_argument('--report',type=Path,required=True)
    options=parser.parse_args()
    report=run(options.exe,options.legacy)
    options.report.write_text(json.dumps(report,indent=2),encoding='utf8')
    print('Legacy sampling:',options.legacy,'audio contract passed:',report['passed'])
    assert report['passed'] is not options.legacy,report.get('error')
    if options.legacy:
        assert report.get('expectedLegacyHoldFailure'),report.get('error')
