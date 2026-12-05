#!/usr/bin/env python3
"""
Blacklist Modern HUD - HD Asset & Scaleform Vector Config Generator
Extracts original reference assets from dynamicwin.umd / dynamicflash.umd (read-only)
and synthesizes high-definition, thin-outline minimalist controller icons (Xbox Series X|S
& PS5 DualSense), razor-thin minimalist reticles, crisp radar/HUD icons, and 4K Scaleform
UISystem.ini into dist/BlacklistModernHUD/assets/.
"""

import math
import os
import re
import struct
import zlib

GAME_SYSTEM_DIR = r"C:\Program Files (x86)\Steam\steamapps\common\Tom Clancy's Splinter Cell Blacklist\src\SYSTEM"
SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
PROJECT_DIR = os.path.dirname(SCRIPT_DIR)
ASSETS_DIR = os.path.join(PROJECT_DIR, "dist", "BlacklistModernHUD", "assets")


# ---------------------------------------------------------------------------
# EPCK / Unreal Arc Unpacker (Read-only extraction of originals & UISystem.ini)
# ---------------------------------------------------------------------------

def unpack_epck_arc(path: str) -> bytes:
    with open(path, "rb") as f:
        buf = memoryview(f.read())
    magic, ver, uncomp_sz, shift = struct.unpack_from("<4sIII", buf, 0)
    if magic != b"EPCK":
        return bytes(buf)
    csize0 = struct.unpack_from("<I", buf, 17)[0]
    pos = 29 + csize0
    out = bytearray()
    while pos < len(buf) and len(out) < uncomp_sz:
        d = zlib.decompressobj()
        while not d.eof and pos < len(buf):
            step = min(65536, len(buf) - pos)
            out.extend(d.decompress(buf[pos:pos + step]))
            pos += step - len(d.unused_data)
            if d.unused_data:
                break
    return bytes(out[:uncomp_sz])


def read_compact(b: bytes, p: int):
    v0 = b[p]
    p += 1
    neg = (v0 & 0x80) != 0
    val = v0 & 0x3F
    if v0 & 0x40:
        sh = 6
        while sh < 32:
            vx = b[p]
            p += 1
            val |= (vx & 0x7F) << sh
            if (vx & 0x80) == 0:
                break
            sh += 7
    return (-val if neg else val), p


def parse_arc_directory(raw: bytes) -> dict:
    footer = struct.unpack_from("<5i", raw, len(raw) - 20)
    dir_off = footer[1]
    cnt, p = read_compact(raw, dir_off)
    files = {}
    for _ in range(cnt):
        slen, p = read_compact(raw, p)
        if slen < 0:
            name = raw[p:p + (-slen) * 2].decode("utf-16le").rstrip("\x00")
            p += (-slen) * 2
        else:
            name = raw[p:p + slen].decode("latin1").rstrip("\x00")
            p += slen
        off, sz, _, _ = struct.unpack_from("<4i", raw, p)
        p += 16
        files[name.replace("/", "\\").lower()] = (name, off, sz)
    return files


# ---------------------------------------------------------------------------
# Fast Analytical Signed Distance Field (SDF) Canvas & Clean DXT5 Encoder
# ---------------------------------------------------------------------------

def clamp01(v: float) -> float:
    return 0.0 if v < 0.0 else (1.0 if v > 1.0 else v)


def smoothstep(edge0: float, edge1: float, x: float) -> float:
    t = clamp01((x - edge0) / (edge1 - edge0))
    return t * t * (3.0 - 2.0 * t)


def sd_circle(px: float, py: float, cx: float, cy: float, r: float) -> float:
    return math.hypot(px - cx, py - cy) - r


def sd_box(px: float, py: float, cx: float, cy: float, hw: float, hh: float, r: float = 0.0) -> float:
    dx = abs(px - cx) - hw + r
    dy = abs(py - cy) - hh + r
    return math.hypot(max(dx, 0.0), max(dy, 0.0)) + min(max(dx, dy), 0.0) - r


def sd_segment(px: float, py: float, ax: float, ay: float, bx: float, by: float) -> float:
    pax, pay = px - ax, py - ay
    bax, bay = bx - ax, by - ay
    denom = bax * bax + bay * bay
    h = 0.0 if denom < 1e-9 else clamp01((pax * bax + pay * bay) / denom)
    return math.hypot(pax - bax * h, pay - bay * h)


def sd_triangle_equilateral(px: float, py: float, cx: float, cy: float, r: float) -> float:
    # Pointing up (y down in screen coords -> apex at cy - r)
    x = px - cx
    y = -(py - cy)
    k = math.sqrt(3.0)
    x = abs(x) - r
    y = y + r / k
    if x + k * y > 0.0:
        x, y = (x - k * y) * 0.5, (-k * x - y) * 0.5
    x -= max(-2.0 * r, min(0.0, x))
    return -math.hypot(x, y) * (1.0 if y >= 0.0 else -1.0)


def sd_triangle_pts(px: float, py: float, ax: float, ay: float, bx: float, by: float, cx: float, cy: float) -> float:
    e0x, e0y = bx - ax, by - ay
    e1x, e1y = cx - bx, cy - by
    e2x, e2y = ax - cx, ay - cy
    v0x, v0y = px - ax, py - ay
    v1x, v1y = px - bx, py - by
    v2x, v2y = px - cx, py - cy
    def dot2(x, y): return x * x + y * y
    t0 = clamp01((v0x * e0x + v0y * e0y) / max(1e-9, dot2(e0x, e0y)))
    t1 = clamp01((v1x * e1x + v1y * e1y) / max(1e-9, dot2(e1x, e1y)))
    t2 = clamp01((v2x * e2x + v2y * e2y) / max(1e-9, dot2(e2x, e2y)))
    pq0x, pq0y = v0x - e0x * t0, v0y - e0y * t0
    pq1x, pq1y = v1x - e1x * t1, v1y - e1y * t1
    pq2x, pq2y = v2x - e2x * t2, v2y - e2y * t2
    s = 1.0 if (e0x * e2y - e0y * e2x) >= 0.0 else -1.0
    d0 = (dot2(pq0x, pq0y), s * (v0x * e0y - v0y * e0x))
    d1 = (dot2(pq1x, pq1y), s * (v1x * e1y - v1y * e1x))
    d2 = (dot2(pq2x, pq2y), s * (v2x * e2y - v2y * e2x))
    dm = min(d0[0], d1[0], d2[0])
    sm = min(d0[1], d1[1], d2[1])
    return -math.sqrt(dm) * (1.0 if sm >= 0.0 else -1.0)


