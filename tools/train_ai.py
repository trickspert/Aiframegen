#!/usr/bin/env python3
"""Train the AI blend model (core/include/afg/ai.hpp) with plain numpy.

    train_ai.py <out_dir> <train.bin>... [--val val.bin] [--epochs N]

Input records come from `afg_aidata gen` (29 float32 each: 7x3 candidate colours,
t, w, err, eA, eB, 3 true colours). The model is a 26-32-32-7 MLP whose softmax
output mixes the 7 candidates; loss is Charbonnier on 0..1 colours. Writes
model.bin (raw float32 in AiModel order, for `afg_aidata eval`) and
ai_weights.inc (C++ initialiser for core/src/ai.cpp).
"""
import argparse
import os
import sys

import numpy as np

F, H, C = 26, 32, 7


def load(paths):
    arrs = [np.fromfile(p, dtype=np.float32).reshape(-1, 29) for p in paths]
    return np.concatenate(arrs, axis=0)


def features(r):
    cand = r[:, :21].reshape(-1, C, 3)
    t, w, err, ea, eb = (r[:, 21 + i] for i in range(5))
    f = np.concatenate([cand.reshape(-1, 21) / 255.0,
                        np.stack([t, w, np.minimum(err * 4, 1), np.minimum(ea * 4, 1), np.minimum(eb * 4, 1)], 1)], 1)
    return f.astype(np.float32), cand.astype(np.float32), r[:, 26:29].astype(np.float32)


class Model:
    def __init__(self, rng):
        self.p = {
            "w1": rng.normal(0, np.sqrt(2 / F) * 0.5, (H, F)).astype(np.float32), "b1": np.zeros(H, np.float32),
            "w2": rng.normal(0, np.sqrt(2 / H) * 0.5, (H, H)).astype(np.float32), "b2": np.zeros(H, np.float32),
            "w3": rng.normal(0, np.sqrt(1 / H) * 0.1, (C, H)).astype(np.float32), "b3": np.zeros(C, np.float32),
        }
        self.p["b3"][6] = 2.0  # start near the classic result
        self.m = {k: np.zeros_like(v) for k, v in self.p.items()}
        self.v = {k: np.zeros_like(v) for k, v in self.p.items()}
        self.step = 0

    def forward(self, f, cand):
        p = self.p
        z1 = f @ p["w1"].T + p["b1"]
        h1 = np.maximum(z1, 0)
        z2 = h1 @ p["w2"].T + p["b2"]
        h2 = np.maximum(z2, 0)
        z3 = h2 @ p["w3"].T + p["b3"]
        z3 = z3 - z3.max(1, keepdims=True)
        e = np.exp(z3)
        a = e / e.sum(1, keepdims=True)
        out = np.einsum("nc,ncx->nx", a, cand)
        return out, (f, h1, h2, a, cand)

    def backward(self, dout, cache):
        f, h1, h2, a, cand = cache
        p = self.p
        da = np.einsum("nx,ncx->nc", dout, cand)
        dz3 = a * (da - (a * da).sum(1, keepdims=True))
        g = {"w3": dz3.T @ h2, "b3": dz3.sum(0)}
        dh2 = (dz3 @ p["w3"]) * (h2 > 0)
        g["w2"], g["b2"] = dh2.T @ h1, dh2.sum(0)
        dh1 = (dh2 @ p["w2"]) * (h1 > 0)
        g["w1"], g["b1"] = dh1.T @ f, dh1.sum(0)
        return g

    def adam(self, g, lr, b1=0.9, b2=0.999, eps=1e-8):
        self.step += 1
        for k in self.p:
            self.m[k] = b1 * self.m[k] + (1 - b1) * g[k]
            self.v[k] = b2 * self.v[k] + (1 - b2) * g[k] ** 2
            mh = self.m[k] / (1 - b1 ** self.step)
            vh = self.v[k] / (1 - b2 ** self.step)
            self.p[k] -= (lr * mh / (np.sqrt(vh) + eps)).astype(np.float32)


