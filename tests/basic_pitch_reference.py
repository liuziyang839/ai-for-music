"""Run unmodified official Basic Pitch in a disposable reference venv.

This script is test-only; the native application never starts Python.
"""
import hashlib
import importlib.metadata
import json
from pathlib import Path
import struct
import sys
import time

import numpy as np
import onnxruntime as ort
from basic_pitch.inference import Model, run_inference
from basic_pitch.note_creation import model_output_to_notes


def main():
    config=json.loads(Path(sys.argv[1]).read_text(encoding='utf8'))
    model=Model(config['model'])
    options=ort.SessionOptions()
    options.intra_op_num_threads=options.inter_op_num_threads=1
    options.graph_optimization_level=ort.GraphOptimizationLevel.ORT_ENABLE_EXTENDED
    model.model=ort.InferenceSession(config['model'],sess_options=options,providers=['CPUExecutionProvider'])
    began=time.monotonic()
    outputs=run_inference(config['input'],model)
    inference_seconds=time.monotonic()-began
    _,events=model_output_to_notes(outputs,onset_thresh=.5,frame_thresh=.3,min_note_len=11,
                                  include_pitch_bends=False,melodia_trick=True)
    reference=sorted([dict(startSeconds=float(s),endSeconds=float(e),pitch=int(p),velocity=int(np.round(127*a)))
                      for s,e,p,a,_ in events],key=lambda n:(n['startSeconds'],n['pitch'],n['endSeconds']))
    raw=Path(config['tensorFile']).read_bytes()
    assert raw[:8]==b'AFMBP001'
    count,=struct.unpack_from('<i',raw,8)
    values=np.frombuffer(raw,dtype='<f4',offset=12)
    native={'note':values[:count*88].reshape(count,88),'onset':values[count*88:count*176].reshape(count,88),
            'contour':values[count*176:].reshape(count,264)}
    tensor_diffs={}
    for name in native:
        assert outputs[name].shape==native[name].shape,(name,outputs[name].shape,native[name].shape)
        delta=np.abs(outputs[name]-native[name])
        tensor_diffs[name]=dict(shape=list(native[name].shape),maximumAbsoluteDifference=float(np.max(delta)),
                                meanAbsoluteDifference=float(np.mean(delta)))
    predicted=config['nativeNotes'];same=len(predicted)==len(reference)
    timing=[];velocities=[]
    if same:
        for a,b in zip(predicted,reference):
            same=bool(same and a['pitch']==b['pitch'])
            timing.extend([abs(a[k]-b[k]) for k in ['startSeconds','endSeconds']])
            velocities.append(abs(a['velocity']-b['velocity']))
    report=dict(officialVersion=importlib.metadata.version('basic-pitch'),runtimeVersion=ort.__version__,
                inputSha256=hashlib.sha256(Path(config['input']).read_bytes()).hexdigest(),
                modelSha256=hashlib.sha256(Path(config['model']).read_bytes()).hexdigest(),
                officialInferenceSeconds=inference_seconds,tensors=tensor_diffs,officialNotes=reference,
                nativeCount=len(predicted),officialCount=len(reference),samePitchesAndEventCount=same,
                maximumEventTimeDifferenceSeconds=max(timing,default=0),maximumVelocityDifference=max(velocities,default=0),
                packages={name:importlib.metadata.version(name) for name in ['basic-pitch','onnxruntime','numpy','librosa','scipy','pretty_midi','mir_eval','resampy']})
    report['passed']=bool(same and max(timing,default=0)<1e-6 and max(velocities,default=0)==0 and
                          all(v['maximumAbsoluteDifference']<=1e-5 for v in tensor_diffs.values()))
    Path(config['report']).write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf8')
    print('Official comparison:',report['passed'],'events',len(reference),'max tensor difference',
          max(v['maximumAbsoluteDifference'] for v in tensor_diffs.values()))
    return 0 if report['passed'] else 1


if __name__=='__main__':raise SystemExit(main())
