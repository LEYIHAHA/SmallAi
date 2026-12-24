#!/usr/bin/env python
"""
Fold BN, quantize the trained model to int8 (per-channel weights, per-tensor activations),
verify with an exact numpy simulation, and export C arrays for the STM32 firmware.

Usage:  python export.py
Outputs:
  ../project/src/model_data.h
  ../project/src/model_data.c
  data/host_test/images.bin, labels.bin   (for the host-side C accuracy test)
"""
import os
import sys

import numpy as np
import torch
import torch.nn.functional as F

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from train import Net, load_split, NCLS, CLASSES  # noqa: E402

PROJ_SRC = os.path.join(os.path.dirname(HERE), "project", "src")


def fold_state(sd, c1, c2):
    def fold(cw, gw, gb, mean, var, eps=1e-5):
        s = gw / torch.sqrt(var + eps)
        w = cw * s.view(-1, 1, 1, 1)
        b = gb - mean * s
        return w.float(), b.float()

    w1, b1 = fold(sd["conv1.weight"], sd["bn1.weight"], sd["bn1.bias"], sd["bn1.running_mean"], sd["bn1.running_var"])
    w2, b2 = fold(sd["conv2.weight"], sd["bn2.weight"], sd["bn2.bias"], sd["bn2.running_mean"], sd["bn2.running_var"])
    w3, b3 = sd["fc.weight"].float(), sd["fc.bias"].float()
    return w1, b1, w2, b2, w3, b3


@torch.no_grad()
def float_forward(w1, b1, w2, b2, w3, b3, x_u8, bs=512):
    preds = []
    for i in range(0, len(x_u8), bs):
        x = torch.from_numpy(x_u8[i : i + bs].astype(np.float32) / 127.5 - 1.0).unsqueeze(1)
        a1 = F.max_pool2d(F.relu(F.conv2d(x, w1, b1, padding=1)), 2)
        a2 = F.max_pool2d(F.relu(F.conv2d(a1, w2, b2, padding=1)), 2)
        logits = a2.flatten(1) @ w3.T + b3
        preds.append(logits.argmax(1).numpy())
    return np.concatenate(preds)


@torch.no_grad()
def calibrate(w1, b1, w2, b2, w3, b3, imgs_u8, bs=256):
    m1 = m2 = m3 = 0.0
    for i in range(0, len(imgs_u8), bs):
        x = torch.from_numpy(imgs_u8[i : i + bs].astype(np.float32) / 127.5 - 1.0).unsqueeze(1)
        a1 = F.relu(F.conv2d(x, w1, b1, padding=1))
        m1 = max(m1, float(a1.abs().max()))
        a2 = F.relu(F.conv2d(F.max_pool2d(a1, 2), w2, b2, padding=1))
        m2 = max(m2, float(a2.abs().max()))
        a3 = F.max_pool2d(a2, 2).flatten(1) @ w3.T + b3
        m3 = max(m3, float(a3.abs().max()))
    return m1 / 127.0, m2 / 127.0, m3 / 127.0


def qlayer(w, b, s_in, s_out):
    wf = w.reshape(w.shape[0], -1)
    sw = (wf.abs().max(1).values / 127.0).clamp(min=1e-9)
    wq = torch.round(wf / sw[:, None]).clamp(-127, 127).to(torch.int8)
    bq = torch.round(b / (s_in * sw)).to(torch.int64)
    M = s_in * sw / s_out
    mq = torch.round(M * float(2**31)).to(torch.int64)
    assert float(mq.abs().max()) < 2**31 and float(mq.min()) >= 0, f"multiplier out of range: {M.min()}..{M.max()}"
    return wq.numpy(), bq.numpy().astype(np.int32), mq.numpy().astype(np.int32), sw.numpy()