def charb(d, eps=1e-3):
    return np.sqrt(d * d + eps * eps)


def evaluate(model, f, cand, gt, bs=65536):
    tot, base, n = 0.0, 0.0, 0
    for i in range(0, len(f), bs):
        out, _ = model.forward(f[i:i + bs], cand[i:i + bs])
        tot += np.abs(out - gt[i:i + bs]).sum()
        base += np.abs(cand[i:i + bs, 6] - gt[i:i + bs]).sum()
        n += out.size
    return tot / n, base / n


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("train", nargs="*")
    ap.add_argument("--val")
    ap.add_argument("--epochs", type=int, default=6)
    ap.add_argument("--lr", type=float, default=3e-3)
    ap.add_argument("--from-bin", help="skip training: export the given model.bin")
    a = ap.parse_args()
    rng = np.random.default_rng(1)
    order = ["w1", "b1", "w2", "b2", "w3", "b3"]
    shapes = {"w1": (H, F), "b1": (H,), "w2": (H, H), "b2": (H,), "w3": (C, H), "b3": (C,)}
    if a.from_bin:
        flat = np.fromfile(a.from_bin, dtype=np.float32)
        model = Model(rng)
        o = 0
        for k in order:
            n = int(np.prod(shapes[k]))
            model.p[k] = flat[o:o + n].reshape(shapes[k])
            o += n
        export(a.out, model, order)
        return 0
    f, cand, gt = features(load(a.train))
    print(f"{len(f)} training samples", flush=True)
    if a.val:
        vf, vc, vg = features(load([a.val]))
    model = Model(rng)
    bs = 8192
    steps = a.epochs * (len(f) // bs)
    s = 0
    for ep in range(a.epochs):
        perm = rng.permutation(len(f))
        for i in range(0, len(f) - bs + 1, bs):
            idx = perm[i:i + bs]
            out, cache = model.forward(f[idx], cand[idx])
            d = (out - gt[idx]) / 255.0
            dout = d / charb(d) / 255.0 / len(idx)
            g = model.backward(dout, cache)
            lr = a.lr * 0.5 * (1 + np.cos(np.pi * s / steps)) + 1e-5
            model.adam(g, lr)
            s += 1
        msg = f"epoch {ep + 1}/{a.epochs}"
        if a.val:
            l, b = evaluate(model, vf, vc, vg)
            msg += f"  val mean abs error {l:.3f} (classic {b:.3f}) /255"
        print(msg, flush=True)
    export(a.out, model, order)


def fmt(x):
    s = f"{float(x):.8g}"
    return s if ("." in s or "e" in s or "n" in s) else s + ".0"


def export(out, model, order):
    os.makedirs(out, exist_ok=True)
    np.concatenate([model.p[k].ravel() for k in order]).astype(np.float32).tofile(os.path.join(out, "model.bin"))

    def arr(x):
        if x.ndim == 1:
            return "{" + ", ".join(fmt(v) + "f" for v in x) + "}"
        return "{" + ",\n".join(arr(r) for r in x) + "}"

    with open(os.path.join(out, "ai_weights.inc"), "w") as fo:
        fo.write("// Trained by tools/train_ai.py on procedural scenes (afg_aidata). Do not edit.\n")
        fo.write(",\n".join(arr(model.p[k]) for k in order) + "\n")
    # GLSL: flat const arrays, row-major like AiModel.
    with open(os.path.join(out, "ai_weights.glsl"), "w") as fo:
        fo.write("// Trained by tools/train_ai.py (same weights as core/src/ai_weights.inc). Do not edit.\n")
        for k in order:
            v = model.p[k].ravel()
            fo.write(f"const float AI_{k.upper()}[{v.size}] = float[](" + ", ".join(fmt(x) for x in v) + ");\n")
    print("wrote", out)


if __name__ == "__main__":
    sys.exit(main())
