#!/usr/bin/env python3
"""Unpaired game -> photo training of the Neural Look network (CPU is enough).

    train.py --game DIR... --photo DIR... --out DIR [--iters N]

Generator: model.NeuralLook (bilateral grid of affine transforms). Discriminator:
spectrally normalised PatchGAN on 256x128 crops, LSGAN loss. Regularisers keep the
result anchored to the game: luma-gradient structure, low-pass colour anchor and
grid total variation (smooth over space and luma -> no blotches, stable over time).
"""
import argparse
import copy
import glob
import math
import os
import random
import sys
import time

import numpy as np
import torch
import torch.nn.functional as F
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from model import CONFIGS, NeuralLook, PatchD, export  # noqa: E402


LW, LH = 256, 128  # training crop size (set from --size in main)


def load_dir(d, n_crops, label_filter=False):
    out = []
    files = sorted(glob.glob(os.path.join(d, "*.jpg")) + glob.glob(os.path.join(d, "*.png")))
    for f in files:
        try:
            im = Image.open(f).convert("RGB")
        except Exception:
            continue
        if label_filter and len(set(im.resize((64, 32)).getdata())) < 64:
            continue  # segmentation label maps, not frames
        w, h = im.size
        for _ in range(n_crops):
            s = random.uniform(0.6, 1.0) if n_crops > 1 else 1.0
            cw = int(w * s)
            ch = min(h, cw // 2)
            cw = ch * 2
            x0 = random.randint(0, w - cw)
            y0 = random.randint(0, h - ch)
            c = im.crop((x0, y0, x0 + cw, y0 + ch)).resize((LW, LH), Image.BICUBIC)
            out.append(np.asarray(c, dtype=np.uint8))
    return out


def batch(pool, n):
    b = np.stack([pool[random.randrange(len(pool))] for _ in range(n)]).astype(np.float32) / 255.0
    t = torch.from_numpy(b).permute(0, 3, 1, 2)
    flip = torch.rand(n) < 0.5
    t[flip] = t[flip].flip(3)
    return t


def lum(x):
    return 0.299 * x[:, 0:1] + 0.587 * x[:, 1:2] + 0.114 * x[:, 2:3]


def grads(x):
    return x[..., :, 1:] - x[..., :, :-1], x[..., 1:, :] - x[..., :-1, :]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--game", nargs="+", required=True)
    ap.add_argument("--photo", nargs="+", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--iters", type=int, default=3000)
    ap.add_argument("--bs", type=int, default=12)
    ap.add_argument("--w_struct", type=float, default=0.5)
    ap.add_argument("--w_color", type=float, default=0.4)
    ap.add_argument("--w_tv", type=float, default=0.02)
    ap.add_argument("--w_chroma", type=float, default=0.0, help="low-pass chroma anchor (keeps the game's hues)")
    ap.add_argument("--size", default="phone", choices=sorted(CONFIGS))
    ap.add_argument("--crop", type=int, default=0, help="training crop width (default: the model's low-res width)")
    a = ap.parse_args()
    random.seed(0)
    torch.manual_seed(0)
    global LW, LH
    LW = a.crop or CONFIGS[a.size]["lw"]
    LH = LW // 2
    os.makedirs(a.out, exist_ok=True)
    game = []
    for d in a.game:
        big = "gta" in d
        game += load_dir(d, 4 if big else 1, label_filter=big)
    photo = []
    for d in a.photo:
        photo += load_dir(d, 4)
    print(f"game crops {len(game)}, photo crops {len(photo)}", flush=True)
    hold = game[:16]
    game = game[16:]
    G, D = NeuralLook(a.size), PatchD()
    Gema = copy.deepcopy(G)  # exponential moving average of G: the exported model (stable, no late-run colour swings)
    for q in Gema.parameters():
        q.requires_grad_(False)
    og = torch.optim.Adam(G.parameters(), 2e-4, betas=(0.5, 0.999))
    od = torch.optim.Adam(D.parameters(), 2e-4, betas=(0.5, 0.999))
    t0 = time.time()
    for it in range(1, a.iters + 1):
        lr = 2e-4 * 0.5 * (1 + math.cos(math.pi * (it - 1) / a.iters))  # cosine decay
        for o in (og, od):
            for gp in o.param_groups:
                gp["lr"] = lr
        x, y = batch(game, a.bs), batch(photo, a.bs)
        out, gr = G(x)
        ld = ((D(y) - 1) ** 2).mean() + (D(out.detach()) ** 2).mean()
        od.zero_grad()
        ld.backward()
        od.step()
        adv = ((D(out) - 1) ** 2).mean()
        gx, gy = grads(lum(out))
        hx, hy = grads(lum(x))
        struct = (gx - hx).abs().mean() + (gy - hy).abs().mean()
        color = (F.avg_pool2d(out, 8) - F.avg_pool2d(x, 8)).abs().mean()
        po, px = F.avg_pool2d(out, 8), F.avg_pool2d(x, 8)
        chroma = ((po - lum(po)) - (px - lum(px))).abs().mean()
        tv = sum((t.abs().mean() for t in (gr[:, :, 1:] - gr[:, :, :-1], gr[:, :, :, 1:] - gr[:, :, :, :-1],
                                             gr[..., 1:] - gr[..., :-1])))
        lg = adv + a.w_struct * struct + a.w_color * color + a.w_tv * tv + a.w_chroma * chroma
        og.zero_grad()
        lg.backward()
        og.step()
        with torch.no_grad():
            dec = min(0.999, (1 + it) / (10 + it))
            for pe, pg in zip(Gema.parameters(), G.parameters()):
                pe.mul_(dec).add_(pg, alpha=1 - dec)
        if it % 100 == 0:
            print(f"it {it}  D {ld.item():.3f}  adv {adv.item():.3f}  struct {struct.item():.4f}  color {color.item():.4f}"
                  f"  tv {tv.item():.4f}  {time.time() - t0:.0f}s", flush=True)
        if it % 500 == 0 or it == a.iters:
            with torch.no_grad():
                xs = torch.from_numpy(np.stack(hold).astype(np.float32) / 255.0).permute(0, 3, 1, 2)
                ys, _ = Gema(xs)
            rows = []
            for i in range(8):
                rows.append(np.concatenate([hold[i], (ys[i].permute(1, 2, 0).numpy() * 255).round().astype(np.uint8)], 1))
            Image.fromarray(np.concatenate(rows, 0)).save(os.path.join(a.out, f"sample_{it:05d}.jpg"), quality=90)
            torch.save(Gema.state_dict(), os.path.join(a.out, f"G_{it:05d}.pt"))
            hdr = a.size != "phone"
            n = export(Gema, os.path.join(a.out, f"neural_look_{it:05d}.bin"), header=hdr)
            export(Gema, os.path.join(a.out, "neural_look.bin"), header=hdr)
    print("exported", n, "floats")


if __name__ == "__main__":
    main()