def sim_quant(imgs, P, chunk=400):
    """Bit-exact numpy replica of project/src/model.c."""
    N = len(imgs)
    preds = np.zeros(N, dtype=np.int64)
    c1, c2, ncls = P["c1"], P["c2"], P["ncls"]
    w1 = P["w1"]
    w2 = P["w2"].reshape(c2, c1, 3, 3)
    w3 = P["w3"]
    for st in range(0, N, chunk):
        pix = imgs[st : st + chunk].astype(np.int32)
        n = (2 * pix - 255) * 127
        x = np.where(n >= 0, (n + 127) // 255, -((-n + 127) // 255)).astype(np.int32)
        B = x.shape[0]
        xp = np.pad(x, ((0, 0), (1, 1), (1, 1)))
        acc = np.zeros((B, c1, 28, 28), dtype=np.int32)
        for ky in range(3):
            for kx in range(3):
                patch = xp[:, ky : ky + 28, kx : kx + 28]
                acc += (patch[:, None, :, :] * w1[None, :, ky * 3 + kx, None, None]).astype(np.int32)
        t = (acc.astype(np.int64) + P["b1"][None, :, None, None]) * P["m1"][None, :, None, None]
        q = np.clip((t + (1 << 30)) >> 31, 0, 127).astype(np.int32)
        q = q.reshape(B, c1, 14, 2, 14, 2).max(axis=(3, 5))
        qp = np.pad(q, ((0, 0), (0, 0), (1, 1), (1, 1)))
        acc2 = np.zeros((B, c2, 14, 14), dtype=np.int32)
        for ic in range(c1):
            for ky in range(3):
                for kx in range(3):
                    patch = qp[:, ic, ky : ky + 14, kx : kx + 14]
                    acc2 += (patch[:, None, :, :] * w2[None, :, ic, ky, kx, None, None]).astype(np.int32)
        t2 = (acc2.astype(np.int64) + P["b2"][None, :, None, None]) * P["m2"][None, :, None, None]
        q2 = np.clip((t2 + (1 << 30)) >> 31, 0, 127).astype(np.int32)
        q2 = q2.reshape(B, c2, 7, 2, 7, 2).max(axis=(3, 5)).reshape(B, c2 * 49)
        acc3 = q2 @ w3.astype(np.int32).T
        t3 = (acc3.astype(np.int64) + P["b3"][None, :]) * P["m3"][None, :]
        logits = np.clip((t3 + (1 << 30)) >> 31, -127, 127)
        preds[st : st + B] = logits.argmax(1)
    return preds


def fmt(vals, per_line=20):
    flat = [int(v) for v in np.asarray(vals).flatten()]
    return "\n".join("    " + ",".join(str(v) for v in flat[i : i + per_line]) + "," for i in range(0, len(flat), per_line))


def emit(P, s_out):
    h = []
    h.append("/* AUTO-GENERATED by train/export.py - do not edit by hand. */")
    h.append("#ifndef MODEL_DATA_H")
    h.append("#define MODEL_DATA_H")
    h.append("#include <stdint.h>")
    h.append("")
    h.append(f"#define C1 {P['c1']}")
    h.append(f"#define C2 {P['c2']}")
    h.append(f"#define MODEL_NCLS {P['ncls']}")
    h.append(f"#define MODEL_OUT_SCALE {s_out:.10e}f")
    h.append("")
    h.append(f"extern const int8_t  m_conv1_w[{P['c1']} * 9];")
    h.append(f"extern const int32_t m_conv1_b[{P['c1']}];")
    h.append(f"extern const int32_t m_conv1_m[{P['c1']}];")
    h.append(f"extern const int8_t  m_conv2_w[{P['c2']} * {P['c1']} * 9];")
    h.append(f"extern const int32_t m_conv2_b[{P['c2']}];")
    h.append(f"extern const int32_t m_conv2_m[{P['c2']}];")
    h.append(f"extern const int8_t  m_fc_w[{P['ncls']} * {P['c2']} * 49];")
    h.append(f"extern const int32_t m_fc_b[{P['ncls']}];")
    h.append(f"extern const int32_t m_fc_m[{P['ncls']}];")
    h.append("")
    h.append("#endif")
    with open(os.path.join(PROJ_SRC, "model_data.h"), "w", encoding="utf-8") as f:
        f.write("\n".join(h) + "\n")

    c = []
    c.append("/* AUTO-GENERATED by train/export.py - do not edit by hand. */")
    c.append('#include "model_data.h"')
    c.append("")
    c.append(f"const int8_t m_conv1_w[{P['c1']} * 9] = {{")
    c.append(fmt(P["w1"]))
    c.append("};")
    c.append(f"const int32_t m_conv1_b[{P['c1']}] = {{")
    c.append(fmt(P["b1"]))
    c.append("};")
    c.append(f"const int32_t m_conv1_m[{P['c1']}] = {{")
    c.append(fmt(P["m1"]))
    c.append("};")
    c.append(f"const int8_t m_conv2_w[{P['c2']} * {P['c1']} * 9] = {{")
    c.append(fmt(P["w2"]))
    c.append("};")
    c.append(f"const int32_t m_conv2_b[{P['c2']}] = {{")
    c.append(fmt(P["b2"]))
    c.append("};")
    c.append(f"const int32_t m_conv2_m[{P['c2']}] = {{")
    c.append(fmt(P["m2"]))
    c.append("};")
    c.append(f"const int8_t m_fc_w[{P['ncls']} * {P['c2']} * 49] = {{")
    c.append(fmt(P["w3"]))
    c.append("};")
    c.append(f"const int32_t m_fc_b[{P['ncls']}] = {{")
    c.append(fmt(P["b3"]))
    c.append("};")
    c.append(f"const int32_t m_fc_m[{P['ncls']}] = {{")
    c.append(fmt(P["m3"]))
    c.append("};")
    with open(os.path.join(PROJ_SRC, "model_data.c"), "w", encoding="utf-8") as f:
        f.write("\n".join(c) + "\n")


def main():
    ck = torch.load(os.path.join(HERE, "model.pt"), weights_only=False)
    c1 = ck["args"]["c1"]
    c2 = ck["args"]["c2"]
    sd = ck["state_dict"]
    w1, b1, w2, b2, w3, b3 = fold_state(sd, c1, c2)

    print("loading data ...", flush=True)
    tr_x, tr_y = load_split("train")
    te_x, te_y = load_split("test")

    # calibration set: balanced subset of train (different from training subset sampling)
    rng = np.random.default_rng(123)
    cal_idx = []
    for c in range(NCLS):
        pool = np.where(tr_y == c)[0]
        cal_idx.append(rng.choice(pool, size=min(120, len(pool)), replace=False))
    cal_x = tr_x[np.concatenate(cal_idx)]
    s_in = 1.0 / 127.0
    s_a1, s_a2, s_out = calibrate(w1, b1, w2, b2, w3, b3, cal_x)
    print(f"scales: in {s_in:.5g} a1 {s_a1:.5g} a2 {s_a2:.5g} out {s_out:.5g}")

    w1q, b1q, m1q, sw1 = qlayer(w1, b1, s_in, s_a1)
    w2q, b2q, m2q, sw2 = qlayer(w2, b2, s_a1, s_a2)
    w3q, b3q, m3q, sw3 = qlayer(w3, b3, s_a2, s_out)

    P = dict(c1=c1, c2=c2, ncls=NCLS, w1=w1q, b1=b1q, m1=m1q, w2=w2q, b2=b2q, m2=m2q, w3=w3q, b3=b3q, m3=m3q)

    # evaluation on balanced test subset
    ev_idx = []
    for c in range(NCLS):
        pool = np.where(te_y == c)[0]
        ev_idx.append(rng.choice(pool, size=min(150, len(pool)), replace=False))
    ev_idx = np.concatenate(ev_idx)
    ev_x, ev_y = te_x[ev_idx], te_y[ev_idx]

    acc_float = float((float_forward(w1, b1, w2, b2, w3, b3, ev_x) == ev_y).mean())
    pred_q = sim_quant(ev_x, P)
    acc_q = float((pred_q == ev_y).mean())
    print(f"eval ({len(ev_x)} samples): float top-1 {acc_float*100:.2f}%  int8(sim) top-1 {acc_q*100:.2f}%")

    # top-5 of quantized
    # (recompute logits for top5 would need full outputs; skip, report top1)

    emit(P, s_out)

    # save host-test data for C verification: 1800 balanced samples from test
    hidx = []
    for c in range(NCLS):
        pool = np.where(te_y == c)[0]
        hidx.append(rng.choice(pool, size=min(50, len(pool)), replace=False))
    hidx = np.concatenate(hidx)
    outdir = os.path.join(HERE, "data", "host_test")
    os.makedirs(outdir, exist_ok=True)
    te_x[hidx].astype(np.uint8).tofile(os.path.join(outdir, "images.bin"))
    te_y[hidx].astype(np.uint8).tofile(os.path.join(outdir, "labels.bin"))
    print(f"host test set: {len(hidx)} samples -> {outdir}")

    nparam = P["w1"].size + P["w2"].size + P["w3"].size
    print(f"exported to {PROJ_SRC}: weights {nparam} (~{nparam/1024:.1f} KB int8)")


if __name__ == "__main__":
    main()
