#!/usr/bin/env python
"""
Train a small 36-class (0-9 + a-z, case-collapsed) handwritten character CNN
for STM32F103C8T6 (64KB Flash / 20KB RAM).

Usage:
    python train.py                # default settings, saves model.pt
    python train.py --epochs 18 --per-class 6000

Dataset: EMNIST ByClass (raw idx files under train/data/EMNIST/raw).
Target mapping:
    labels  0..9   -> 0..9   (digits)
    labels 10..35  -> 10..35 (A..Z)
    labels 36..61  -> 10..35 (a..z)   (case collapsed: 36 classes)
"""
import argparse
import math
import os
import time

import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F

HERE = os.path.dirname(os.path.abspath(__file__))
RAW = os.path.join(HERE, "data", "EMNIST", "raw")
NCLS = 36
CLASSES = "0123456789abcdefghijklmnopqrstuvwxyz"


def load_split(split: str):
    imgs = np.fromfile(
        os.path.join(RAW, f"emnist-byclass-{split}-images-idx3-ubyte"), dtype=np.uint8, offset=16
    ).reshape(-1, 28, 28)
    labs = np.fromfile(
        os.path.join(RAW, f"emnist-byclass-{split}-labels-idx1-ubyte"), dtype=np.uint8, offset=8
    ).astype(np.int64)
    # The raw EMNIST idx files store images transposed.
    imgs = np.ascontiguousarray(imgs.transpose(0, 2, 1))
    y = np.where(labs < 10, labs, np.where(labs < 36, labs - 10, labs - 36) + 10)
    return imgs, y


class Net(nn.Module):
    def __init__(self, c1=8, c2=16):
        super().__init__()
        self.conv1 = nn.Conv2d(1, c1, 3, padding=1, bias=False)
        self.bn1 = nn.BatchNorm2d(c1)
        self.conv2 = nn.Conv2d(c1, c2, 3, padding=1, bias=False)
        self.bn2 = nn.BatchNorm2d(c2)
        self.fc = nn.Linear(c2 * 7 * 7, NCLS)

    def forward(self, x):
        x = F.max_pool2d(F.relu(self.bn1(self.conv1(x))), 2)
        x = F.max_pool2d(F.relu(self.bn2(self.conv2(x))), 2)
        x = x.flatten(1)
        return self.fc(x)


def rand_affine(x, gen):
    """Per-sample random affine augmentation on a batch [B,1,28,28] (in pixel scale 0..255)."""
    b = x.shape[0]
    r = lambda *s: torch.rand(s, generator=gen) * 2 - 1
    ang = r(b) * (12.0 * math.pi / 180)
    scale = 1.0 + r(b) * 0.14
    shear = r(b) * (8.0 * math.pi / 180)
    tx = r(b) * 0.10
    ty = r(b) * 0.10

    cos, sin = torch.cos(ang), torch.sin(ang)
    # inverse mapping: output -> input, M = R(-ang) * Shear * diag(1/scale)
    m00 = cos / scale
    m01 = (cos * torch.tan(shear) - sin) / scale
    m10 = sin / scale
    m11 = (sin * torch.tan(shear) + cos) / scale

    theta = torch.zeros(b, 2, 3)
    theta[:, 0, 0] = m00
    theta[:, 0, 1] = m01
    theta[:, 0, 2] = tx
    theta[:, 1, 0] = m10
    theta[:, 1, 1] = m11
    theta[:, 1, 2] = ty
    grid = F.affine_grid(theta, x.shape, align_corners=False)
    return F.grid_sample(x, grid, mode="bilinear", padding_mode="zeros", align_corners=False)


def augment(x_u8, gen):
    """x_u8: [B,1,28,28] float tensor 0..255"""
    x = rand_affine(x_u8, gen)
    if torch.rand(1, generator=gen).item() < 0.35:
        # thicken strokes (simulates fat mouse strokes)
        thick = F.max_pool2d(x, 3, stride=1, padding=1)
        mask = (torch.rand(x.shape[0], 1, 1, 1, generator=gen) < 0.55).float()
        x = x * (1 - mask) + thick * mask
    if torch.rand(1, generator=gen).item() < 0.20:
        k = torch.tensor([[1.0, 2.0, 1.0], [2.0, 4.0, 2.0], [1.0, 2.0, 1.0]]) / 16.0
        k = k.view(1, 1, 3, 3)
        x = F.conv2d(x, k, padding=1)
        x = torch.maximum(x, torch.zeros_like(x))
    return x


