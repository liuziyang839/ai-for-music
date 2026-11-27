"""Export Beat This! small0 from the published checkpoint and verify ONNX logits."""
import argparse
from pathlib import Path

import numpy as np
import onnx
import onnxruntime
import torch
from beat_this.inference import load_model
from beat_this.preprocessing import LogMelSpect


class BeatThisSpectrum(torch.nn.Module):
    def __init__(self, checkpoint):
        super().__init__()
        self.model = load_model(str(checkpoint))
        self.register_buffer("filters", LogMelSpect().spect_class.mel_scale.fb)

    def forward(self, magnitude):
        prediction = self.model(torch.log1p((magnitude @ self.filters) * 31.25))
        return prediction["beat"], prediction["downbeat"]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("checkpoint", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    torch.set_num_threads(1)
    torch.manual_seed(0)
    model = BeatThisSpectrum(args.checkpoint).eval()
    axes = {name: {1: "frames"} for name in ("magnitude", "beat", "downbeat")}
    with torch.no_grad():
        torch.onnx.export(model, torch.rand(1, 96, 513), str(args.output), opset_version=17,
                          dynamo=False, input_names=["magnitude"], output_names=["beat", "downbeat"],
                          dynamic_axes=axes)
        onnx.checker.check_model(str(args.output))
        options = onnxruntime.SessionOptions()
        options.intra_op_num_threads = 1
        session = onnxruntime.InferenceSession(str(args.output), sess_options=options, providers=["CPUExecutionProvider"])
        for length in (16, 96, 451, 1500):
            signal = torch.rand(1, length, 513)
            expected = model(signal)
            measured = session.run(None, {"magnitude": signal.numpy()})
            for ref, actual in zip(expected, measured):
                np.testing.assert_allclose(ref.numpy(), actual, atol=2e-4, rtol=2e-4)
            print(length, max(float(np.max(np.abs(ref.numpy() - actual))) for ref, actual in zip(expected, measured)))


if __name__ == "__main__":
    main()
