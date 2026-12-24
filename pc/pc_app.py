#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""
SmallAI upper-computer (上位机) app:
  - draw a single character (0-9, a-z/A-Z) with the mouse
  - rasterize to 28x28 (EMNIST-style: 20x20 box centered), send to STM32
  - display the top-3 recognized characters returned by the MCU

Protocol (see project/src/proto.c):
  request : A5 5A <784 bytes> <sum8>
  reply   : 5A A5 id0 p0 id1 p1 id2 p2 t_lo t_hi sum8
  ping    : '?'  -> reply  "5A A5 P O N G"
"""
import math
import queue
import threading
import time
import tkinter as tk
from tkinter import ttk

try:
    import serial
    import serial.tools.list_ports
except Exception:  # pragma: no cover
    serial = None

try:
    from PIL import Image, ImageDraw, ImageTk
    _RES = getattr(Image, "Resampling", Image)
    _LANCZOS = _RES.LANCZOS
    _NEAREST = _RES.NEAREST
except Exception:  # pragma: no cover
    Image = ImageDraw = ImageTk = None
    _LANCZOS = _NEAREST = 0

CLASSES = "0123456789abcdefghijklmnopqrstuvwxyz"
CANVAS = 420
DEBOUNCE_MS = 700  # wait after mouse release before sending (allows multi-stroke chars)


def to_upper(text: str) -> str:
    return text.upper() if len(text) == 1 and text.isalpha() else text


def rasterize(strokes, stroke_px=11):
    """Draw strokes on a 112x112 canvas (4x), fit to 20x20 box in a 28x28 image."""
    pts = [p for s in strokes for p in s]
    if not pts:
        return None
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    x0, x1, y0, y1 = min(xs), max(xs), min(ys), max(ys)
    w = max(x1 - x0, 1.0)
    h = max(y1 - y0, 1.0)
    S = 112
    target = 80.0  # 20 px in 28x28 box, x4 supersampling
    scale = target / max(w, h)
    sw = max(1, int(round(stroke_px * scale)))
    pad = sw + 2
    tw = int(round(w * scale)) + 2 * pad + 1
    th = int(round(h * scale)) + 2 * pad + 1
    tmp = Image.new("L", (tw, th), 0)
    d = ImageDraw.Draw(tmp)

    def m(p):
        return ((p[0] - x0) * scale + pad, (p[1] - y0) * scale + pad)

    r = sw / 2.0
    for s in strokes:
        if len(s) == 1:
            px, py = m(s[0])
            d.ellipse([px - r, py - r, px + r, py + r], fill=255)
        else:
            q = [m(p) for p in s]
            d.line(q, fill=255, width=sw, joint="curve")
            for px, py in (q[0], q[-1]):
                d.ellipse([px - r, py - r, px + r, py + r], fill=255)
    out = Image.new("L", (S, S), 0)
    out.paste(tmp, ((S - tw) // 2, (S - th) // 2))
    return out.resize((28, 28), _LANCZOS)


class SerialLink:
    def __init__(self):
        self.port = None
        self.rxq = queue.Queue()
        self.alive = False
        self.thread = None
        self.buf = bytearray()

    def open(self, name, baud=460800):
        self.close()
        self.port = serial.Serial(name, baud, timeout=0.02)
        self.buf.clear()
        self.alive = True
        self.thread = threading.Thread(target=self._reader, daemon=True)
        self.thread.start()

    def close(self):
        self.alive = False
        if self.port is not None:
            try:
                self.port.close()
            except Exception:
                pass
            self.port = None

    def write(self, data):
        if self.port is not None and self.port.is_open:
            self.port.write(data)

    def _reader(self):
        while self.alive and self.port is not None:
            try:
                data = self.port.read(256)
            except Exception as e:  # device unplugged etc.
                self.rxq.put(("error", str(e)))
                break
            if not data:
                continue
            self.buf.extend(data)
            self._parse()

    def _parse(self):
        while True:
            i = self.buf.find(b"\x5a\xa5")
            if i < 0:
                if len(self.buf) > 64:
                    del self.buf[:-2]
                return
            if i > 0:
                del self.buf[:i]
            if len(self.buf) < 6:
                return
            if self.buf[2:6] == b"PONG":
                self.rxq.put(("pong", None))
                del self.buf[:6]
                continue
            if len(self.buf) < 11:
                return
            pkt = bytes(self.buf[:11])
            if sum(pkt[:10]) & 0xFF != pkt[10]:
                del self.buf[:2]
                continue
            cands = []
            for k in range(3):
                idx, prob = pkt[2 + 2 * k], pkt[3 + 2 * k]
                if idx < len(CLASSES):
                    cands.append((CLASSES[idx], prob))
            ms = pkt[8] | (pkt[9] << 8)
            self.rxq.put(("result", (cands, ms)))
            del self.buf[:11]


class App:
    def __init__(self, root):
        self.root = root
        root.title("SmallAI · 单片机手写识别 (0-9 / a-z)")
        root.resizable(False, False)

        self.link = SerialLink()
        self.strokes = []
        self.cur = None
        self.awaiting = False
        self.pending_pixels = None
        self.case_upper = tk.BooleanVar(value=False)
        self.photo = None
        self.send_time = 0.0
        self.last_frame = None
        self.probe_deadline = 0.0
        self._probe_next = 0.0
        self._pong = False

        left = ttk.Frame(root, padding=8)
        left.grid(row=0, column=0, sticky="n")
        right = ttk.Frame(root, padding=8)
        right.grid(row=0, column=1, sticky="n")

        self.canvas = tk.Canvas(left, width=CANVAS, height=CANVAS, bg="white", highlightthickness=1,
                                highlightbackground="#c8c8c8", cursor="pencil")
        self.canvas.grid(row=0, column=0)
        self.canvas.bind("<Button-1>", self.on_press)
        self.canvas.bind("<B1-Motion>", self.on_drag)
        self.canvas.bind("<ButtonRelease-1>", self.on_release)

        bar = ttk.Frame(left)
        bar.grid(row=1, column=0, sticky="ew", pady=(8, 0))
        ttk.Button(bar, text="清空", command=self.clear).pack(side="left")
        ttk.Button(bar, text="重新发送", command=self.resend).pack(side="left", padx=6)
        ttk.Checkbutton(bar, text="大写 (Shift)", variable=self.case_upper).pack(side="left", padx=6)
        self.status = tk.StringVar(value="未连接")
        ttk.Label(bar, textvariable=self.status).pack(side="right")

        portrow = ttk.Frame(right)
        portrow.grid(row=0, column=0, sticky="ew")
        ttk.Label(portrow, text="串口:").pack(side="left")
        self.port_cb = ttk.Combobox(portrow, width=16, state="readonly")
        self.port_cb.pack(side="left", padx=4)
        ttk.Button(portrow, text="刷新", width=5, command=self.refresh_ports).pack(side="left")
        self.conn_btn = ttk.Button(portrow, text="连接", width=6, command=self.toggle_connect)
        self.conn_btn.pack(side="left", padx=4)

        prev_frame = ttk.Frame(right)
        prev_frame.grid(row=1, column=0, sticky="w", pady=(12, 0))
        ttk.Label(prev_frame, text="发送给单片机的 28×28 图像").pack(anchor="w")
        self.prev = tk.Label(prev_frame, width=140, height=140, bg="black", borderwidth=1, relief="solid")
        self.prev.pack(pady=4)

        ttk.Label(right, text="识别结果").grid(row=2, column=0, sticky="w", pady=(8, 0))
        self.result_var = tk.StringVar(value="")
        self.result_lbl = ttk.Label(right, textvariable=self.result_var, font=("Segoe UI", 72, "bold"))
        self.result_lbl.grid(row=3, column=0, sticky="w")

        self.cands_var = tk.StringVar(value="")
        ttk.Label(right, textvariable=self.cands_var, font=("Segoe UI", 16)).grid(row=4, column=0, sticky="w")

        self.info_var = tk.StringVar(value="")
        ttk.Label(right, textvariable=self.info_var, foreground="#666").grid(row=5, column=0, sticky="w", pady=(8, 0))

        ttk.Label(right, justify="left", foreground="#666",
                  text="鼠标写一个字符（0-9 / a-z），抬手 0.7 秒后自动识别。\n"
                       "多笔画字符（i、t、x 等）可以直接接着写，但两笔之间别停超过 0.7 秒，\n"
                       "或者用「重新发送」。字母默认输出小写，勾选大写或按住 Shift 输出大写。"
                  ).grid(row=6, column=0, sticky="w", pady=(16, 0))

        self.root.bind("<KeyPress-Shift_L>", lambda e: self.case_upper.set(True))
        self.root.bind("<KeyRelease-Shift_L>", lambda e: self.case_upper.set(False))
        self.root.bind("<Return>", lambda e: self.send_now())
        self.root.bind("<Escape>", lambda e: self.clear())

        self.refresh_ports()
        self.root.after(30, self.poll)

    # ---------------- UI callbacks ----------------
    def refresh_ports(self):
        items = []
        if serial is not None:
            for p in serial.tools.list_ports.comports():
                desc = p.description or ""
                items.append(f"{p.device}  {desc[:28]}")
        self.port_cb["values"] = items
        if items and not self.port_cb.get():
            # prefer a port that looks like our CDC device
            pick = 0
            for i, s in enumerate(items):
                low = s.lower()
                if "usb" in low and "serial" in low or "stm" in low or "0483" in low:
                    pick = i
                    break
            self.port_cb.current(pick)
        if not items:
            self.status.set("未发现串口，请把板子 USB 插入电脑")

    def toggle_connect(self):
        if self.link.port is not None:
            self.link.close()
            self.conn_btn.config(text="连接")
            self.status.set("已断开")
            return
        if serial is None:
            self.status.set("缺少 pyserial: pip install pyserial pillow")
            return
        sel = self.port_cb.get().strip()
        if not sel:
            self.status.set("请选择串口")
            return
        name = sel.split()[0]
        try:
            self.link.open(name)
        except Exception as e:
            self.status.set(f"打开失败: {e}")
            return
        self.conn_btn.config(text="断开")
        self.status.set(f"已打开 {name}，正在探测单片机...")
        self._pong = False
        self.probe_deadline = time.time() + 3.0
        self._probe_next = 0.0

    def on_press(self, ev):
        if self.awaiting:
            return
        # starting a new stroke after a finished character clears the canvas
        if self.result_var.get():
            self.clear(keep_result=False)
        if self._timer is not None:
            self.root.after_cancel(self._timer)
            self._timer = None
        self.cur = [(float(ev.x), float(ev.y))]
        self.strokes.append(self.cur)

    def on_drag(self, ev):
        if self.cur is None:
            return
        x, y = float(ev.x), float(ev.y)
        lx, ly = self.cur[-1]
        if (x - lx) ** 2 + (y - ly) ** 2 >= 4.0:
            self.cur.append((x, y))
            self.canvas.create_line(lx, ly, x, y, width=11, fill="black", capstyle=tk.ROUND, joinstyle=tk.ROUND)

    def on_release(self, ev):
        if self.cur is None:
            return
        # draw a dot for single-click strokes
        if len(self.cur) == 1:
            x, y = self.cur[0]
            r = 5.5
            self.canvas.create_oval(x - r, y - r, x + r, y + r, fill="black", outline="black")
        self.cur = None
        self._timer = self.root.after(DEBOUNCE_MS, self.send_now)

    _timer = None

    def clear(self, keep_result=False):
        if self._timer is not None:
            self.root.after_cancel(self._timer)
            self._timer = None
        self.canvas.delete("all")
        self.strokes = []
        self.cur = None
        self.awaiting = False
        self.pending_pixels = None
        if not keep_result:
            self.result_var.set("")
            self.cands_var.set("")
            self.info_var.set("")

    def send_now(self):
        self._timer = None
        if self.awaiting or not self.strokes:
            return
        img = rasterize(self.strokes)
        if img is None:
            return
        pixels = img.tobytes()  # 784 bytes, mode L, row-major
        self.pending_pixels = pixels
        self.show_preview(img)
        if self.link.port is None:
            self.status.set("未连接：先选串口点「连接」")
            return
        frame = bytes([0xA5, 0x5A]) + bytes(pixels)
        frame += bytes([sum(frame) & 0xFF])
        self.last_frame = frame
        self.awaiting = True
        self.send_time = time.time()
        self.link.write(frame)
        self.info_var.set("已发送，等待单片机回复...")
        self.root.after(1500, self.on_timeout)

    def resend(self):
        if self.awaiting or self.last_frame is None or self.link.port is None:
            return
        self.awaiting = True
        self.send_time = time.time()
        self.link.write(self.last_frame)
        self.info_var.set("已重发，等待单片机回复...")
        self.root.after(1500, self.on_timeout)

    def on_timeout(self):
        if self.awaiting and time.time() - self.send_time > 1.4:
            self.awaiting = False
            self.info_var.set("超时：单片机没有回复。检查 USB 连接 / 固件是否已烧录。")

    def show_preview(self, img28):
        big = img28.resize((140, 140), _NEAREST)
        self.photo = ImageTk.PhotoImage(big)
        self.prev.config(image=self.photo, width=140, height=140)

    # ---------------- serial messages ----------------
    def poll(self):
        try:
            while True:
                kind, payload = self.link.rxq.get_nowait()
                if kind == "pong":
                    self._pong = True
                    self.probe_deadline = 0
                    self.status.set("单片机已就绪 ✓")
                elif kind == "result":
                    self.handle_result(*payload)
                elif kind == "error":
                    self.status.set("串口错误: " + payload[:40])
        except queue.Empty:
            pass
        # probe: resend '?' periodically until PONG (first byte(s) after opening CH340 can be lost)
        now = time.time()
        if self.probe_deadline and not self._pong:
            if now >= self._probe_next:
                self._probe_next = now + 0.25
                try:
                    self.link.write(b"?")
                except Exception:
                    pass
            if now > self.probe_deadline:
                self.probe_deadline = 0
                self.status.set("串口已打开，但单片机未响应探测（检查接线 TXD→PA10/RXD→PA9/共地，或固件未烧录）")
        self.root.after(25, self.poll)

    def handle_result(self, cands, mcu_ms):
        self.awaiting = False
        rtt = (time.time() - self.send_time) * 1000.0
        ch, p = cands[0]
        if self.case_upper.get():
            ch = to_upper(ch)
        self.result_var.set(ch)
        parts = []
        for i, (c, pp) in enumerate(cands):
            if self.case_upper.get():
                c = to_upper(c)
            parts.append(f"{c} {pp}%")
        self.cands_var.set("   ".join(parts))
        self.info_var.set(f"MCU 推理 {mcu_ms} ms · 往返 {rtt:.0f} ms")


def main():
    root = tk.Tk()
    try:
        root.call("tk", "scaling", 1.2)
    except Exception:
        pass
    App(root)
    root.mainloop()


if __name__ == "__main__":
    main()
