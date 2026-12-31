# SPDX-License-Identifier: MIT
"""Check the released checkpoint, INT8 export and one training step without images."""
import hashlib
import json
import tempfile
from pathlib import Path

import torch

import model
import train

HERE = Path(__file__).resolve().parent


def main():
    torch.manual_seed(0)
    torch.set_num_threads(2)
    net = model.load_birdeye()
    scales = json.loads((HERE / "scales.json").read_text(encoding="utf8"))
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp)
        _, blob = model.export_v32(net, scales, out)
        if blob != (HERE.parent / "v32_weights.bin").read_bytes():
            raise ValueError("Different INT8 weights")
        exported = json.loads((out / "v32_meta.json").read_text(encoding="utf8"))
        if exported != json.loads((HERE.parent / "v32_meta.json").read_text(encoding="utf8")):
            raise ValueError("Different INT8 metadata")
    print("INT8 SHA-256", hashlib.sha256(blob).hexdigest())
    sample = torch.rand(2, 3, 96, 144) * 2 - 1
    rep = train.EdgeNetV32_E7(net).train()
    optimizer = torch.optim.AdamW(rep.parameters(), lr=1e-5)
    loss = train.compute_loss_e7_birdeye(rep(sample), [[(2, 0.4, 0.5, 0.1, 0.1)], []])
    if not torch.isfinite(loss):
        raise ValueError("Non-finite training loss")
    loss.backward()
    optimizer.step()
    rep.eval()
    with torch.no_grad():
        torch.testing.assert_close(rep(sample), rep.fold_to_v32()(sample), rtol=1e-4, atol=1e-4)
    print("Training step and branch folding passed")


if __name__ == "__main__":
    main()
