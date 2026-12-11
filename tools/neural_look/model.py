"""Aero Neural Look: HDRNet-style photoreal enhancement network.

A small CNN looks at a 256x128 copy of the frame and predicts a bilateral grid
(16x8 cells x 8 luma bins) of 3x4 affine colour transforms; every full-resolution
pixel picks its transform by position and a learned luma-like guide (trilinear
"slice") and applies it. Architecture after Gharbi et al., "Deep Bilateral
Learning for Real-Time Image Enhancement" (SIGGRAPH 2017), which ran at 1080p in
real time on a 2017 phone. Because the output is a local affine function of the
input, the game's geometry and detail are kept by construction: the network can
re-light and re-grade, not hallucinate.

The GPU shaders (shaders/nl_*.comp) and the C++ reference (core/src/neural_look.cpp)
implement exactly this forward pass; keep them in sync.
"""
import torch
import torch.nn as nn
import torch.nn.functional as F

NC = 12         # 3x4 affine coefficients

# Sizes. "phone": what runs at 120 Hz on a phone GPU (187k weights). "xl": for PCs
# (about 4x the weights, 2x the low-res input, a 32x16x16 grid).
CONFIGS = {
    "phone": dict(ch=(8, 16, 32, 64), feat=64, nb=8, lw=256, lh=128),
    "xl": dict(ch=(16, 32, 64, 128), feat=128, nb=16, lw=512, lh=256),
}
NB = CONFIGS["phone"]["nb"]
LW, LH = CONFIGS["phone"]["lw"], CONFIGS["phone"]["lh"]


def conv(ci, co, s=1):
    return nn.Conv2d(ci, co, 3, stride=s, padding=1)


class NeuralLook(nn.Module):
    def __init__(self, size="phone"):
        super().__init__()
        cfg = CONFIGS[size]
        self.size, self.cfg = size, cfg
        a, b, c, d = cfg["ch"]
        f, nb = cfg["feat"], cfg["nb"]
        self.nb, self.lw, self.lh = nb, cfg["lw"], cfg["lh"]
        self.c1, self.c2, self.c3, self.c4 = conv(3, a, 2), conv(a, b, 2), conv(b, c, 2), conv(c, d, 2)
        self.l1, self.l2 = conv(d, f), conv(f, f)
        self.g1, self.g2 = conv(d, f, 2), conv(f, f, 2)
        self.f1, self.f2 = nn.Linear(f, f), nn.Linear(f, f)
        self.fuse = nn.Conv2d(f, NC * nb, 1)
        self.gw1, self.gw2 = nn.Linear(3, 8), nn.Linear(8, 1)
        # Start as the identity: every bin holds [I | 0].
        nn.init.normal_(self.fuse.weight, 0, 1e-3)
        ident = torch.tensor([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0], dtype=torch.float32)
        with torch.no_grad():
            self.fuse.bias.copy_(ident.repeat_interleave(nb))  # channel = k * nb + z

    def grid(self, lo):
        x = F.relu(self.c1(lo))
        x = F.relu(self.c2(x))
        x = F.relu(self.c3(x))
        f = F.relu(self.c4(x))
        loc = self.l2(F.relu(self.l1(f)))
        g = F.relu(self.g2(F.relu(self.g1(f))))
        g = g.mean(dim=(2, 3))
        g = self.f2(F.relu(self.f1(g)))
        fused = F.relu(loc + g[:, :, None, None])
        gr = self.fuse(fused)  # B, NC*NB, gh, gw
        b, _, gh, gw = gr.shape
        return gr.view(b, NC, self.nb, gh, gw)

    def guide(self, full):
        x = full.permute(0, 2, 3, 1)  # B H W 3
        g = torch.sigmoid(self.gw2(F.relu(self.gw1(x))))
        return g[..., 0]  # B H W

    def forward(self, full, lo=None):
        if lo is None:
            lo = F.adaptive_avg_pool2d(full, (self.lh, self.lw) if full.shape[3] >= full.shape[2] else (self.lw, self.lh))
        gr = self.grid(lo)
        b, _, h, w = full.shape
        gz = self.guide(full)
        ys = (torch.arange(h, dtype=full.dtype) + 0.5) / h * 2 - 1
        xs = (torch.arange(w, dtype=full.dtype) + 0.5) / w * 2 - 1
        yy, xx = torch.meshgrid(ys, xs, indexing="ij")
        coords = torch.stack([xx.expand(b, h, w), yy.expand(b, h, w), gz * 2 - 1], dim=-1)[:, None]  # B 1 H W 3
        A = F.grid_sample(gr, coords, mode="bilinear", padding_mode="border", align_corners=False)[:, :, 0]  # B 12 H W
        A = A.view(b, 3, 4, h, w)
        out = (A[:, :, 0] * full[:, 0:1] + A[:, :, 1] * full[:, 1:2] + A[:, :, 2] * full[:, 2:3] + A[:, :, 3])
        return out.clamp(0, 1), gr


class PatchD(nn.Module):
    def __init__(self):
        super().__init__()
        sn = nn.utils.spectral_norm
        self.net = nn.Sequential(
            sn(nn.Conv2d(3, 32, 4, 2, 1)), nn.LeakyReLU(0.2),
            sn(nn.Conv2d(32, 64, 4, 2, 1)), nn.LeakyReLU(0.2),
            sn(nn.Conv2d(64, 128, 4, 2, 1)), nn.LeakyReLU(0.2),
            sn(nn.Conv2d(128, 1, 3, 1, 1)))

    def forward(self, x):
        return self.net(x)


ORDER = ["c1", "c2", "c3", "c4", "l1", "l2", "g1", "g2", "f1", "f2", "fuse", "gw1", "gw2"]


def export(model, path, header=False):
    """Raw float32: for each layer in ORDER, weight (PyTorch layout) then bias.
    header=True prefixes int32 magic 'NLK2' and c1 c2 c3 c4 feat nb lw lh (PC model files)."""
    import numpy as np
    parts = []
    if header:
        c = model.cfg
        hdr = np.array([0x324B4C4E, *c["ch"], c["feat"], c["nb"], c["lw"], c["lh"]], dtype=np.int32)
    for n in ORDER:
        m = getattr(model, n)
        parts += [m.weight.detach().numpy().ravel(), m.bias.detach().numpy().ravel()]
    a = np.concatenate(parts).astype(np.float32)
    with open(path, "wb") as fo:
        if header:
            fo.write(hdr.tobytes())
        fo.write(a.tobytes())
    return a.size