def sd_arc(px: float, py: float, cx: float, cy: float, r: float, a0: float, a1: float) -> float:
    dx, dy = px - cx, py - cy
    ang = math.atan2(dy, dx)
    # Normalize angle difference
    while ang < a0:
        ang += 2.0 * math.pi
    if ang <= a1:
        return abs(math.hypot(dx, dy) - r)
    p0x, p0y = cx + r * math.cos(a0), cy + r * math.sin(a0)
    p1x, p1y = cx + r * math.cos(a1), cy + r * math.sin(a1)
    return min(math.hypot(px - p0x, py - p0y), math.hypot(px - p1x, py - p1y))


class Canvas:
    """RGBA float canvas in [0..1] normalized coordinates (0,0 top-left, 1,1 bottom-right)."""
    def __init__(self, w: int, h: int):
        self.w = w
        self.h = h
        self.buf = bytearray(w * h * 4)

    def _blend_pixel(self, x: int, y: int, r: int, g: int, b: int, a: float):
        if a <= 0.002 or x < 0 or x >= self.w or y < 0 or y >= self.h:
            return
        idx = (y * self.w + x) * 4
        if a >= 0.998:
            self.buf[idx] = r
            self.buf[idx + 1] = g
            self.buf[idx + 2] = b
            self.buf[idx + 3] = 255
            return
        sa = a
        da = self.buf[idx + 3] / 255.0
        oa = sa + da * (1.0 - sa)
        if oa > 1e-5:
            self.buf[idx]     = int((r * sa + self.buf[idx]     * da * (1.0 - sa)) / oa + 0.5)
            self.buf[idx + 1] = int((g * sa + self.buf[idx + 1] * da * (1.0 - sa)) / oa + 0.5)
            self.buf[idx + 2] = int((b * sa + self.buf[idx + 2] * da * (1.0 - sa)) / oa + 0.5)
            self.buf[idx + 3] = int(min(255.0, oa * 255.0 + 0.5))

    def paint_sdf(self, sdf_fn, color, stroke_px: float = 0.0, fill: bool = True, bbox=None):
        """Render an SDF in pixel space (x in [0..w], y in [0..h])."""
        aa = 1.15
        r, g, b, max_a = color[0], color[1], color[2], (color[3] / 255.0 if len(color) > 3 else 1.0)
        x0, y0, x1, y1 = bbox if bbox else (0, 0, self.w, self.h)
        x0 = max(0, int(x0))
        y0 = max(0, int(y0))
        x1 = min(self.w, int(math.ceil(x1)))
        y1 = min(self.h, int(math.ceil(y1)))
        half_s = stroke_px * 0.5
        for y in range(y0, y1):
            py = y + 0.5
            for x in range(x0, x1):
                d = sdf_fn(x + 0.5, py)
                if not fill:
                    d = abs(d) - half_s
                cov = clamp01(0.5 - d / aa)
                if cov > 0.0:
                    self._blend_pixel(x, y, r, g, b, cov * max_a)

    def draw_line(self, x0, y0, x1, y1, thickness, color):
        pad = thickness + 3.0
        bbox = (min(x0, x1) - pad, min(y0, y1) - pad, max(x0, x1) + pad, max(y0, y1) + pad)
        self.paint_sdf(lambda px, py: sd_segment(px, py, x0, y0, x1, y1), color, stroke_px=thickness, fill=False, bbox=bbox)

    def draw_circle(self, cx, cy, radius, thickness, color, fill=False):
        pad = radius + thickness + 3.0
        bbox = (cx - pad, cy - pad, cx + pad, cy + pad)
        self.paint_sdf(lambda px, py: sd_circle(px, py, cx, cy, radius), color, stroke_px=thickness, fill=fill, bbox=bbox)

    def draw_box(self, cx, cy, hw, hh, corner_r, thickness, color, fill=False):
        pad = thickness + 3.0
        bbox = (cx - hw - pad, cy - hh - pad, cx + hw + pad, cy + hh + pad)
        self.paint_sdf(lambda px, py: sd_box(px, py, cx, cy, hw, hh, corner_r), color, stroke_px=thickness, fill=fill, bbox=bbox)


def downsample_4x(cv: Canvas) -> Canvas:
    """4x4 premultiplied-alpha box downsample (e.g., 256x256 -> 64x64) for razor-sharp antialiasing."""
    dw, dh = cv.w // 4, cv.h // 4
    out = Canvas(dw, dh)
    src = cv.buf
    dst = out.buf
    sw = cv.w
    for y in range(dh):
        sy0 = y * 4
        for x in range(dw):
            sx0 = x * 4
            pr = pg = pb = pa = 0.0
            for dy in range(4):
                row = (sy0 + dy) * sw
                for dx in range(4):
                    i = (row + sx0 + dx) * 4
                    a = src[i + 3] / 255.0
                    pr += src[i] * a
                    pg += src[i + 1] * a
                    pb += src[i + 2] * a
                    pa += a
            pa /= 16.0
            di = (y * dw + x) * 4
            if pa > 1e-4:
                inv = 1.0 / (pa * 16.0)
                dst[di]     = min(255, int(pr * inv + 0.5))
                dst[di + 1] = min(255, int(pg * inv + 0.5))
                dst[di + 2] = min(255, int(pb * inv + 0.5))
                dst[di + 3] = min(255, int(pa * 255.0 + 0.5))
    return out


