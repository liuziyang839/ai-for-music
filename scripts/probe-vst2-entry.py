"""Windows x64 VST2 entry-only diagnostic; no audio devices or GUI.
Run in its own process: python scripts/probe-vst2-entry.py path/to/plugin.dll
Logs callbacks and first-chance access violation memory mapping without handling it.
"""
import ctypes as c,sys
assert c.sizeof(c.c_void_p) == 8, "x64 Python required"
if len(sys.argv) != 2:
 raise SystemExit("Usage: python scripts/probe-vst2-entry.py path/to/x64-plugin.dll")
from pathlib import Path
I=c.c_int; P=c.c_void_p; L=c.c_ssize_t
CB=c.CFUNCTYPE(L,P,I,I,L,P,c.c_float)
class Effect(c.Structure):
 _fields_=[('magic',I),('dispatcher',P),('process',P),('setParameter',P),('getParameter',P),('numPrograms',I),('numParams',I),('numInputs',I),('numOutputs',I),('flags',I),('r1',P),('r2',P),('initialDelay',I),('realQualities',I),('offQualities',I),('ratio',c.c_float),('object',P),('user',P),('uniqueID',I),('version',I),('replacing',P),('doubleReplacing',P),('future',c.c_char*56)]
@CB
def callback(e,op,idx,val,ptr,opt):
 print('callback',op,flush=True)
 if op==1:return 2400
 if op==16:return 44100
 if op==17:return 512
 if op in (32,33):c.memmove(ptr,b'JUCE\0',5);return 1
 return 0
class Rec(c.Structure):
 _fields_=[('code',c.c_uint32),('flags',c.c_uint32),('next',P),('address',P),('count',c.c_uint32),('info',c.c_size_t*15)]
class EP(c.Structure):
 _fields_=[('record',c.POINTER(Rec)),('context',P)]
class MBI(c.Structure):
 _fields_=[('base',P),('allocation',P),('allocProtect',c.c_uint32),('partition',c.c_uint16),('size',c.c_size_t),('state',c.c_uint32),('protect',c.c_uint32),('type',c.c_uint32)]
@c.WINFUNCTYPE(c.c_long,c.POINTER(EP))
def exception(ep):
 r=ep.contents.record.contents
 if r.code==0xc0000005:
  m=MBI();c.windll.kernel32.VirtualQuery(P(r.info[1]),c.byref(m),c.sizeof(m))
  name=c.create_unicode_buffer(2048);c.windll.psapi.GetMappedFileNameW(P(-1),P(r.info[1]),name,2048);print('mapped',name.value,'code',c.string_at(r.address,24).hex(),flush=True)
  print('AV',hex(r.address),'access',r.info[0],hex(r.info[1]),'base',hex(m.allocation or 0),'RVA',hex(r.address-dll._handle),'target RVA',hex(r.info[1]-dll._handle),'protect',hex(m.protect),flush=True)
 return 0
c.windll.kernel32.AddVectoredExceptionHandler(1,exception)
c.windll.ole32.OleInitialize(None)
dll=c.CDLL(sys.argv[1]);entry=dll.VSTPluginMain;entry.argtypes=[CB];entry.restype=c.POINTER(Effect)
print('entry',flush=True);e=entry(callback);print('created',e.contents.numParams,flush=True)