@torch.no_grad()
def evaluate(model, x, y, bs=1000):
    model.eval()
    correct = 0
    for i in range(0, len(x), bs):
        xb = torch.from_numpy(x[i : i + bs].astype(np.float32) / 127.5 - 1.0).unsqueeze(1)
        logits = model(xb)
        pred = logits.argmax(1).numpy()
        correct += int((pred == y[i : i + bs]).sum())
    return correct / len(x)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--epochs", type=int, default=16)
    ap.add_argument("--per-class", type=int, default=6000)
    ap.add_argument("--batch", type=int, default=256)
    ap.add_argument("--lr", type=float, default=2.5e-3)
    ap.add_argument("--c1", type=int, default=8)
    ap.add_argument("--c2", type=int, default=16)
    ap.add_argument("--threads", type=int, default=0)
    ap.add_argument("--seed", type=int, default=42)
    args = ap.parse_args()

    if args.threads > 0:
        torch.set_num_threads(args.threads)
    torch.manual_seed(args.seed)
    rng = np.random.default_rng(args.seed)
    gen = torch.Generator().manual_seed(args.seed)

    t0 = time.time()
    print("loading EMNIST byclass ...", flush=True)
    tr_x, tr_y = load_split("train")
    te_x, te_y = load_split("test")
    print(f"  train {tr_x.shape} test {te_x.shape}  ({time.time()-t0:.1f}s)", flush=True)

    # balanced subsample per class
    idxs = []
    for c in range(NCLS):
        pool = np.where(tr_y == c)[0]
        take = min(args.per_class, len(pool))
        idxs.append(rng.choice(pool, size=take, replace=False))
    idxs = np.concatenate(idxs)
    rng.shuffle(idxs)
    tr_x, tr_y = tr_x[idxs], tr_y[idxs]
    print(f"  subsampled train: {tr_x.shape[0]} samples, {NCLS} classes", flush=True)

    # fixed balanced test subset (12k) for quick evaluation
    tidx = []
    for c in range(NCLS):
        pool = np.where(te_y == c)[0]
        tidx.append(rng.choice(pool, size=min(400, len(pool)), replace=False))
    tidx = np.concatenate(tidx)
    ev_x, ev_y = te_x[tidx], te_y[tidx]

    model = Net(args.c1, args.c2)
    nparam = sum(p.numel() for p in model.parameters())
    print(f"model: conv1 {args.c1}ch, conv2 {args.c2}ch, params {nparam}", flush=True)

    opt = torch.optim.AdamW(model.parameters(), lr=args.lr, weight_decay=1e-4)
    steps_per_epoch = (len(tr_x) + args.batch - 1) // args.batch
    sched = torch.optim.lr_scheduler.OneCycleLR(
        opt, max_lr=args.lr, total_steps=args.epochs * steps_per_epoch, pct_start=0.15
    )

    best = 0.0
    ckpt_path = os.path.join(HERE, "ckpt.pt")
    start_ep = 0
    if os.path.exists(ckpt_path):
        ck = torch.load(ckpt_path, weights_only=False)
        if ck.get("args", {}).get("c1") == args.c1 and ck.get("args", {}).get("c2") == args.c2:
            model.load_state_dict(ck["model"])
            opt.load_state_dict(ck["opt"])
            sched.load_state_dict(ck["sched"])
            start_ep = ck["epoch"]
            best = ck.get("best", 0.0)
            print(f"resuming from epoch {start_ep + 1}, best {best*100:.2f}%", flush=True)
            try:
                rng.bit_generator.state = ck["rng"]
                gen.set_state(ck["gen"])
            except Exception:
                pass

    for ep in range(start_ep, args.epochs):
        model.train()
        perm = rng.permutation(len(tr_x))
        tot_loss, nb = 0.0, 0
        t1 = time.time()
        for s in range(0, len(perm), args.batch):
            bidx = perm[s : s + args.batch]
            xb = torch.from_numpy(tr_x[bidx].astype(np.float32)).unsqueeze(1)  # 0..255
            xb = augment(xb, gen)
            xb = xb / 127.5 - 1.0
            yb = torch.from_numpy(tr_y[bidx])
            logits = model(xb)
            loss = F.cross_entropy(logits, yb, label_smoothing=0.05)
            opt.zero_grad(set_to_none=True)
            loss.backward()
            opt.step()
            sched.step()
            tot_loss += loss.item()
            nb += 1
        acc = evaluate(model, ev_x, ev_y)
        print(
            f"epoch {ep+1:2d}/{args.epochs}  loss {tot_loss/nb:.4f}  eval_acc {acc*100:.2f}%  "
            f"lr {sched.get_last_lr()[0]:.2e}  ({time.time()-t1:.1f}s)",
            flush=True,
        )
        if acc > best:
            best = acc
            torch.save({"state_dict": model.state_dict(), "args": vars(args)}, os.path.join(HERE, "model.pt"))
        torch.save(
            {
                "model": model.state_dict(),
                "opt": opt.state_dict(),
                "sched": sched.state_dict(),
                "epoch": ep + 1,
                "best": best,
                "args": vars(args),
                "rng": rng.bit_generator.state,
                "gen": gen.get_state(),
            },
            ckpt_path,
        )
    print(f"best eval acc {best*100:.2f}%  total {time.time()-t0:.1f}s", flush=True)

    # final check on the saved best model over the whole test split
    ck = torch.load(os.path.join(HERE, "model.pt"), weights_only=False)
    model.load_state_dict(ck["state_dict"])
    model.eval()
    with torch.no_grad():
        correct = 0
        for i in range(0, len(te_x), 1000):
            xb = torch.from_numpy(te_x[i : i + 1000].astype(np.float32) / 127.5 - 1.0).unsqueeze(1)
            pred = model(xb).argmax(1).numpy()
            correct += int((pred == te_y[i : i + 1000]).sum())
    print(f"full test acc: {correct/len(te_x)*100:.2f}%  ({len(te_x)} samples)", flush=True)


if __name__ == "__main__":
    main()