def decode_dds_dxt5_to_rgba(dds: bytes):
    """Decode legacy 128-byte DXT5 DDS into (w, h, rgba bytearray)."""
    h, w = struct.unpack_from("<II", dds, 12)
    out = bytearray(w * h * 4)
    bw = max(1, (w + 3) // 4)
    bh = max(1, (h + 3) // 4)
    pos = 128
    for by in range(bh):
        for bx in range(bw):
            if pos + 16 > len(dds):
                break
            a0, a1 = dds[pos], dds[pos + 1]
            abits = int.from_bytes(dds[pos + 2:pos + 8], "little")
            apal = [a0, a1]
            if a0 > a1:
                for k in range(1, 7):
                    apal.append(((7 - k) * a0 + k * a1 + 3) // 7)
            else:
                for k in range(1, 5):
                    apal.append(((5 - k) * a0 + k * a1 + 2) // 5)
                apal.extend([0, 255])

            c0, c1, cbits = struct.unpack_from("<HHI", dds, pos + 8)
            pos += 16
            r0, g0, b0 = ((c0 >> 11) & 31) * 255 // 31, ((c0 >> 5) & 63) * 255 // 63, (c0 & 31) * 255 // 31
            r1, g1, b1 = ((c1 >> 11) & 31) * 255 // 31, ((c1 >> 5) & 63) * 255 // 63, (c1 & 31) * 255 // 31
            cpal = [(r0, g0, b0), (r1, g1, b1)]
            if c0 > c1:
                cpal.append(((2 * r0 + r1 + 1) // 3, (2 * g0 + g1 + 1) // 3, (2 * b0 + b1 + 1) // 3))
                cpal.append(((r0 + 2 * r1 + 1) // 3, (g0 + 2 * g1 + 1) // 3, (b0 + 2 * b1 + 1) // 3))
            else:
                cpal.append(((r0 + r1) // 2, (g0 + g1) // 2, (b0 + b1) // 2))
                cpal.append((0, 0, 0))

            for py in range(4):
                yy = by * 4 + py
                if yy >= h:
                    continue
                for px in range(4):
                    xx = bx * 4 + px
                    if xx >= w:
                        continue
                    idx4 = py * 4 + px
                    acode = (abits >> (3 * idx4)) & 7
                    ccode = (cbits >> (2 * idx4)) & 3
                    cr, cg, cb = cpal[ccode]
                    oi = (yy * w + xx) * 4
                    out[oi], out[oi + 1], out[oi + 2], out[oi + 3] = cr, cg, cb, apal[acode]
    return w, h, out


def upscale_rgba_to_canvas(sw: int, sh: int, rgba: bytes, dst_w: int, dst_h: int) -> Canvas:
    """Premultiplied-alpha bilinear upscale so Original reticles match HD slot dimensions."""
    cv = Canvas(dst_w, dst_h)
    dst = cv.buf
    for dy in range(dst_h):
        gy = ((dy + 0.5) * sh / dst_h) - 0.5
        y0 = max(0, min(sh - 1, int(math.floor(gy))))
        y1 = max(0, min(sh - 1, y0 + 1))
        fy = clamp01(gy - y0)
        for dx in range(dst_w):
            gx = ((dx + 0.5) * sw / dst_w) - 0.5
            x0 = max(0, min(sw - 1, int(math.floor(gx))))
            x1 = max(0, min(sw - 1, x0 + 1))
            fx = clamp01(gx - x0)

            weights = ((x0, y0, (1 - fx) * (1 - fy)), (x1, y0, fx * (1 - fy)),
                       (x0, y1, (1 - fx) * fy),       (x1, y1, fx * fy))
            pr = pg = pb = pa = 0.0
            for sx, sy, w in weights:
                i = (sy * sw + sx) * 4
                a = rgba[i + 3] / 255.0
                pr += rgba[i] * a * w
                pg += rgba[i + 1] * a * w
                pb += rgba[i + 2] * a * w
                pa += a * w
            di = (dy * dst_w + dx) * 4
            if pa > 1e-4:
                dst[di]     = min(255, int(pr / pa + 0.5))
                dst[di + 1] = min(255, int(pg / pa + 0.5))
                dst[di + 2] = min(255, int(pb / pa + 0.5))
                dst[di + 3] = min(255, int(pa * 255.0 + 0.5))
    return cv


# Clean geometric vector font (uppercase A-Z, 0-9) for crisp modern HUD/prompt typography
GLYPHS = {
    "A": [((0.15, 0.95), (0.50, 0.05)), ((0.85, 0.95), (0.50, 0.05)), ((0.27, 0.64), (0.73, 0.64))],
    "B": [((0.20, 0.05), (0.20, 0.95)), ((0.20, 0.05), (0.66, 0.05)), ((0.66, 0.05), (0.80, 0.17)),
          ((0.80, 0.17), (0.80, 0.36)), ((0.80, 0.36), (0.64, 0.48)), ((0.20, 0.48), (0.68, 0.48)),
          ((0.68, 0.48), (0.83, 0.60)), ((0.83, 0.60), (0.83, 0.82)), ((0.83, 0.82), (0.68, 0.95)),
          ((0.20, 0.95), (0.68, 0.95))],
    "L": [((0.22, 0.05), (0.22, 0.95)), ((0.22, 0.95), (0.82, 0.95))],
    "R": [((0.20, 0.05), (0.20, 0.95)), ((0.20, 0.05), (0.65, 0.05)), ((0.65, 0.05), (0.80, 0.18)),
          ((0.80, 0.18), (0.80, 0.38)), ((0.80, 0.38), (0.65, 0.50)), ((0.20, 0.50), (0.65, 0.50)),
          ((0.52, 0.50), (0.82, 0.95))],
    "S": [((0.78, 0.18), (0.65, 0.06)), ((0.65, 0.06), (0.34, 0.06)), ((0.34, 0.06), (0.20, 0.19)),
          ((0.20, 0.19), (0.20, 0.36)), ((0.20, 0.36), (0.33, 0.47)), ((0.33, 0.47), (0.67, 0.53)),
          ((0.67, 0.53), (0.80, 0.64)), ((0.80, 0.64), (0.80, 0.82)), ((0.80, 0.82), (0.66, 0.95)),
          ((0.66, 0.95), (0.33, 0.95)), ((0.33, 0.95), (0.19, 0.82))],
    "T": [((0.12, 0.06), (0.88, 0.06)), ((0.50, 0.06), (0.50, 0.95))],
    "X": [((0.17, 0.06), (0.83, 0.94)), ((0.83, 0.06), (0.17, 0.94))],
    "Y": [((0.16, 0.06), (0.50, 0.52)), ((0.84, 0.06), (0.50, 0.52)), ((0.50, 0.52), (0.50, 0.95))],
    "1": [((0.35, 0.22), (0.55, 0.06)), ((0.55, 0.06), (0.55, 0.95)), ((0.32, 0.95), (0.76, 0.95))],
    "2": [((0.20, 0.23), (0.33, 0.07)), ((0.33, 0.07), (0.67, 0.07)), ((0.67, 0.07), (0.80, 0.23)),
          ((0.80, 0.23), (0.80, 0.38)), ((0.80, 0.38), (0.20, 0.94)), ((0.20, 0.94), (0.82, 0.94))],
    "3": [((0.22, 0.16), (0.35, 0.06)), ((0.35, 0.06), (0.66, 0.06)), ((0.66, 0.06), (0.79, 0.20)),
          ((0.79, 0.20), (0.79, 0.37)), ((0.79, 0.37), (0.64, 0.49)), ((0.42, 0.49), (0.64, 0.49)),
          ((0.64, 0.49), (0.81, 0.62)), ((0.81, 0.62), (0.81, 0.81)), ((0.81, 0.81), (0.66, 0.95)),
          ((0.66, 0.95), (0.34, 0.95)), ((0.34, 0.95), (0.20, 0.84))],
}


def draw_text(cv: Canvas, text: str, cx: float, cy: float, gh: float, gw: float, spacing: float, thickness: float, color):
    total_w = len(text) * gw + max(0, len(text) - 1) * spacing
    start_x = cx - total_w * 0.5
    top_y = cy - gh * 0.5
    for i, ch in enumerate(text):
        gx = start_x + i * (gw + spacing)
        segs = GLYPHS.get(ch, [])
        for (ax, ay), (bx, by) in segs:
            cv.draw_line(gx + ax * gw, top_y + ay * gh, gx + bx * gw, top_y + by * gh, thickness, color)


# ---------------------------------------------------------------------------
# DXT5 (BC3) Fast Encoder + Corner Magic Tagging
# ---------------------------------------------------------------------------

def encode_dxt5_block(rgba_block: list) -> bytes:
    """Encode 16 (r,g,b,a) tuples into a 16-byte DXT5 block."""
    alphas = [p[3] for p in rgba_block]
    amin = min(alphas)
    amax = max(alphas)
    if amax == amin:
        alpha_hdr = bytes([amax, amax, 0, 0, 0, 0, 0, 0])
    else:
        a_bits = 0
        span = amax - amin
        for i, a in enumerate(alphas):
            # 8-level interpolation: 0=amax, 1=amin, 2..7=(7-k)*amax + k*amin
            t = (amax - a) * 7.0 / span
            q = int(t + 0.5)
            if q == 0:
                code = 0
            elif q >= 7:
                code = 1
            else:
                code = q + 1
            a_bits |= (code << (3 * i))
        alpha_hdr = bytes([amax, amin]) + a_bits.to_bytes(6, "little")

    # Color endpoint selection weighted by visible pixels
    vis = [p for p in rgba_block if p[3] > 8]
    if not vis:
        return alpha_hdr + b"\xff\xff\xff\xff\x00\x00\x00\x00"

    # Find min/max along luminance/principal axis
    def lum(p): return p[0] * 0.299 + p[1] * 0.587 + p[2] * 0.114
    p_min = min(vis, key=lum)
    p_max = max(vis, key=lum)

    def to565(p):
        return ((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3)

    c0 = to565(p_max)
    c1 = to565(p_min)
    if c0 == c1:
        return alpha_hdr + struct.pack("<HHI", c0, c1, 0)
    if c0 < c1:
        c0, c1 = c1, c0

    def from565(c):
        return (((c >> 11) & 31) * 255 // 31, ((c >> 5) & 63) * 255 // 63, (c & 31) * 255 // 31)

    r0, g0, b0 = from565(c0)
    r1, g1, b1 = from565(c1)
    pal = [
        (r0, g0, b0),
        (r1, g1, b1),
        ((2 * r0 + r1) // 3, (2 * g0 + g1) // 3, (2 * b0 + b1) // 3),
        ((r0 + 2 * r1) // 3, (g0 + 2 * g1) // 3, (b0 + 2 * b1) // 3),
    ]
    c_bits = 0
    for i, p in enumerate(rgba_block):
        if p[3] <= 8:
            best = 0
        else:
            pr, pg, pb = p[0], p[1], p[2]
            best = 0
            best_d = 10**9
            for k, (kr, kg, kb) in enumerate(pal):
                d = (pr - kr) * (pr - kr) + (pg - kg) * (pg - kg) + (pb - kb) * (pb - kb)
                if d < best_d:
                    best_d = d
                    best = k
        c_bits |= (best << (2 * i))
    return alpha_hdr + struct.pack("<HHI", c0, c1, c_bits)


def canvas_to_dds_dxt5(cv: Canvas, tag=None) -> bytes:
    w, h = cv.w, cv.h
    buf = cv.buf
    blocks = bytearray()
    for by in range(0, h, 4):
        for bx in range(0, w, 4):
            blk = []
            for py in range(4):
                yy = min(h - 1, by + py)
                row_off = yy * w * 4
                for px in range(4):
                    xx = min(w - 1, bx + px)
                    i = row_off + xx * 4
                    blk.append((buf[i], buf[i + 1], buf[i + 2], buf[i + 3]))
            blocks.extend(encode_dxt5_block(blk))

    if tag is not None:
        cat, slot_id, variant = tag
        # Force bottom-right 4x4 block alpha=0 (completely invisible) and embed 8-byte BMH! signature in color payload
        blocks[-16:-8] = b"\x00" * 8
        blocks[-8:] = struct.pack("<4sBBBB", b"BMH!", cat, slot_id, variant, 0xA5)

    pitch = max(1, (w + 3) // 4) * max(1, (h + 3) // 4) * 16
    # Standard 128-byte DDS header matching dynamicflash.umd exact flags
    hdr = struct.pack(
        "<4s7I44s2I4s5I20s",
        b"DDS ",
        124,           # dwSize
        0x00081007,    # DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT | DDSD_LINEARSIZE
        h, w, pitch,
        0, 0,          # dwDepth, dwMipMapCount = 0
        b"\x00" * 44,
        32,            # ddspf.dwSize
        0x00000004,    # DDPF_FOURCC
        b"DXT5",
        0, 0, 0, 0, 0,
        struct.pack("<5I", 0x00001000, 0, 0, 0, 0)  # DDSCAPS_TEXTURE + dwReserved2
    )
    return hdr + bytes(blocks)


# ---------------------------------------------------------------------------
# Minimalist High-Contrast Outline Controller Icons (256x256 -> 64x64 SSAA)
# ---------------------------------------------------------------------------

CONTROLLER_FILES = [
    "ICON_IK_JOY1.dds",           # 1:  A / Cross
    "ICON_IK_JOY2.dds",           # 2:  B / Circle
    "ICON_IK_JOY3.dds",           # 3:  X / Square
    "ICON_IK_JOY4.dds",           # 4:  Y / Triangle
    "ICON_IK_JOY5.dds",           # 5:  LB / L1
    "ICON_IK_JOY6.dds",           # 6:  RB / R1
    "ICON_IK_JOY7.dds",           # 7:  View / Create
    "ICON_IK_JOY8.dds",           # 8:  Menu / Options
    "ICON_IK_JOY9.dds",           # 9:  LS Click / L3
    "ICON_IK_JOY10.dds",          # 10: RS Click / R3
    "ICON_IK_JOY11.dds",          # 11: RT / R2
    "ICON_IK_JOY12.dds",          # 12: LT / L2
    "ICON_IK_JOY13.dds",          # 13: DPad Up
    "ICON_IK_JOY14.dds",          # 14: DPad Right
    "ICON_IK_JOY15.dds",          # 15: DPad Down
    "ICON_IK_JOY16.dds",          # 16: DPad Left
    "ICON_IK_DPAD.dds",           # 17: DPad Neutral
    "ICON_IK_ANALOGUP.dds",       # 18: Left Stick
    "ICON_IK_UP.dds",             # 19: Right Stick
    "ICON_MISC_DPAD_LEFTRIGHT.dds" # 20: DPad Left/Right
]

W_WHITE  = (255, 255, 255, 255)
W_SOFT   = (232, 238, 244, 235)
W_DIM    = (205, 215, 224, 175)
BG_TINT  = (12, 16, 20, 170)


def draw_dpad(cv: Canvas, active_dirs: set, ps5_style: bool):
    cx, cy = 128.0, 128.0
    cv.draw_circle(cx, cy, 102.0, 6.0, BG_TINT, fill=True)
    cv.draw_circle(cx, cy, 102.0, 10.5, W_DIM, fill=False)
    if not ps5_style:
        arms = {
            "U": (cx, cy - 58, 23, 27),
            "D": (cx, cy + 58, 23, 27),
            "L": (cx - 58, cy, 27, 23),
            "R": (cx + 58, cy, 27, 23),
        }
        for k, (ax, ay, hw, hh) in arms.items():
            if k in active_dirs:
                cv.draw_box(ax, ay, hw, hh, 6.0, 11.0, W_WHITE, fill=True)
            else:
                cv.draw_box(ax, ay, hw, hh, 6.0, 11.0, W_SOFT, fill=False)
        cv.draw_circle(cx, cy, 16.0, 9.0, W_DIM, fill=False)
    else:
        for k in ("U", "D", "L", "R"):
            is_act = k in active_dirs
            col = W_WHITE if is_act else W_SOFT
            if k in ("U", "D"):
                sy = cy - 48 if k == "U" else cy + 48
                cv.draw_box(cx, sy, 22, 25, 7.0, 11.0, col, fill=is_act)
            else:
                sx = cx - 48 if k == "L" else cx + 48
                cv.draw_box(sx, cy, 25, 22, 7.0, 11.0, col, fill=is_act)


def draw_bumper(cv: Canvas, is_right: bool, label: str):
    cv.draw_box(128, 128, 98, 52, 18.0, 6.0, BG_TINT, fill=True)
    cv.draw_box(128, 128, 98, 52, 18.0, 12.0, W_WHITE, fill=False)
    if not is_right:
        cv.draw_line(46, 76, 92, 76, 12.0, W_WHITE)
    else:
        cv.draw_line(164, 76, 210, 76, 12.0, W_WHITE)
    draw_text(cv, label, 128, 130, 54, 36, 14, 13.0, W_WHITE)


def draw_trigger(cv: Canvas, is_right: bool, label: str):
    cv.draw_box(128, 128, 74, 94, 22.0, 6.0, BG_TINT, fill=True)
    cv.draw_box(128, 128, 74, 94, 22.0, 12.0, W_WHITE, fill=False)
    cv.draw_line(78, 48, 178, 48, 12.0, W_WHITE)
    draw_text(cv, label, 128, 138, 56, 36, 12, 13.0, W_WHITE)


def draw_stick(cv: Canvas, label: str, pressed: bool):
    cv.draw_circle(128, 128, 100.0, 6.0, BG_TINT, fill=True)
    cv.draw_circle(128, 128, 100.0, 12.0, W_WHITE, fill=False)
    cv.draw_circle(128, 128, 72.0, 9.0, W_DIM, fill=False)
    draw_text(cv, label, 128, 120 if pressed else 128, 50, 32, 12, 12.5, W_WHITE)
    if pressed:
        cv.draw_line(106, 166, 128, 184, 11.0, W_WHITE)
        cv.draw_line(150, 166, 128, 184, 11.0, W_WHITE)


def generate_controller_icon(slot_id: int, family: str) -> bytes:
    """family: 'XboxSeries' (variant=1) or 'PS5' (variant=2), supersampled 256x256 -> 64x64."""
    cv = Canvas(256, 256)
    is_ps5 = (family == "PS5")
    variant = 2 if is_ps5 else 1

    if slot_id in (1, 2, 3, 4):
        xb_colors = {
            1: (130, 240, 170, 255), # A
            2: (250, 135, 135, 255), # B
            3: (135, 200, 255, 255), # X
            4: (255, 225, 130, 255), # Y
        }
        ps_colors = {
            1: (155, 205, 255, 255), # Cross
            2: (255, 145, 145, 255), # Circle
            3: (245, 165, 230, 255), # Square
            4: (135, 240, 190, 255), # Triangle
        }
        ring_col = ps_colors[slot_id] if is_ps5 else xb_colors[slot_id]
        cv.draw_circle(128, 128, 100.0, 6.0, BG_TINT, fill=True)
        cv.draw_circle(128, 128, 100.0, 12.5, ring_col, fill=False)
        if not is_ps5:
            lbl = {1: "A", 2: "B", 3: "X", 4: "Y"}[slot_id]
            draw_text(cv, lbl, 128, 128, 90, 64, 0, 14.0, W_WHITE)
        else:
            if slot_id == 1: # Cross
                cv.draw_line(88, 88, 168, 168, 14.5, W_WHITE)
                cv.draw_line(168, 88, 88, 168, 14.5, W_WHITE)
            elif slot_id == 2: # Circle
                cv.draw_circle(128, 128, 44.0, 14.0, W_WHITE, fill=False)
            elif slot_id == 3: # Square
                cv.draw_box(128, 128, 40.0, 40.0, 4.0, 14.0, W_WHITE, fill=False)
            elif slot_id == 4: # Triangle
                cv.paint_sdf(lambda px, py: sd_triangle_equilateral(px, py, 128, 136, 48.0), W_WHITE, stroke_px=14.0, fill=False, bbox=(64, 64, 192, 196))
    elif slot_id == 5:
        draw_bumper(cv, False, "L1" if is_ps5 else "LB")
    elif slot_id == 6:
        draw_bumper(cv, True, "R1" if is_ps5 else "RB")
    elif slot_id == 7:
        if not is_ps5:
            cv.draw_circle(128, 128, 96.0, 6.0, BG_TINT, fill=True)
            cv.draw_circle(128, 128, 96.0, 12.0, W_WHITE, fill=False)
            cv.draw_box(113, 113, 25.0, 21.0, 3.0, 11.0, W_WHITE, fill=False)
            cv.draw_box(143, 143, 25.0, 21.0, 3.0, 11.0, W_WHITE, fill=False)
        else:
            cv.draw_box(128, 144, 40.0, 64.0, 36.0, 6.0, BG_TINT, fill=True)
            cv.draw_box(128, 144, 40.0, 64.0, 36.0, 11.5, W_WHITE, fill=False)
            cv.draw_line(128, 44, 128, 66, 11.0, W_WHITE)
            cv.draw_line(92, 60, 108, 78, 11.0, W_WHITE)
            cv.draw_line(164, 60, 148, 78, 11.0, W_WHITE)
    elif slot_id == 8:
        if not is_ps5:
            cv.draw_circle(128, 128, 96.0, 6.0, BG_TINT, fill=True)
            cv.draw_circle(128, 128, 96.0, 12.0, W_WHITE, fill=False)
            for yy in (98, 128, 158):
                cv.draw_line(84, yy, 172, yy, 12.5, W_WHITE)
        else:
            cv.draw_box(128, 128, 48.0, 78.0, 42.0, 6.0, BG_TINT, fill=True)
            cv.draw_box(128, 128, 48.0, 78.0, 42.0, 11.5, W_WHITE, fill=False)
            for yy in (100, 128, 156):
                cv.draw_line(102, yy, 154, yy, 11.5, W_WHITE)
    elif slot_id == 9:
        draw_stick(cv, "L3" if is_ps5 else "LS", True)
    elif slot_id == 10:
        draw_stick(cv, "R3" if is_ps5 else "RS", True)
    elif slot_id == 11:
        draw_trigger(cv, True, "R2" if is_ps5 else "RT")
    elif slot_id == 12:
        draw_trigger(cv, False, "L2" if is_ps5 else "LT")
    elif slot_id == 13:
        draw_dpad(cv, {"U"}, is_ps5)
    elif slot_id == 14:
        draw_dpad(cv, {"R"}, is_ps5)
    elif slot_id == 15:
        draw_dpad(cv, {"D"}, is_ps5)
    elif slot_id == 16:
        draw_dpad(cv, {"L"}, is_ps5)
    elif slot_id == 17:
        draw_dpad(cv, set(), is_ps5)
    elif slot_id == 18:
        draw_stick(cv, "L" if is_ps5 else "LS", False)
    elif slot_id == 19:
        draw_stick(cv, "R" if is_ps5 else "RS", False)
    elif slot_id == 20:
        draw_dpad(cv, {"L", "R"}, is_ps5)

    return canvas_to_dds_dxt5(downsample_4x(cv), tag=(1, slot_id, variant))


# ---------------------------------------------------------------------------
# Crisp High-Contrast Minimalist Reticles (19 Textures)
# ---------------------------------------------------------------------------

RETICLE_SLOTS = [
    ("HUD_Reticles_HUD_Reticles.dds", 256, 128),  # 1: hitmarker
    ("HUD_Reticles_I17.dds",          128, 128),  # 2: shotgun arc
    ("HUD_Reticles_RedDot16_G.dds",   128, 128),  # 3: red dot
    ("HUD_Reticles_Ret_01.dds",       128,  32),  # 4: crosshair tick
    ("HUD_Reticles_Ret_01b.dds",       64,  32),  # 5: crosshair short tick
    ("HUD_Reticles_Ret_02b.dds",      128, 128),  # 6: triangle
    ("HUD_Reticles_Ret_03.dds",       128, 128),  # 7: no-target X
    ("HUD_Reticles_Ret_04.dds",        64,  64),  # 8: center dot
    ("HUD_Reticles_Ret_06.dds",       128, 128),  # 9: shotgun arc
    ("Ret_Arrow.dds",                 128,  64),  # 10: arrow chevron
    ("Ret_Dot.dds",                    64,  64),  # 11: center dot
    ("Ret_HitMark.dds",               256, 128),  # 12: hitmarker
    ("Ret_LaserDot.dds",              128, 128),  # 13: laser dot
    ("Ret_LineLong.dds",              128,  32),  # 14: long line
    ("Ret_LineLongOther.dds",         128,  32),  # 15: secondary long line
    ("Ret_LineShort.dds",              64,  32),  # 16: short line
    ("Ret_NoTarget.dds",              128, 128),  # 17: no-target X
    ("Ret_ShotGun.dds",               128, 128),  # 18: shotgun arc
    ("Ret_Triangle.dds",              128, 128),  # 19: triangle
]


def generate_reticle(slot_id: int, filename: str, w: int, h: int, style: str) -> bytes:
    """style: 'Minimalist' (variant=1), 'Crosshair' (variant=2), or 'DotOnly' (variant=3)"""
    cv = Canvas(w, h)
    if style == "Crosshair":
        variant = 2
    elif style == "DotOnly":
        variant = 3
    else:
        variant = 1

    dot_only = (style == "DotOnly")
    crosshair = (style == "Crosshair")

    # Pure white RGB allows Scaleform's native ColorTransform to tint red when aiming at enemies
    col_halo = (6, 10, 14, 225)
    col_hi   = (255, 255, 255, 255)

    def halo_line(x0, y0, x1, y1, thick, col=col_hi, halo_pad=4.5):
        cv.draw_line(x0, y0, x1, y1, thick + halo_pad, col_halo)
        cv.draw_line(x0, y0, x1, y1, thick, col)

    fn = filename.lower()
    if fn in ("hud_reticles_hud_reticles.dds", "ret_hitmark.dds"):
        halo_line(24, 16, 78, 48, 8.0)
        halo_line(232, 16, 178, 48, 8.0)
        halo_line(24, 112, 78, 80, 8.0)
        halo_line(232, 112, 178, 80, 8.0)
    elif fn in ("hud_reticles_i17.dds", "hud_reticles_ret_06.dds", "ret_shotgun.dds"):
        if crosshair:
            halo_line(14, 114, 114, 114, 11.0, halo_pad=5.0)
        elif not dot_only:
            cv.paint_sdf(lambda px, py: sd_arc(px, py, 16.0, 112.0, 86.0, -math.pi * 0.45, -0.05), col_halo, stroke_px=13.5, fill=False)
            cv.paint_sdf(lambda px, py: sd_arc(px, py, 16.0, 112.0, 86.0, -math.pi * 0.45, -0.05), col_hi, stroke_px=9.0, fill=False)
    elif fn in ("hud_reticles_reddot16_g.dds",):
        r_dot = 22.0 if dot_only else (10.0 if crosshair else 14.0)
        r_halo = r_dot + (7.0 if dot_only else 5.0)
        cv.draw_circle(64, 64, r_halo, 0.0, col_halo, fill=True)
        cv.draw_circle(64, 64, r_dot, 0.0, col_hi, fill=True)
    elif fn in ("hud_reticles_ret_04.dds", "ret_dot.dds"):
        r_dot = 17.0 if dot_only else (10.0 if crosshair else 13.0)
        r_halo = r_dot + (6.0 if dot_only else 4.5)
        cv.draw_circle(32, 32, r_halo, 0.0, col_halo, fill=True)
        cv.draw_circle(32, 32, r_dot, 0.0, col_hi, fill=True)
    elif fn in ("ret_laserdot.dds",):
        r_dot = 22.0 if dot_only else (12.0 if crosshair else 15.0)
        r_halo = r_dot + (7.0 if dot_only else 5.5)
        cv.draw_circle(64, 64, r_halo, 0.0, col_halo, fill=True)
        cv.draw_circle(64, 64, r_dot, 0.0, col_hi, fill=True)
    elif fn in ("hud_reticles_ret_01.dds", "ret_linelong.dds"):
        if crosshair:
            halo_line(4, 16, 124, 16, 12.0, halo_pad=5.0)
        elif not dot_only:
            halo_line(6, 16, 122, 16, 10.0)
    elif fn in ("ret_linelongother.dds",):
        if crosshair:
            halo_line(4, 16, 124, 16, 11.0, halo_pad=5.0)
        elif not dot_only:
            halo_line(6, 16, 122, 16, 9.5)
    elif fn in ("hud_reticles_ret_01b.dds", "ret_lineshort.dds"):
        if crosshair:
            halo_line(4, 16, 60, 16, 11.0, halo_pad=5.0)
        elif not dot_only:
            halo_line(6, 16, 58, 16, 9.0)
    elif fn in ("ret_arrow.dds",):
        if crosshair:
            halo_line(14, 32, 114, 32, 11.0, halo_pad=5.0)
        elif not dot_only:
            halo_line(18, 52, 64, 14, 10.0)
            halo_line(110, 52, 64, 14, 10.0)
    elif fn in ("hud_reticles_ret_02b.dds", "ret_triangle.dds"):
        if crosshair:
            halo_line(14, 64, 114, 64, 11.0, halo_pad=5.0)
        elif not dot_only:
            halo_line(18, 22, 64, 108, 10.0)
            halo_line(110, 22, 64, 108, 10.0)
            halo_line(18, 22, 110, 22, 9.0)
    elif fn in ("hud_reticles_ret_03.dds", "ret_notarget.dds"):
        halo_line(22, 22, 106, 106, 9.5)
        halo_line(106, 22, 22, 106, 9.5)

    return canvas_to_dds_dxt5(cv, tag=(2, slot_id, variant))


# ---------------------------------------------------------------------------
# UISystem.ini HD Vector & Font Cache Upgrade (Fits Scaleform TexUpdLimits)
# ---------------------------------------------------------------------------

def generate_hd_uisystem_ini(raw_win: bytes, win_files: dict):
    _, off, sz = win_files["config\\uisystem.ini"]
    ini_text = raw_win[off:off + sz].decode("utf-8", errors="replace")

    replacements = {
        "EnableFontCache": "1",
        "GlyphCacheTextureWidth": "2048",
        "GlyphCacheTextureHeight": "2048",
        "GlyphCacheMaxSlotHeight": "128",
        "GlyphCacheMaxRasterScale": "4.0",
        "HudGlyphCacheTextureWidth": "2048",
        "HudGlyphCacheTextureHeight": "2048",
        "HudGlyphCacheMaxSlotHeight": "128",
        "HudGlyphCacheMaxRasterScale": "4.0",
        "AdvHudGlyphCacheTextureWidth": "2048",
        "AdvHudGlyphCacheTextureHeight": "2048",
        "AdvHudGlyphCacheMaxSlotHeight": "128",
        "AdvHudGlyphCacheMaxRasterScale": "4.0",
        "ToleranceCurveTolerance": "0.35f",
        "ToleranceCollinearityTolerance": "0.35f",
        "ToleranceEdgeAAScale": "0.95f",
    }

    lines = ini_text.splitlines(keepends=True)
    in_sys = False
    out_lines = []
    for line in lines:
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            in_sys = (stripped.lower() in ("[system]", "[systemwin32]"))
        elif in_sys and "=" in stripped:
            k, _ = stripped.split("=", 1)
            if k in replacements:
                eol = "\r\n" if line.endswith("\r\n") else "\n"
                line = f"{k}={replacements[k]}{eol}"
        out_lines.append(line)

    out_path = os.path.join(ASSETS_DIR, "config", "UISystem.ini")
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w", encoding="utf-8", newline="") as f:
        f.write("".join(out_lines))
    print(f"Generated HD UISystem.ini -> {out_path}")


def tag_original_dds(dds: bytes, cat: int, slot_id: int) -> bytes:
    """Attach invisible BMH! signature in bottom-right corner block if it's DXT5, else return untouched."""
    if len(dds) >= 144 and dds[84:88] == b"DXT5":
        b = bytearray(dds)
        b[-16:-8] = b"\x00" * 8
        b[-8:] = struct.pack("<4sBBBB", b"BMH!", cat, slot_id, 0, 0xA5)
        return bytes(b)
    return dds


def main():
    os.makedirs(ASSETS_DIR, exist_ok=True)

    print("Unpacking dynamicwin.umd in memory...")
    raw_win = unpack_epck_arc(os.path.join(GAME_SYSTEM_DIR, "dynamicwin.umd"))
    win_files = parse_arc_directory(raw_win)
    generate_hd_uisystem_ini(raw_win, win_files)

    print("Unpacking dynamicflash.umd in memory to extract original reference packs...")
    raw_flash = unpack_epck_arc(os.path.join(GAME_SYSTEM_DIR, "dynamicflash.umd"))
    flash_files = parse_arc_directory(raw_flash)

    # 1. Controller Icons (XboxSeries, PS5, Original) — all exact 64x64 DXT5 (4,224 bytes)
    for fam in ("XboxSeries", "PS5", "Original"):
        os.makedirs(os.path.join(ASSETS_DIR, "Controller", fam), exist_ok=True)

    for slot_id, fname in enumerate(CONTROLLER_FILES, start=1):
        for fam in ("XboxSeries", "PS5"):
            data = generate_controller_icon(slot_id, fam)
            with open(os.path.join(ASSETS_DIR, "Controller", fam, fname), "wb") as f:
                f.write(data)
        key = f"flash\\textures\\sc6iconspc\\{fname.lower()}"
        if key in flash_files:
            _, off, sz = flash_files[key]
            orig_data = tag_original_dds(raw_flash[off:off + sz], 1, slot_id)
            with open(os.path.join(ASSETS_DIR, "Controller", "Original", fname), "wb") as f:
                f.write(orig_data)
    print(f"Generated 20 XboxSeries + 20 PS5 + 20 Original controller icons (64x64 DXT5).")

    # 2. Reticles (Minimalist, Crosshair, DotOnly, Original) — matching slot dimensions across all 4 packs
    for style in ("Minimalist", "Crosshair", "DotOnly", "Original"):
        os.makedirs(os.path.join(ASSETS_DIR, "Reticles", style), exist_ok=True)

    for slot_id, (fname, w, h) in enumerate(RETICLE_SLOTS, start=1):
        for style in ("Minimalist", "Crosshair", "DotOnly"):
            data = generate_reticle(slot_id, fname, w, h, style)
            with open(os.path.join(ASSETS_DIR, "Reticles", style, fname), "wb") as f:
                f.write(data)
        key = f"flash\\textures\\hud_reticles\\{fname.lower()}"
        if key in flash_files:
            _, off, sz = flash_files[key]
            orig_dds = raw_flash[off:off + sz]
            sw, sh, rgba = decode_dds_dxt5_to_rgba(orig_dds)
            cv_up = upscale_rgba_to_canvas(sw, sh, rgba, w, h)
            orig_data = canvas_to_dds_dxt5(cv_up, tag=(2, slot_id, 0))
            with open(os.path.join(ASSETS_DIR, "Reticles", "Original", fname), "wb") as f:
                f.write(orig_data)
    print(f"Generated 19 Minimalist + 19 Crosshair + 19 DotOnly + 19 Original reticle textures.")


if __name__ == "__main__":
    main()
