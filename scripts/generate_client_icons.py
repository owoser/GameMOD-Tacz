#!/usr/bin/env python3
"""Deterministic generator for the finalized Bedrock Ops client UI icon library.

Style: Battlefield x COD military flat silhouette (64x64 RGBA, straight pure-white alpha mask).
All source icons are rendered on a 512x512 single-channel alpha canvas (8x supersampling)
and downsampled with LANCZOS into pure-white (#FFFFFF) straight-alpha 64x64 RGBA PNGs so
MinecraftUIRenderContext::flushImages can tint them cleanly without dark edge fringes.

Finalized output layout:
  resources/client/icons/<id>.png       (75 locked production icons; kill_headshot = 爆头 F · 弹道穿颅)
  resources/client/icons/manifest.json  (single authoritative icon catalog)
"""

from __future__ import annotations

import argparse
import json
import math
import shutil
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Sequence

from PIL import Image, ImageDraw, ImageFont

WORK_SIZE = 512
OUT_SIZE = 64
Point = tuple[float, float]


def cubic_bezier(p0: Point, p1: Point, p2: Point, p3: Point, steps: int = 28) -> list[Point]:
    pts: list[Point] = []
    for i in range(steps + 1):
        t = i / steps
        u = 1.0 - t
        x = (u**3) * p0[0] + 3 * (u**2) * t * p1[0] + 3 * u * (t**2) * p2[0] + (t**3) * p3[0]
        y = (u**3) * p0[1] + 3 * (u**2) * t * p1[1] + 3 * u * (t**2) * p2[1] + (t**3) * p3[1]
        pts.append((x, y))
    return pts


def quad_bezier(p0: Point, p1: Point, p2: Point, steps: int = 24) -> list[Point]:
    pts: list[Point] = []
    for i in range(steps + 1):
        t = i / steps
        u = 1.0 - t
        x = (u**2) * p0[0] + 2 * u * t * p1[0] + (t**2) * p2[0]
        y = (u**2) * p0[1] + 2 * u * t * p1[1] + (t**2) * p2[1]
        pts.append((x, y))
    return pts


def arc_points(cx: float, cy: float, r: float, deg_start: float, deg_end: float, steps: int = 36) -> list[Point]:
    pts: list[Point] = []
    for i in range(steps + 1):
        a = math.radians(deg_start + (deg_end - deg_start) * (i / steps))
        pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return pts


def mirror_x(pts: Sequence[Point], cx: float = 256.0) -> list[Point]:
    return [(2 * cx - x, y) for (x, y) in pts]


class AlphaCanvas:
    def __init__(self, size: int = WORK_SIZE) -> None:
        self.size = size
        self.mask = Image.new("L", (size, size), 0)
        self.draw = ImageDraw.Draw(self.mask)

    def poly(self, pts: Sequence[Point], value: int = 255) -> None:
        self.draw.polygon(list(pts), fill=value)

    def chamfer_rect(self, x0: float, y0: float, x1: float, y1: float, c: float, value: int = 255) -> None:
        c = max(0.0, min(c, (x1 - x0) * 0.49, (y1 - y0) * 0.49))
        pts = [
            (x0 + c, y0),
            (x1 - c, y0),
            (x1, y0 + c),
            (x1, y1 - c),
            (x1 - c, y1),
            (x0 + c, y1),
            (x0, y1 - c),
            (x0, y0 + c),
        ]
        self.poly(pts, value)

    def rect(self, x0: float, y0: float, x1: float, y1: float, value: int = 255) -> None:
        self.draw.rectangle([x0, y0, x1, y1], fill=value)

    def circle(self, cx: float, cy: float, r: float, value: int = 255) -> None:
        self.draw.ellipse([cx - r, cy - r, cx + r, cy + r], fill=value)

    def ellipse(self, x0: float, y0: float, x1: float, y1: float, value: int = 255) -> None:
        self.draw.ellipse([x0, y0, x1, y1], fill=value)

    def ring(self, cx: float, cy: float, r_outer: float, r_inner: float, value: int = 255) -> None:
        if value == 0:
            self.thick_arc(cx, cy, (r_outer + r_inner) * 0.5, r_outer - r_inner, 0.0, 360.0, value=0, steps=64)
        else:
            self.circle(cx, cy, r_outer, value)
            self.circle(cx, cy, r_inner, 0)

    def line(self, p0: Point, p1: Point, width: float, value: int = 255, cap: str = "butt") -> None:
        dx = p1[0] - p0[0]
        dy = p1[1] - p0[1]
        length = math.hypot(dx, dy)
        if length < 1e-6:
            return
        ux, uy = dx / length, dy / length
        nx, ny = -uy * (width * 0.5), ux * (width * 0.5)
        sx, sy = p0[0], p0[1]
        ex, ey = p1[0], p1[1]
        if cap == "square":
            sx -= ux * (width * 0.5)
            sy -= uy * (width * 0.5)
            ex += ux * (width * 0.5)
            ey += uy * (width * 0.5)
        self.poly([(sx + nx, sy + ny), (ex + nx, ey + ny), (ex - nx, ey - ny), (sx - nx, sy - ny)], value)
        if cap == "round":
            self.circle(p0[0], p0[1], width * 0.5, value)
            self.circle(p1[0], p1[1], width * 0.5, value)

    def polyline(self, pts: Sequence[Point], width: float, closed: bool = False, value: int = 255, cap: str = "round") -> None:
        count = len(pts)
        if count < 2:
            return
        limit = count if closed else count - 1
        for i in range(limit):
            self.line(pts[i], pts[(i + 1) % count], width, value=value, cap=cap)

    def thick_arc(
        self,
        cx: float,
        cy: float,
        r: float,
        width: float,
        deg_start: float,
        deg_end: float,
        value: int = 255,
        steps: int = 40,
    ) -> None:
        half = width * 0.5
        outer = arc_points(cx, cy, r + half, deg_start, deg_end, steps)
        inner = list(reversed(arc_points(cx, cy, max(1.0, r - half), deg_start, deg_end, steps)))
        self.poly(outer + inner, value)

    def to_rgba(self, out_size: int = OUT_SIZE) -> Image.Image:
        alpha = self.mask.resize((out_size, out_size), Image.Resampling.LANCZOS)
        rgba = Image.new("RGBA", (out_size, out_size), (255, 255, 255, 0))
        rgba.putalpha(alpha)
        return rgba


def draw_tactical_skull(
    cv: AlphaCanvas,
    cx: float = 256.0,
    cy: float = 256.0,
    scale: float = 1.0,
    tilt_deg: float = 0.0,
    cut_teeth: bool = True,
) -> None:
    """Draws a crisp, angular FPS tactical skull silhouette."""
    rad = math.radians(tilt_deg)
    ca, sa = math.cos(rad), math.sin(rad)

    def tx(pts: Sequence[Point]) -> list[Point]:
        out: list[Point] = []
        for x, y in pts:
            dx, dy = x * scale, y * scale
            out.append((cx + dx * ca - dy * sa, cy + dx * sa + dy * ca))
        return out

    right_half = (
        arc_points(0.0, -34.0, 128.0, -90.0, 14.0, 22)
        + [(124.0, 26.0), (104.0, 62.0), (80.0, 82.0), (74.0, 134.0), (48.0, 152.0), (0.0, 152.0)]
    )
    left_half = list(reversed(mirror_x(right_half, 0.0)))
    cv.poly(tx(right_half + left_half[1:-1]), 255)

    eye_r = [(24.0, -24.0), (92.0, -40.0), (96.0, 8.0), (68.0, 30.0), (22.0, 14.0)]
    cv.poly(tx(eye_r), 0)
    cv.poly(tx(mirror_x(eye_r, 0.0)), 0)

    nose = [(0.0, 24.0), (20.0, 74.0), (6.0, 80.0), (0.0, 68.0), (-6.0, 80.0), (-20.0, 74.0)]
    cv.poly(tx(nose), 0)

    if cut_teeth:
        for x_off in (-32.0, 0.0, 32.0):
            slot = [
                (x_off - 7.5, 106.0),
                (x_off + 7.5, 106.0),
                (x_off + 7.5, 158.0),
                (x_off - 7.5, 158.0),
            ]
            cv.poly(tx(slot), 0)


def draw_cartridge(cv: AlphaCanvas, cx: float, cy: float, width: float = 52.0, height: float = 210.0) -> None:
    """Draws an upright rifle cartridge silhouette centered around (cx, cy)."""
    hw = width * 0.5
    top = cy - height * 0.5
    bot = cy + height * 0.5
    neck_y = top + height * 0.34
    shoulder_y = top + height * 0.48
    rim_y = bot - height * 0.09
    pts = [
        (cx, top),
        (cx + hw * 0.62, neck_y),
        (cx + hw, shoulder_y),
        (cx + hw, rim_y - 10),
        (cx + hw * 0.78, rim_y),
        (cx + hw, rim_y + 8),
        (cx + hw, bot),
        (cx - hw, bot),
        (cx - hw, rim_y + 8),
        (cx - hw * 0.78, rim_y),
        (cx - hw, rim_y - 10),
        (cx - hw, shoulder_y),
        (cx - hw * 0.62, neck_y),
    ]
    cv.poly(pts, 255)


# ===========================================================================
# CORE KILL FEED / HITMARKER / GUNSMITH SLOTS / PING / UI / MODES ICONS
# ===========================================================================

def icon_kill_melee() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.poly([(166, 314), (366, 114), (456, 56), (414, 154), (206, 362)], 255)
    cv.line((238, 290), (356, 172), 16, value=0, cap="round")
    cv.line((138, 286), (226, 374), 28, value=255, cap="butt")
    cv.line((168, 344), (82, 430), 40, value=255, cap="butt")
    cv.line((122, 368), (144, 390), 10, value=0, cap="butt")
    cv.line((100, 390), (122, 412), 10, value=0, cap="butt")
    cv.poly([(56, 444), (92, 408), (112, 428), (76, 464)], 255)
    return cv


def icon_kill_explosion() -> AlphaCanvas:
    cv = AlphaCanvas()
    cx, cy = 256.0, 260.0
    rays = [
        (-90, 204), (-58, 118), (-32, 184), (0, 126),
        (26, 198), (58, 122), (88, 178), (122, 118),
        (148, 194), (176, 120), (-148, 188), (-118, 118),
    ]
    cv.poly([(cx + r * math.cos(math.radians(d)), cy + r * math.sin(math.radians(d))) for d, r in rays], 255)
    cv.ring(cx, cy, 74, 46, value=0)
    cv.poly([(414, 72), (464, 58), (446, 108)], 255)
    cv.poly([(56, 102), (96, 86), (82, 128)], 255)
    cv.poly([(436, 404), (470, 434), (414, 438)], 255)
    return cv


def icon_kill_wallbang() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.poly([(194, 72), (288, 46), (318, 206), (224, 232)], 255)
    cv.poly([(232, 282), (326, 256), (356, 434), (262, 460)], 255)
    cv.line((44, 256), (202, 256), 28, value=255, cap="butt")
    cv.line((68, 210), (168, 210), 16, value=255, cap="butt")
    cv.poly([(342, 224), (416, 224), (476, 256), (416, 288), (342, 288)], 255)
    cv.poly([(338, 176), (396, 146), (366, 198)], 255)
    cv.poly([(338, 336), (396, 366), (366, 314)], 255)
    return cv


def icon_kill_fall() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.poly([(48, 66), (234, 66), (234, 128), (144, 128), (112, 240), (48, 240)], 255)
    cv.line((326, 98), (326, 314), 38, value=255, cap="butt")
    cv.poly([(246, 274), (406, 274), (326, 382)], 255)
    cv.line((326, 56), (326, 78), 38, value=255, cap="butt")
    cv.poly([(146, 416), (294, 416), (278, 456), (146, 456)], 255)
    cv.poly([(358, 416), (464, 416), (464, 456), (374, 456)], 255)
    return cv


def icon_kill_suicide() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.thick_arc(256, 210, 134, 40, 180, 360, value=255, steps=40)
    cv.line((122, 210), (122, 336), 40, value=255, cap="butt")
    cv.line((390, 208), (390, 246), 40, value=255, cap="butt")
    cv.poly([(324, 244), (456, 244), (390, 332)], 255)
    draw_tactical_skull(cv, cx=244.0, cy=390.0, scale=0.45, cut_teeth=False)
    return cv


def icon_kill_assist() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.poly([(72, 148), (168, 148), (272, 256), (168, 364), (72, 364), (176, 256)], 255)
    cv.poly([(224, 148), (320, 148), (424, 256), (320, 364), (224, 364), (328, 256)], 255)
    cv.circle(412, 114, 62, value=0)
    cv.line((372, 114), (452, 114), 26, value=255, cap="butt")
    cv.line((412, 74), (412, 154), 26, value=255, cap="butt")
    return cv


def icon_hitmarker_normal() -> AlphaCanvas:
    cv = AlphaCanvas()
    for sx, sy in ((-1, -1), (1, -1), (-1, 1), (1, 1)):
        cv.line((256 + sx * 76, 256 + sy * 76), (256 + sx * 194, 256 + sy * 194), 30, value=255, cap="butt")
    return cv


def icon_hitmarker_headshot() -> AlphaCanvas:
    cv = AlphaCanvas()
    for sx, sy in ((-1, -1), (1, -1), (-1, 1), (1, 1)):
        cv.line((256 + sx * 66, 256 + sy * 66), (256 + sx * 188, 256 + sy * 188), 32, value=255, cap="butt")
        cv.line((256 + sx * 198, 256 + sy * 198), (256 + sx * 226, 256 + sy * 226), 44, value=255, cap="butt")
    cv.poly([(256, 36), (284, 102), (256, 134), (228, 102)], 255)
    cv.poly([(256, 476), (284, 410), (256, 378), (228, 410)], 255)
    return cv


def icon_hitmarker_kill() -> AlphaCanvas:
    cv = AlphaCanvas()
    for sx, sy in ((-1, -1), (1, -1), (-1, 1), (1, 1)):
        p_in = (256 + sx * 68, 256 + sy * 68)
        p_out = (256 + sx * 204, 256 + sy * 204)
        cv.line(p_in, p_out, 32, value=255, cap="butt")
        nx, ny = -sy, sx
        cv.line((p_out[0] - nx * 42, p_out[1] - ny * 42), (p_out[0] + nx * 42, p_out[1] + ny * 42), 24, value=255, cap="butt")
    return cv


def icon_slot_scope() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.poly([
        (48, 186), (138, 186), (176, 208), (298, 208), (344, 174), (464, 174),
        (464, 298), (344, 298), (298, 264), (176, 264), (138, 286), (48, 286),
    ], 255)
    cv.chamfer_rect(212, 152, 274, 208, 8, 255)
    cv.rect(164, 260, 204, 326, 255)
    cv.rect(284, 260, 324, 326, 255)
    cv.chamfer_rect(142, 318, 346, 356, 10, 255)
    cv.line((436, 198), (436, 274), 14, value=0, cap="butt")
    return cv


def icon_slot_muzzle() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.chamfer_rect(44, 212, 114, 300, 10, 255)
    cv.chamfer_rect(114, 184, 468, 328, 18, 255)
    cv.line((138, 184), (138, 328), 14, value=0, cap="butt")
    for x0 in (224, 286, 348):
        cv.line((x0, 218), (x0 + 28, 294), 18, value=0, cap="butt")
    cv.rect(442, 240, 472, 272, 0)
    return cv


def icon_slot_stock() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.rect(46, 156, 140, 224, 255)
    cv.poly([(120, 154), (430, 154), (452, 176), (452, 368), (414, 376), (376, 354), (134, 260), (120, 226)], 255)
    cv.chamfer_rect(192, 130, 364, 166, 10, 255)
    cv.poly([(190, 212), (370, 212), (370, 308)], 0)
    cv.line((414, 178), (414, 344), 14, value=0, cap="butt")
    return cv


def icon_slot_grip() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.chamfer_rect(152, 74, 360, 146, 12, 255)
    cv.rect(196, 114, 232, 134, 0)
    cv.poly([(194, 146), (318, 146), (300, 424), (276, 444), (196, 444), (176, 418)], 255)
    for y in (216, 276, 336):
        cv.line((184, y), (242, y), 14, value=0, cap="butt")
    cv.chamfer_rect(170, 410, 306, 446, 10, 255)
    return cv


def icon_slot_extended_mag() -> AlphaCanvas:
    cv = AlphaCanvas()
    back = quad_bezier((162, 74), (178, 248), (242, 410), 28)
    front = list(reversed(quad_bezier((300, 56), (318, 224), (382, 370), 28)))
    cv.poly(back + front, 255)
    cv.poly([(188, 52), (274, 42), (274, 80), (188, 90)], 0)
    cv.poly([(220, 400), (398, 356), (412, 408), (234, 452)], 255)
    for idx in (0.30, 0.54, 0.78):
        bx = 166 + (246 - 166) * idx
        by = 86 + (400 - 86) * idx
        cv.line((bx + 26, by - 4), (bx + 114, by - 28), 18, value=0, cap="butt")
    return cv


def icon_slot_laser() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.chamfer_rect(44, 198, 258, 316, 16, 255)
    cv.chamfer_rect(94, 168, 174, 206, 8, 255)
    cv.chamfer_rect(254, 224, 294, 292, 8, 255)
    cv.chamfer_rect(80, 234, 186, 280, 8, 0)
    cv.line((318, 258), (374, 258), 18, value=255, cap="butt")
    cv.line((396, 258), (434, 258), 18, value=255, cap="butt")
    cv.poly([(458, 224), (486, 258), (458, 292), (430, 258)], 255)
    return cv


def make_ping_icon(active_bars: int) -> AlphaCanvas:
    cv = AlphaCanvas()
    bar_w, gap, start_x, bottom = 64.0, 28.0, 84.0, 428.0
    for i, h in enumerate((110.0, 186.0, 266.0, 344.0)):
        x0 = start_x + i * (bar_w + gap)
        cv.chamfer_rect(x0, bottom - h, x0 + bar_w, bottom, 10, value=255 if (i + 1) <= active_bars else 68)
    if active_bars == 0:
        cv.chamfer_rect(108, 72, 168, 214, 10, value=255)
        cv.chamfer_rect(108, 236, 168, 286, 10, value=255)
    return cv


def icon_currency_killpoint() -> AlphaCanvas:
    cv = AlphaCanvas()
    cx, cy, r = 256.0, 256.0, 198.0
    cv.poly([(cx + r * math.cos(math.radians(60 * i - 90)), cy + r * math.sin(math.radians(60 * i - 90))) for i in range(6)], 255)
    hex_out = [(cx + 150 * math.cos(math.radians(60 * i - 90)), cy + 150 * math.sin(math.radians(60 * i - 90))) for i in range(6)]
    cv.polyline(hex_out + [hex_out[0]], 20, closed=False, value=0, cap="round")
    cv.ring(cx, cy, 78, 52, value=0)
    cv.line((cx - 102, cy), (cx - 24, cy), 22, value=0, cap="butt")
    cv.line((cx + 24, cy), (cx + 102, cy), 22, value=0, cap="butt")
    cv.line((cx, cy - 102), (cx, cy - 24), 22, value=0, cap="butt")
    cv.line((cx, cy + 24), (cx, cy + 102), 22, value=0, cap="butt")
    cv.circle(cx, cy, 16, value=0)
    return cv


def icon_currency_coin() -> AlphaCanvas:
    cv = AlphaCanvas()
    cx, cy, r = 256.0, 256.0, 198.0
    cv.poly([(cx + r * math.cos(math.radians(45 * i + 22.5)), cy + r * math.sin(math.radians(45 * i + 22.5))) for i in range(8)], 255)
    cv.ring(cx, cy, 150, 126, value=0)
    cv.poly([(174, 316), (256, 162), (338, 316), (292, 316), (256, 238), (220, 316)], 0)
    cv.poly([(224, 336), (288, 336), (256, 288)], 0)
    return cv


def icon_ui_lock() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.poly([
        (158, 224), (158, 134), (206, 78), (306, 78), (354, 134), (354, 224),
        (310, 224), (310, 150), (282, 118), (230, 118), (202, 150), (202, 224),
    ], 255)
    cv.chamfer_rect(108, 212, 404, 444, 26, 255)
    cv.circle(256, 304, 34, value=0)
    cv.poly([(236, 316), (276, 316), (284, 386), (228, 386)], 0)
    return cv


def icon_ui_check() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.poly([(68, 266), (122, 212), (208, 298), (390, 116), (444, 170), (208, 406)], 255)
    return cv


def icon_ui_supply_crate() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.chamfer_rect(58, 96, 454, 170, 18, 255)
    cv.chamfer_rect(76, 188, 436, 424, 22, 255)
    cv.chamfer_rect(222, 148, 290, 214, 8, 255)
    cv.rect(236, 172, 276, 192, 0)
    cv.line((194, 308), (318, 308), 34, value=0, cap="butt")
    cv.line((256, 246), (256, 370), 34, value=0, cap="butt")
    return cv


def icon_ui_shop_tag() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.thick_arc(256, 166, 72, 28, 180, 360, value=255, steps=28)
    cv.poly([(98, 176), (414, 176), (442, 438), (70, 438)], 255)
    cv.poly([(70, 408), (100, 438), (70, 438)], 0)
    cv.poly([(442, 408), (442, 438), (412, 438)], 0)
    cv.poly([(256, 232), (324, 306), (256, 380), (188, 306)], 0)
    cv.poly([(256, 266), (290, 306), (256, 346), (222, 306)], 255)
    return cv


def icon_ui_gunsmith() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.line((138, 138), (392, 392), 48, value=255, cap="round")
    cv.circle(122, 122, 72, value=255)
    cv.poly([(36, 98), (98, 36), (156, 94), (138, 138), (94, 156)], 0)
    cv.circle(394, 394, 36, value=255)
    cv.circle(394, 394, 14, value=0)

    cv.line((102, 410), (410, 102), 68, value=0, cap="butt")
    cv.line((102, 410), (206, 306), 54, value=255, cap="round")
    cv.line((194, 318), (382, 130), 26, value=255, cap="butt")
    cv.poly([(362, 110), (402, 70), (442, 70), (442, 110), (402, 150)], 255)
    return cv


def icon_ui_dogtag() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.chamfer_rect(82, 74, 298, 368, 28, 255)
    cv.chamfer_rect(182, 126, 444, 456, 38, 0)
    cv.chamfer_rect(204, 148, 424, 438, 28, 255)
    cv.circle(136, 128, 16, value=0)
    cv.circle(258, 202, 16, value=0)
    cv.line((248, 276), (380, 276), 18, value=0, cap="butt")
    cv.line((248, 326), (356, 326), 18, value=0, cap="butt")
    cv.line((248, 376), (324, 376), 18, value=0, cap="butt")
    return cv


def icon_ui_match() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.poly([(94, 72), (418, 72), (418, 266), (356, 376), (256, 452), (156, 376), (94, 266)], 255)
    cv.ring(256, 236, 92, 68, value=0)
    cv.line((256, 118), (256, 196), 20, value=0, cap="butt")
    cv.line((256, 276), (256, 354), 20, value=0, cap="butt")
    cv.line((138, 236), (216, 236), 20, value=0, cap="butt")
    cv.line((296, 236), (374, 236), 20, value=0, cap="butt")
    cv.circle(256, 236, 22, value=0)
    return cv


def icon_ui_settings() -> AlphaCanvas:
    cv = AlphaCanvas()
    cx, cy = 256.0, 256.0
    cv.circle(cx, cy, 152, value=255)
    for i in range(8):
        a = math.radians(i * 45.0)
        cv.line((cx + math.cos(a) * 124, cy + math.sin(a) * 124), (cx + math.cos(a) * 204, cy + math.sin(a) * 204), 62, value=255, cap="butt")
    cv.circle(cx, cy, 74, value=0)
    return cv


def icon_mode_td() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.poly([(96, 68), (416, 68), (416, 268), (356, 376), (256, 454), (156, 376), (96, 268)], 255)
    cv.line((142, 378), (370, 108), 30, value=0, cap="butt")
    cv.poly([(180, 146), (222, 188), (180, 230), (138, 188)], 0)
    cv.poly([(332, 248), (374, 290), (332, 332), (290, 290)], 0)
    return cv


def icon_mode_dom() -> AlphaCanvas:
    cv = AlphaCanvas()
    for bx, by in ((256, 134), (134, 348), (378, 348)):
        cv.poly([(bx, by - 82), (bx + 82, by), (bx, by + 82), (bx - 82, by)], 255)
        cv.poly([(bx, by - 46), (bx + 46, by), (bx, by + 46), (bx - 46, by)], 0)
        cv.poly([(bx, by - 22), (bx + 22, by), (bx, by + 22), (bx - 22, by)], 255)
    cv.line((212, 210), (178, 272), 14, value=255, cap="butt")
    cv.line((300, 210), (334, 272), 14, value=255, cap="butt")
    cv.line((214, 348), (298, 348), 14, value=255, cap="butt")
    return cv


def icon_mode_snd() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.chamfer_rect(84, 168, 372, 434, 24, 255)
    cv.rect(144, 152, 178, 444, 255)
    cv.rect(282, 152, 316, 444, 255)
    cv.chamfer_rect(128, 224, 328, 310, 10, 0)
    for kx in (152, 214, 276):
        cv.rect(kx, 344, kx + 32, 376, 0)
    cv.thick_arc(348, 176, 56, 20, -100, 10, value=255, steps=20)
    sx, sy = 414.0, 114.0
    cv.poly([
        (sx, sy - 64), (sx + 18, sy - 18), (sx + 64, sy), (sx + 18, sy + 18),
        (sx, sy + 64), (sx - 18, sy + 18), (sx - 64, sy), (sx - 18, sy - 18),
    ], 255)
    return cv


def icon_mode_ffa() -> AlphaCanvas:
    cv = AlphaCanvas()
    cv.poly([(74, 354), (58, 164), (168, 242), (256, 108), (344, 242), (454, 164), (438, 354)], 255)
    cv.chamfer_rect(76, 374, 436, 424, 12, 255)
    cv.poly([(256, 218), (294, 276), (256, 326), (218, 276)], 0)
    return cv


# ===========================================================================
# BATTLEFIELD x COD MILITARY STENCIL ICONS (LOCKED HEADSHOT + COMBAT/ARMORY/HUD)
# ===========================================================================

def icon_kill_headshot() -> AlphaCanvas:
    """Locked official headshot icon (爆头 F · 弹道穿颅): AP round piercing tactical skull."""
    cv = AlphaCanvas()
    draw_tactical_skull(cv, cx=244.0, cy=274.0, scale=0.76, tilt_deg=-4.0, cut_teeth=True)
    # Clean diagonal ballistic breach path (-38 deg bottom-left -> top-right through cheek/temple)
    cv.line((54, 434), (442, 120), 38, value=0, cap="butt")
    # Entry tail wake & sonic chevron lower-left
    cv.line((42, 442), (178, 332), 20, value=255, cap="butt")
    cv.poly([(72, 366), (126, 374), (118, 428)], 255)
    # Heavy tungsten AP warhead punching clean out upper-right temple
    ang = math.radians(-38.0)
    ca, sa = math.cos(ang), math.sin(ang)

    def pt(lx: float, ly: float) -> Point:
        return (324.0 + lx * ca - ly * sa, 214.0 + lx * sa + ly * ca)

    cv.poly([pt(-24, -20), pt(102, -20), pt(184, 0), pt(102, 20), pt(-24, 20)], 255)
    # Exit impact shockwave bracket wings
    cv.line(pt(46, -50), pt(88, -32), 15, value=255, cap="butt")
    cv.line(pt(46, 50), pt(88, 32), 15, value=255, cap="butt")
    return cv


# --- B2. Advanced Kill Feed Tags (COD x Battlefield Kill Badges) ---

def icon_kf_firstblood() -> AlphaCanvas:
    """Winged angular combat diamond crest with Roman numeral 'I' stencil (First Blood)."""
    cv = AlphaCanvas()
    # Side medal wing fins
    fin_l = [(126, 212), (48, 212), (76, 256), (48, 300), (126, 300)]
    cv.poly(fin_l, 255)
    cv.poly(mirror_x(fin_l, 256.0), 255)
    # Central faceted shield diamond
    cv.circle(256, 256, 146, 0)
    shield = [(256, 44), (394, 184), (370, 344), (256, 468), (142, 344), (118, 184)]
    cv.poly(shield, 255)
    # Bold Roman numeral 'I' cutout
    cv.rect(232, 152, 280, 360, 0)
    cv.rect(192, 146, 320, 180, 0)
    cv.rect(192, 332, 320, 366, 0)
    return cv


def icon_kf_revenge() -> AlphaCanvas:
    """Kingslayer crown cleaved diagonally by tactical blade with impact sparks (Revenge / Shutdown)."""
    cv = AlphaCanvas()
    # Heavy 3-peak crown
    crown = [(94, 392), (74, 182), (168, 258), (256, 134), (344, 258), (438, 182), (418, 392)]
    cv.poly(crown, 255)
    # Cleave gap across diagonal
    cv.line((68, 444), (444, 68), 68, value=0, cap="butt")
    # Heavy down-left execution sabre
    cv.poly([(82, 430), (142, 338), (344, 136), (376, 168), (174, 370)], 255)
    cv.line((320, 96), (416, 192), 28, value=255, cap="butt")
    cv.line((382, 130), (440, 72), 28, value=255, cap="butt")
    cv.poly([(420, 64), (458, 54), (448, 92)], 255)
    # Flying bevel sparks at cleave edge
    cv.poly([(148, 304), (116, 284), (162, 282)], 255)
    cv.poly([(364, 208), (396, 228), (350, 230)], 255)
    return cv


def icon_kf_longshot() -> AlphaCanvas:
    """Battlefield Marksman high-arc trajectory into distant mil-dot reticle + rangefinder baseline."""
    cv = AlphaCanvas()
    # Distant upper-right sniper reticle target
    tx, ty = 398.0, 152.0
    cv.ring(tx, ty, 78, 52, value=255)
    cv.circle(tx, ty, 24, value=255)
    cv.line((tx - 104, ty), (tx - 50, ty), 20, value=255, cap="butt")
    cv.line((tx + 50, ty), (tx + 104, ty), 20, value=255, cap="butt")
    cv.line((tx, ty - 104), (tx, ty - 50), 20, value=255, cap="butt")
    cv.line((tx, ty + 50), (tx, ty + 104), 20, value=255, cap="butt")
    # Parabolic ballistic arc sweeping up from left muzzle notch
    arc_pts = quad_bezier((58, 342), (186, 108), (324, 146), 28)
    for i in range(0, len(arc_pts) - 1, 2):
        cv.line(arc_pts[i], arc_pts[min(i + 2, len(arc_pts) - 1)], 20, value=255, cap="butt")
    cv.poly([(44, 326), (92, 342), (44, 358)], 255)
    # Metric rangefinder baseline with stadia ticks
    cv.line((52, 424), (460, 424), 20, value=255, cap="butt")
    for rx in (52, 154, 256, 358, 460):
        tick_h = 34 if rx in (52, 256, 460) else 20
        cv.line((rx, 424 - tick_h), (rx, 424), 16, value=255, cap="butt")
    return cv


def icon_kf_noscope() -> AlphaCanvas:
    """Turreted sniper optic slashed diagonally with bullet pierce (No-Scope)."""
    cv = AlphaCanvas()
    cx, cy = 248.0, 268.0
    # Sniper scope tube with top elevation & side windage turrets
    cv.chamfer_rect(214, 52, 282, 106, 10, 255)
    cv.chamfer_rect(406, 234, 460, 302, 10, 255)
    cv.ring(cx, cy, 174, 134, value=255)
    # Fine mil-dot reticle ticks
    cv.line((cx - 140, cy), (cx - 46, cy), 22, value=255, cap="butt")
    cv.line((cx + 46, cy), (cx + 140, cy), 22, value=255, cap="butt")
    cv.line((cx, cy - 140), (cx, cy - 46), 22, value=255, cap="butt")
    cv.line((cx, cy + 46), (cx, cy + 140), 22, value=255, cap="butt")
    # Heavy diagonal slash breaking the scope
    cv.line((60, 444), (444, 60), 58, value=0, cap="butt")
    cv.line((74, 430), (430, 74), 30, value=255, cap="butt")
    return cv


def icon_kf_blindfire() -> AlphaCanvas:
    """COD blind/smoke kill: tactical eye lens behind louver smoke bands & slash."""
    cv = AlphaCanvas()
    top_curve = quad_bezier((58, 224), (256, 62), (454, 224), 28)
    bot_curve = list(reversed(quad_bezier((58, 224), (256, 386), (454, 224), 28)))
    cv.poly(top_curve + bot_curve, 255)
    cv.circle(256, 224, 68, value=0)
    cv.circle(256, 224, 30, value=255)
    # 3 tactical horizontal smoke plume louvers across bottom half
    for sy, x0, x1 in ((354, 84, 334), (402, 142, 434), (448, 98, 376)):
        cv.line((x0, sy), (x1, sy), 24, value=255, cap="round")
    # Crisp blind slash across optic
    cv.line((78, 404), (434, 72), 54, value=0, cap="butt")
    cv.line((92, 390), (420, 86), 28, value=255, cap="butt")
    return cv


def icon_kf_multikill() -> AlphaCanvas:
    """COD Multi-Kill: Triple overlapping tactical skulls over dual chevron crest."""
    cv = AlphaCanvas()
    # Two flanking angled background skulls
    draw_tactical_skull(cv, cx=132.0, cy=196.0, scale=0.43, tilt_deg=-12.0, cut_teeth=False)
    draw_tactical_skull(cv, cx=380.0, cy=196.0, scale=0.43, tilt_deg=12.0, cut_teeth=False)
    # Clearance halo & foreground hero skull
    cv.circle(256, 214, 98, value=0)
    draw_tactical_skull(cv, cx=256.0, cy=218.0, scale=0.58, cut_teeth=True)
    # Dual tactical honor chevrons below
    cv.polyline([(98, 354), (256, 422), (414, 354)], 28, closed=False, value=255, cap="butt")
    cv.polyline([(152, 412), (256, 460), (360, 412)], 22, closed=False, value=255, cap="butt")
    return cv


def icon_kf_collateral() -> AlphaCanvas:
    """COD Collateral: Twin staggered skulls pierced by angled tungsten AP round."""
    cv = AlphaCanvas()
    # Back-left skull and front-right skull staggered cleanly along -24 deg flight axis
    draw_tactical_skull(cv, cx=168.0, cy=296.0, scale=0.52, cut_teeth=True)
    cv.circle(324.0, 224.0, 86.0, value=0)
    draw_tactical_skull(cv, cx=324.0, cy=224.0, scale=0.52, cut_teeth=True)
    # Angled supersonic piercing corridor passing cleanly along lower cheek/temple line
    p_start = (42.0, 384.0)
    p_end = (468.0, 192.0)
    cv.line(p_start, p_end, 36, value=0, cap="butt")
    # Bullet wake streak lower-left + between skulls + pointed AP tip emerging top-right
    ang = math.atan2(p_end[1] - p_start[1], p_end[0] - p_start[0])
    ca, sa = math.cos(ang), math.sin(ang)

    def rpt(s: float, n: float) -> Point:
        # Progress along corridor from p_start
        return (42.0 + s * ca - n * sa, 384.0 + s * sa + n * ca)

    cv.line(rpt(0.0, 0.0), rpt(72.0, 0.0), 20, value=255, cap="butt")
    cv.line(rpt(194.0, 0.0), rpt(244.0, 0.0), 18, value=255, cap="butt")
    cv.poly([rpt(348.0, -18.0), rpt(408.0, -18.0), rpt(470.0, 0.0), rpt(408.0, 18.0), rpt(348.0, 18.0)], 255)
    # Exit impact flash lines
    cv.line(rpt(384.0, -40.0), rpt(424.0, -24.0), 13, value=255, cap="butt")
    cv.line(rpt(384.0, 40.0), rpt(424.0, 24.0), 13, value=255, cap="butt")
    return cv


# --- C2. Weapon Categories (8 Blueprint Silhouettes with Military Cutouts) ---

def icon_weapon_rifle() -> AlphaCanvas:
    """HK416 / M4 tactical carbine silhouette with skeleton stock, vents & ribbed STANAG."""
    cv = AlphaCanvas()
    # Skeleton collapsible buttstock with angular cutout window
    cv.poly([(36, 198), (120, 198), (120, 244), (58, 298), (36, 298)], 255)
    cv.poly([(54, 214), (102, 214), (102, 236), (54, 274)], 0)
    # Receiver + buffer bridge + top picatinny holo sight
    cv.rect(118, 206, 274, 254, 255)
    cv.chamfer_rect(164, 174, 238, 206, 7, 255)
    cv.rect(182, 184, 220, 200, 0)
    # Angled pistol grip & open trigger guard
    cv.poly([(136, 250), (172, 250), (144, 344), (110, 344)], 255)
    cv.poly([(168, 252), (212, 252), (206, 286), (168, 286)], 255)
    cv.rect(176, 258, 198, 276, 0)
    # Curved ribbed STANAG mag with spine vents
    cv.poly([(218, 252), (254, 252), (278, 354), (240, 362)], 255)
    cv.line((236, 272), (252, 340), 7, value=0, cap="butt")
    # Floating M-LOK handguard with cooling slots + folding front sight
    cv.rect(274, 204, 404, 246, 255)
    for vx in (296, 324, 352, 380):
        cv.rect(vx, 218, vx + 16, 232, 0)
    cv.poly([(378, 178), (398, 178), (398, 206), (368, 206)], 255)
    # Heavy barrel & prong flash hider
    cv.rect(404, 216, 456, 230, 255)
    cv.rect(452, 210, 478, 236, 255)
    cv.line((466, 223), (480, 223), 7, value=0, cap="butt")
    return cv


def icon_weapon_smg() -> AlphaCanvas:
    """Compact tactical SMG silhouette with wire stock cutout, vents & suppressed muzzle."""
    cv = AlphaCanvas()
    # Wire folding stock with crisp open hollow center
    cv.poly([(38, 198), (124, 198), (124, 220), (60, 220), (60, 278), (38, 278)], 255)
    cv.line((50, 268), (124, 246), 12, value=255, cap="butt")
    # Compact upper/lower receiver + reflex sight + cooling vents
    cv.chamfer_rect(122, 194, 326, 256, 10, 255)
    cv.chamfer_rect(174, 166, 224, 196, 6, 255)
    for vx in (254, 276, 298):
        cv.line((vx, 208), (vx, 234), 8, value=0, cap="butt")
    # Grip + trigger cutout + canted stick magazine
    cv.poly([(138, 254), (174, 254), (146, 344), (112, 344)], 255)
    cv.poly([(170, 254), (212, 254), (206, 286), (170, 286)], 255)
    cv.rect(178, 258, 198, 276, 0)
    cv.poly([(228, 254), (260, 254), (288, 372), (256, 378)], 255)
    # Stub foregrip + suppressed barrel with baffle notch
    cv.poly([(284, 254), (314, 254), (312, 304), (286, 304)], 255)
    cv.chamfer_rect(326, 204, 474, 244, 7, 255)
    cv.line((446, 202), (446, 246), 7, value=0, cap="butt")
    return cv


def icon_weapon_lmg() -> AlphaCanvas:
    """Squad Automatic Support LMG silhouette with box mag, carry handle & perforated shroud."""
    cv = AlphaCanvas()
    # Heavy support buttstock with shoulder hook
    cv.poly([(36, 212), (124, 204), (130, 254), (72, 288), (36, 306)], 255)
    # Long heavy receiver + open elevated carry handle arch
    cv.rect(126, 200, 300, 254, 255)
    cv.poly([(180, 160), (268, 160), (278, 202), (254, 202), (248, 178), (200, 178), (194, 202), (170, 202)], 255)
    # Grip + open trigger guard
    cv.poly([(136, 252), (170, 252), (148, 336), (116, 336)], 255)
    # Bulky 100rd under-receiver belt box magazine + belt link cutout
    cv.chamfer_rect(198, 254, 288, 344, 10, 255)
    cv.rect(214, 268, 272, 284, 0)
    # Perforated heavy handguard shroud (4 vents) + folded bipod + muzzle brake
    cv.rect(300, 198, 412, 248, 255)
    for vx in (314, 338, 362, 386):
        cv.circle(vx + 6, 223, 7, 0)
    cv.line((396, 244), (336, 284), 13, value=255, cap="butt")
    cv.rect(412, 212, 464, 228, 255)
    cv.chamfer_rect(454, 206, 480, 234, 4, 255)
    return cv


def icon_weapon_sniper() -> AlphaCanvas:
    """Precision long-range sniper rifle with thumbhole stock, bridged scope & bipod."""
    cv = AlphaCanvas()
    # Precision thumbhole stock with adjustable cheek riser gap
    cv.poly([(34, 222), (154, 222), (170, 276), (92, 308), (34, 314)], 255)
    cv.chamfer_rect(66, 242, 126, 278, 9, 0)
    cv.rect(58, 214, 114, 226, 255)
    # Receiver + short sniper mag + trigger guard
    cv.rect(152, 222, 314, 266, 255)
    cv.poly([(196, 266), (246, 266), (240, 306), (196, 306)], 255)
    cv.poly([(154, 266), (186, 266), (182, 294), (154, 294)], 255)
    cv.rect(162, 270, 176, 286, 0)
    # High-mounted sniper scope with bridged mounts + turret + sunshade
    cv.rect(176, 198, 194, 224, 255)
    cv.rect(248, 198, 266, 224, 255)
    cv.poly([(150, 170), (288, 170), (324, 158), (324, 204), (288, 194), (150, 194)], 255)
    cv.rect(208, 154, 230, 172, 255)
    # Free-float barrel + angled bipod legs + twin-chamber muzzle brake
    cv.rect(314, 230, 452, 246, 255)
    cv.line((304, 264), (346, 324), 14, value=255, cap="butt")
    cv.line((304, 264), (274, 324), 14, value=255, cap="butt")
    cv.chamfer_rect(444, 222, 482, 254, 5, 255)
    cv.rect(458, 226, 468, 250, 0)
    return cv


def icon_weapon_shotgun() -> AlphaCanvas:
    """Combat pump shotgun with separated barrel/mag tube, side shell saddle & pump grip."""
    cv = AlphaCanvas()
    # Combat slope buttstock
    cv.poly([(36, 232), (146, 210), (154, 258), (58, 314), (36, 314)], 255)
    # Receiver with 3 side shell holder notches
    cv.chamfer_rect(144, 204, 268, 266, 8, 255)
    for sx in (170, 196, 222):
        cv.rect(sx, 218, sx + 12, 248, 0)
    # Spaced twin tubes: heavy barrel + lower tubular magazine
    cv.rect(268, 204, 476, 222, 255)
    cv.rect(268, 238, 424, 256, 255)
    # Deeply ribbed pump forend
    cv.chamfer_rect(286, 234, 388, 274, 8, 255)
    for rx in (306, 330, 354):
        cv.line((rx, 244), (rx, 274), 8, value=0, cap="butt")
    cv.rect(456, 194, 472, 206, 255)
    return cv


def icon_weapon_pistol() -> AlphaCanvas:
    """Tactical semi-auto sidearm with RMR optic cut, rail, serrations & baseplate."""
    cv = AlphaCanvas()
    # Slide + mini RMR red dot + tritium front sight
    cv.chamfer_rect(88, 146, 424, 218, 9, 255)
    cv.rect(104, 130, 132, 148, 255)
    cv.chamfer_rect(164, 124, 212, 148, 6, 255)
    cv.rect(392, 132, 412, 148, 255)
    for sx in (118, 138, 158):
        cv.line((sx, 160), (sx - 8, 206), 9, value=0, cap="butt")
    # Frame + picatinny rail dust cover
    cv.rect(110, 220, 408, 254, 255)
    for rx in (340, 368):
        cv.rect(rx, 244, rx + 14, 258, 0)
    # Contoured grip + flared extended basepad
    cv.poly([(114, 250), (218, 250), (186, 404), (82, 404)], 255)
    cv.chamfer_rect(76, 384, 192, 414, 6, 255)
    # Clean large trigger guard window + curved trigger
    cv.poly([(204, 250), (298, 250), (290, 308), (196, 308)], 255)
    cv.rect(214, 258, 276, 294, 0)
    cv.line((248, 256), (236, 286), 12, value=255, cap="butt")
    return cv


def icon_weapon_melee() -> AlphaCanvas:
    """COD/BF combat Bowie bayonet with sawback teeth, fuller cutout & dual guard."""
    cv = AlphaCanvas()
    # Diagonal clip-point combat blade pointing top-right
    blade = [(158, 302), (358, 102), (464, 52), (434, 150), (206, 350)]
    cv.poly(blade, 255)
    # Spine sawtooth cutouts along upper edge
    for t in (0.28, 0.42, 0.56):
        sx = 158 + (358 - 158) * t
        sy = 302 + (102 - 302) * t
        cv.poly([(sx - 10, sy - 6), (sx + 10, sy - 16), (sx + 6, sy + 12)], 0)
    # Crisp blood fuller cutout down blade center
    cv.line((224, 284), (366, 142), 18, value=0, cap="round")
    # Double crossguard with muzzle ring hole
    cv.line((138, 272), (238, 372), 34, value=255, cap="butt")
    cv.circle(136, 270, 22, 255)
    cv.circle(136, 270, 9, 0)
    # Segmented ribbed handle & skull-crusher pommel
    cv.line((170, 340), (96, 414), 44, value=255, cap="butt")
    for gt in (0.3, 0.65):
        gx = 170 + (96 - 170) * gt
        gy = 340 + (414 - 340) * gt
        cv.line((gx - 18, gy - 18), (gx + 18, gy + 18), 9, value=0, cap="butt")
    cv.poly([(114, 432), (56, 456), (80, 398)], 255)
    return cv


def icon_weapon_tactical_grenade() -> AlphaCanvas:
    """Tilted M67 tactical fragmentation grenade with diamond waffle grooves."""
    cv = AlphaCanvas()
    ang = math.radians(-14.0)
    ca, sa = math.cos(ang), math.sin(ang)

    def rpt(x: float, y: float) -> Point:
        dx, dy = x - 256.0, y - 270.0
        return (256.0 + dx * ca - dy * sa, 270.0 + dx * sa + dy * ca)

    def rpoly(pts: Sequence[Point], val: int = 255) -> None:
        cv.poly([rpt(x, y) for (x, y) in pts], val)

    # Fuse assembly & pull ring + curved spoon
    rpoly([(216, 100), (296, 100), (296, 162), (216, 162)], 255)
    rpoly([(292, 108), (376, 134), (402, 260), (374, 268), (348, 160), (292, 140)], 255)
    ring_c = rpt(158, 136)
    cv.ring(ring_c[0], ring_c[1], 46, 25, value=255)
    # Faceted M67 body
    rpoly([(178, 162), (334, 162), (378, 218), (378, 386), (324, 444), (188, 444), (134, 386), (134, 218)], 255)
    # Angled diamond waffle matrix cutouts
    for k in range(-2, 3):
        cv.line(rpt(130, 300 + k * 58 - 70), rpt(382, 300 + k * 58 + 70), 13, value=0, cap="butt")
        cv.line(rpt(130, 300 + k * 58 + 70), rpt(382, 300 + k * 58 - 70), 13, value=0, cap="butt")
    return cv


# --- D2. Gunsmith Stat Icons (11 Stats Matching Technical Design & TaCZ SDK) ---

def icon_stat_damage() -> AlphaCanvas:
    """Heavy AP round shattering target cross impact (Single Shot Damage)."""
    cv = AlphaCanvas()
    # Center-left to upper-right high-damage round
    cv.poly([(72, 370), (242, 200), (336, 158), (294, 252), (124, 422)], 255)
    cv.line((116, 326), (168, 378), 16, value=0, cap="butt")
    # Explosive impact shatter star upper-right at bullet strike point (352, 152)
    ix, iy = 358.0, 152.0
    cv.circle(ix, iy, 50, value=0)
    for deg, d_end, w in ((-64, 118, 28), (-18, 126, 26), (26, 118, 24), (-118, 108, 22)):
        a = math.radians(deg)
        cv.line((ix + math.cos(a) * 24, iy + math.sin(a) * 24), (ix + math.cos(a) * d_end, iy + math.sin(a) * d_end), w, value=255, cap="butt")
    cv.circle(ix, iy, 22, value=255)
    return cv


def icon_stat_rpm() -> AlphaCanvas:
    """Stacked rapid-fire diagonal rounds & ejection chevron (Rate of Fire / RPM)."""
    cv = AlphaCanvas()
    for bx, by in ((110, 148), (192, 256), (274, 364)):
        cv.line((44, by), (bx + 26, by), 22, value=255, cap="butt")
        cv.poly([(bx + 42, by - 30), (bx + 148, by - 30), (bx + 196, by), (bx + 148, by + 30), (bx + 42, by + 30)], 255)
    # Upper-right speed increment double chevron
    cv.polyline([(366, 124), (404, 86), (442, 124)], 22, closed=False, value=255, cap="butt")
    cv.polyline([(366, 168), (404, 130), (442, 168)], 22, closed=False, value=255, cap="butt")
    return cv


def icon_stat_armor_pierce() -> AlphaCanvas:
    """SAPI beveled ceramic armor plate breached by tungsten AP projectile (Armor Pierce)."""
    cv = AlphaCanvas()
    # Authentic beveled SAPI chest armor plate
    sapi = [(222, 84), (242, 104), (298, 104), (318, 84), (382, 146), (382, 424), (158, 424), (158, 146)]
    cv.poly(sapi, 255)
    # Lateral breach gap splitting armor plate
    cv.line((36, 248), (484, 248), 68, value=0, cap="butt")
    # Heavy tungsten core dart punching through plate
    cv.line((42, 248), (344, 248), 34, value=255, cap="butt")
    cv.poly([(324, 214), (414, 214), (476, 248), (414, 282), (324, 282)], 255)
    cv.poly([(390, 190), (452, 148), (416, 204)], 255)
    cv.poly([(390, 306), (452, 348), (416, 292)], 255)
    return cv


def icon_stat_headshot_mult() -> AlphaCanvas:
    """Angular skull locked by precision multiplier optic ring (Headshot Multiplier)."""
    cv = AlphaCanvas()
    draw_tactical_skull(cv, cx=218.0, cy=286.0, scale=0.68, cut_teeth=True)
    # Precision optic reticle locked onto upper-right crown/temple
    tx, ty = 342.0, 156.0
    cv.circle(tx, ty, 118, value=0)
    cv.ring(tx, ty, 104, 76, value=255)
    cv.circle(tx, ty, 24, value=255)
    cv.line((tx - 130, ty), (tx - 64, ty), 22, value=255, cap="butt")
    cv.line((tx + 64, ty), (tx + 130, ty), 22, value=255, cap="butt")
    cv.line((tx, ty - 130), (tx, ty - 64), 22, value=255, cap="butt")
    cv.line((tx, ty + 64), (tx, ty + 130), 22, value=255, cap="butt")
    return cv


def icon_stat_range() -> AlphaCanvas:
    """Parabolic long-range ballistic arc into distant mil-dot diamond target (Effective Range)."""
    cv = AlphaCanvas()
    # Left origin muzzle tick
    cv.line((54, 302), (54, 366), 24, value=255, cap="butt")
    # Dashed parabolic ballistic drop trajectory curve
    pts = quad_bezier((64, 326), (222, 114), (356, 212), 26)
    for i in range(0, len(pts) - 1, 2):
        cv.line(pts[i], pts[min(i + 2, len(pts) - 1)], 20, value=255, cap="butt")
    # Distant mil-dot diamond target on right
    tx, ty = 398.0, 224.0
    cv.poly([(tx, ty - 84), (tx + 84, ty), (tx, ty + 84), (tx - 84, ty)], 255)
    cv.poly([(tx, ty - 54), (tx + 54, ty), (tx, ty + 54), (tx - 54, ty)], 0)
    cv.circle(tx, ty, 22, value=255)
    # Bottom range span indicator line
    cv.line((54, 412), (434, 412), 24, value=255, cap="butt")
    cv.poly([(404, 376), (468, 412), (404, 448)], 255)
    return cv


def icon_stat_muzzle_velocity() -> AlphaCanvas:
    """Needle projectile breaching dual supersonic Mach shockwave cones (Muzzle Velocity)."""
    cv = AlphaCanvas()
    # Two supersonic Mach shockwave cones (apex pointing forward right)
    cv.polyline([(84, 96), (242, 256), (84, 416)], 30, closed=False, value=255, cap="butt")
    cv.polyline([(196, 134), (324, 256), (196, 378)], 28, closed=False, value=255, cap="butt")
    # Clearance strip around bullet nose
    cv.line((42, 256), (476, 256), 54, value=0, cap="butt")
    # High-velocity spitzer rifle bullet surging forward
    cv.line((46, 256), (228, 256), 24, value=255, cap="butt")
    cv.poly([(246, 226), (366, 226), (474, 256), (366, 286), (246, 286)], 255)
    return cv


def icon_stat_ads_speed() -> AlphaCanvas:
    """COD 4-corner L-optic brackets closing rapidly onto center red dot (ADS Speed)."""
    cv = AlphaCanvas()
    # Outer chamfered corner optic brackets
    m, arm, w = 64.0, 96.0, 28.0
    for sx, sy in ((m, m), (512 - m, m), (m, 512 - m), (512 - m, 512 - m)):
        dx = 1.0 if sx < 256 else -1.0
        dy = 1.0 if sy < 256 else -1.0
        cv.line((sx, sy), (sx + dx * arm, sy), w, value=255, cap="square")
        cv.line((sx, sy), (sx, sy + dy * arm), w, value=255, cap="square")
    # Center aiming point + 4 sharp inward speed chevrons
    cv.circle(256, 256, 32, value=255)
    for sx, sy in ((-1, -1), (1, -1), (-1, 1), (1, 1)):
        p_tip = (256 + sx * 68, 256 + sy * 68)
        cv.polyline(
            [(256 + sx * 126, 256 + sy * 80), p_tip, (256 + sx * 80, 256 + sy * 126)],
            24,
            closed=False,
            value=255,
            cap="butt",
        )
    return cv


def icon_stat_recoil() -> AlphaCanvas:
    """Precision crosshair clamped tightly by top & bottom recoil stabilizer wedges (Control)."""
    cv = AlphaCanvas()
    # Center stabilized crosshair reticle
    cv.circle(256, 256, 30, value=255)
    cv.line((58, 256), (178, 256), 28, value=255, cap="butt")
    cv.line((334, 256), (454, 256), 28, value=255, cap="butt")
    cv.line((256, 206), (256, 306), 24, value=255, cap="butt")
    # Heavy opposing vertical clamp wedges (top pushing down, bottom pushing up)
    cv.poly([(148, 72), (364, 72), (364, 112), (256, 188), (148, 112)], 255)
    cv.poly([(148, 440), (364, 440), (364, 400), (256, 324), (148, 400)], 255)
    return cv


def icon_stat_mobility() -> AlphaCanvas:
    """COD Lightweight swept tactical wing + twin forward sprint chevrons (Mobility)."""
    cv = AlphaCanvas()
    # Three diagonal swept tactical flight feathers on upper/mid left
    for dy, x_tail, x_tip in ((-96, 48, 254), (-22, 68, 282), (52, 92, 290)):
        cy = 238.0 + dy
        cv.poly([(x_tail, cy - 38), (x_tip, cy + 16), (x_tip - 24, cy + 44), (x_tail + 18, cy - 4)], 255)
    # Dark clearance buffer + heavy twin forward sprint chevrons (>>)
    cv.poly([(240, 126), (344, 126), (464, 256), (344, 386), (240, 386), (358, 256)], 0)
    cv.poly([(264, 134), (356, 134), (466, 256), (356, 378), (264, 378), (374, 256)], 255)
    cv.poly([(164, 174), (242, 174), (324, 256), (242, 338), (164, 338), (246, 256)], 255)
    return cv


def icon_stat_silence() -> AlphaCanvas:
    """Tactical suppressor with slashed acoustic soundwave rings (Sound Suppression)."""
    cv = AlphaCanvas()
    # Left cylindrical rifle suppressor silhouette + baffles + barrel thread neck
    cv.rect(42, 238, 92, 274, 255)
    cv.chamfer_rect(88, 208, 274, 304, 12, 255)
    for bx in (130, 174, 218):
        cv.line((bx, 224), (bx, 288), 10, value=0, cap="butt")
    # Soundwave emission arcs on right
    cv.thick_arc(286.0, 256.0, 68.0, 22.0, -48.0, 48.0, value=255, steps=20)
    cv.thick_arc(286.0, 256.0, 128.0, 24.0, -52.0, 52.0, value=255, steps=24)
    # Bold diagonal mute slash across acoustic waves
    cv.line((254, 412), (456, 100), 54, value=0, cap="butt")
    cv.line((268, 396), (442, 116), 28, value=255, cap="butt")
    return cv


def icon_stat_ammo_cap() -> AlphaCanvas:
    """Curved 30rd STANAG tactical magazine with round-counter cutaway window (Ammo Capacity)."""
    cv = AlphaCanvas()
    # Angled curved magazine body + feed lips + ranger floorplate pull-loop
    mag = [
        (170, 56), (318, 56), (336, 218), (378, 386),
        (232, 434), (178, 232),
    ]
    cv.poly(mag, 255)
    # Ranger pull-loop floorplate at bottom
    cv.poly([(222, 422), (386, 370), (398, 412), (308, 464), (242, 462)], 255)
    cv.poly([(272, 418), (344, 396), (318, 436), (282, 436)], 0)
    # Clear round-viewer window cutout inside mag
    win = [(212, 134), (296, 134), (334, 326), (250, 348)]
    cv.poly(win, 0)
    # 3 visible stacked rifle rounds inside viewer window
    for cx, cy in ((256, 178), (268, 232), (280, 286)):
        cv.poly([(cx - 24, cy - 12), (cx + 22, cy - 18), (cx + 38, cy - 4), (cx + 22, cy + 12), (cx - 24, cy + 16)], 255)
    return cv


# --- E2. HUD / Lobby / Economy / Supply Center (COD x BF Military Icons) ---

def icon_hud_spawn_shield() -> AlphaCanvas:
    """Dual-layer composite ballistic armor shield (Spawn Protection)."""
    cv = AlphaCanvas()
    outer = [(256, 52), (432, 128), (412, 304), (256, 460), (100, 304), (80, 128)]
    cv.poly(outer, 255)
    # Recessed composite armor gap ring
    mid_ring = [(256, 86), (398, 148), (382, 294), (256, 424), (130, 294), (114, 148)]
    cv.poly(mid_ring, 0)
    inner = [(256, 112), (374, 162), (360, 284), (256, 394), (152, 284), (138, 162)]
    cv.poly(inner, 255)
    # Double hardpoint armor chevron cutout inside core
    cv.polyline([(182, 214), (256, 278), (330, 214)], 22, closed=False, value=0, cap="butt")
    cv.polyline([(198, 272), (256, 324), (314, 272)], 20, closed=False, value=0, cap="butt")
    return cv


def icon_hud_heal_regen() -> AlphaCanvas:
    """COD Stim / BF Medic Cross framed by tactical corners + ECG heartbeat spike."""
    cv = AlphaCanvas()
    # 4 corner tactical recovery brackets
    for d0, d1 in ((20.0, 70.0), (110.0, 160.0), (200.0, 250.0), (290.0, 340.0)):
        cv.thick_arc(256.0, 256.0, 198.0, 22.0, d0, d1, value=255, steps=16)
    # Chamfered military medic cross
    cv.chamfer_rect(200, 86, 312, 426, 16, 255)
    cv.chamfer_rect(86, 200, 426, 312, 16, 255)
    # Symmetrical sharp ECG pulse slicing horizontally through cross
    ecg = [(82, 256), (178, 256), (204, 194), (242, 336), (282, 174), (312, 284), (336, 256), (430, 256)]
    cv.polyline(ecg, 20, closed=False, value=0, cap="round")
    return cv


def icon_hud_bomb_plant() -> AlphaCanvas:
    """COD S&D / BF Rush C4 demolition pack with detonator antenna & countdown display."""
    cv = AlphaCanvas()
    # Detonator antenna + signal spark arcs at upper right
    cv.rect(322, 62, 348, 160, 255)
    cv.thick_arc(335.0, 78.0, 42.0, 14.0, -55.0, 15.0, value=255, steps=12)
    cv.thick_arc(335.0, 78.0, 42.0, 14.0, 165.0, 235.0, value=255, steps=12)
    # Main chamfered C4 explosive brick
    cv.chamfer_rect(108, 152, 404, 444, 22, 255)
    # Two vertical strapping/cabling grooves
    cv.rect(144, 148, 164, 448, 0)
    cv.rect(348, 148, 368, 448, 0)
    # Recessed LED countdown display module & keypad slots
    cv.chamfer_rect(182, 186, 330, 268, 10, 0)
    cv.rect(200, 212, 256, 242, 255)
    cv.circle(298, 227, 16, 255)
    # Keypad grid dots
    for kx in (198, 244, 290):
        for ky in (300, 348):
            cv.rect(kx, ky, kx + 26, ky + 28, 0)
    return cv


def icon_hud_capture_flag() -> AlphaCanvas:
    """Battlefield Conquest swallowtail combat pennant planted in capture sector ring."""
    cv = AlphaCanvas()
    # 3D perspective concentric sector capture pad
    cv.ellipse(92, 362, 420, 456, 255)
    cv.ellipse(134, 380, 378, 438, 0)
    # Heavy tapered flagpole
    cv.line((152, 66), (152, 412), 28, value=255, cap="butt")
    cv.circle(152, 64, 18, 255)
    # Swallowtail tactical conquest pennant with interior diamond cutout
    cv.poly([(168, 78), (446, 126), (368, 178), (446, 230), (168, 258)], 255)
    cv.poly([(256, 134), (304, 172), (256, 210), (208, 172)], 0)
    return cv


def icon_hud_ammo_supply() -> AlphaCanvas:
    """Battlefield military steel ammo crate with carry handle & 3 cartridge cutouts."""
    cv = AlphaCanvas()
    # Top carry handle arch
    cv.poly([(164, 72), (348, 72), (366, 128), (336, 128), (324, 100), (188, 100), (176, 128), (146, 128)], 255)
    # Heavy chamfered ammo box body & lid clasp seam
    cv.chamfer_rect(76, 126, 436, 434, 24, 255)
    cv.line((72, 198), (440, 198), 16, value=0, cap="butt")
    cv.rect(230, 176, 282, 224, 255)
    cv.rect(244, 190, 268, 212, 0)
    # Side grab recess notches
    cv.rect(72, 252, 98, 336, 0)
    cv.rect(414, 252, 440, 336, 0)
    # 3 bold upright cartridge stencil cutouts on front face
    for cx in (180, 256, 332):
        cv.poly([(cx, 244), (cx + 22, 294), (cx + 22, 392), (cx - 22, 392), (cx - 22, 294)], 0)
    return cv


def icon_hud_preset_kit() -> AlphaCanvas:
    """JPC tactical plate carrier vest with buckled straps, MOLLE & triple mag pouches."""
    cv = AlphaCanvas()
    # Shoulder straps & armor carrier body
    vest = [
        (132, 66), (194, 66), (212, 138), (300, 138), (318, 66), (380, 66),
        (398, 178), (428, 216), (428, 440), (84, 440), (84, 216), (114, 178),
    ]
    cv.poly(vest, 255)
    # Shoulder strap quick-release buckle notches
    cv.rect(130, 106, 200, 122, 0)
    cv.rect(312, 106, 382, 122, 0)
    # Upper laser-cut MOLLE admin slots
    for my in (178, 214):
        cv.rect(170, my, 342, my + 18, 0)
    # Triple independent magazine pouches with bungee pull-loops
    for px in (128, 220, 312):
        cv.chamfer_rect(px, 266, px + 72, 404, 8, 0)
        cv.rect(px + 10, 276, px + 62, 394, 255)
        cv.rect(px + 22, 286, px + 50, 304, 0)
    return cv


def icon_hud_boost_card() -> AlphaCanvas:
    """COD Double-XP hexagonal dogtag token with upward blitz chevrons & bolt."""
    cv = AlphaCanvas()
    # Heavy octagonal/hexagonal military chip token
    token = [(146, 56), (366, 56), (446, 136), (446, 376), (366, 456), (146, 456), (66, 376), (66, 136)]
    cv.poly(token, 255)
    # Recessed inner hex border groove
    inner_border = [(164, 90), (348, 90), (414, 156), (414, 356), (348, 422), (164, 422), (98, 356), (98, 156)]
    cv.poly(inner_border, 0)
    inner_core = [(178, 110), (334, 110), (394, 170), (394, 342), (334, 402), (178, 402), (118, 342), (118, 170)]
    cv.poly(inner_core, 255)
    # Upward double blitz chevron cutout (>>)
    cv.polyline([(176, 240), (256, 158), (336, 240)], 32, closed=False, value=0, cap="butt")
    cv.polyline([(176, 342), (256, 260), (336, 342)], 32, closed=False, value=0, cap="butt")
    return cv


def icon_hud_killstreak() -> AlphaCanvas:
    """COD Killstreak tactical combat flame & faceted diamond star crest."""
    cv = AlphaCanvas()
    # Outer aggressive swept military flames (3 sharp flame tongues)
    flame = [
        (256, 44), (324, 156), (382, 114), (418, 224), (392, 354),
        (256, 458), (120, 354), (94, 224), (130, 114), (188, 156),
    ]
    cv.poly(flame, 255)
    # Inner flame cutout & crisp 4-point combat streak star
    cv.poly([(256, 134), (350, 252), (324, 366), (256, 420), (188, 366), (162, 252)], 0)
    pts: list[Point] = []
    for i in range(8):
        a = math.radians(i * 45.0 - 90.0)
        r = 96.0 if i % 2 == 0 else 36.0
        pts.append((256.0 + math.cos(a) * r, 286.0 + math.sin(a) * r))
    cv.poly(pts, 255)
    return cv


def icon_hud_spectate() -> AlphaCanvas:
    """COD Recon Camera optical sensor with 4 viewfinder frame brackets."""
    cv = AlphaCanvas()
    # Outer tactical viewfinder corner brackets [ ]
    m, arm, w = 52.0, 84.0, 26.0
    for sx, sy in ((m, m + 36), (512 - m, m + 36), (m, 512 - m - 36), (512 - m, 512 - m - 36)):
        dx = 1.0 if sx < 256 else -1.0
        dy = 1.0 if sy < 256 else -1.0
        cv.line((sx, sy), (sx + dx * arm, sy), w, value=255, cap="square")
        cv.line((sx, sy), (sx, sy + dy * arm), w, value=255, cap="square")
    # Faceted hexagonal recon optic lens
    hex_eye = [(78, 256), (170, 154), (342, 154), (434, 256), (342, 358), (170, 358)]
    cv.poly(hex_eye, 255)
    cv.circle(256, 256, 76, value=0)
    cv.ring(256, 256, 56, 30, value=255)
    cv.circle(256, 256, 18, value=255)
    return cv


def icon_hud_leaderboard() -> AlphaCanvas:
    """Battlefield/COD honor ranking podium framed by laurel chevrons & top star."""
    cv = AlphaCanvas()
    # Left & right military laurel chevron wings
    wing_l = [(54, 240), (114, 286), (114, 336), (54, 290)]
    wing_l2 = [(54, 326), (132, 386), (132, 434), (54, 374)]
    for wpoly in (wing_l, wing_l2):
        cv.poly(wpoly, 255)
        cv.poly(mirror_x(wpoly, 256.0), 255)
    # 3 stepped chamfered rank columns (#1 center, #2 left, #3 right)
    cv.chamfer_rect(210, 184, 302, 434, 10, 255)
    cv.chamfer_rect(128, 266, 198, 434, 8, 255)
    cv.chamfer_rect(314, 308, 384, 434, 8, 255)
    # Top 5-point honor crest star
    pts: list[Point] = []
    for i in range(10):
        a = math.radians(i * 36.0 - 90.0)
        r = 58.0 if i % 2 == 0 else 25.0
        pts.append((256.0 + math.cos(a) * r, 108.0 + math.sin(a) * r))
    cv.poly(pts, 255)
    return cv


# --- F2. Team Crests & Scoreboard Combat Status ---

def icon_team_red_crest() -> AlphaCanvas:
    """Kortac/Strike Crimson aggressive winged-fang faction crest (Red Team)."""
    cv = AlphaCanvas()
    # Twin sharp angular Crimson wing blades + apex spire
    wing_l = [(256, 454), (58, 212), (82, 84), (218, 178), (256, 62)]
    cv.poly(wing_l, 255)
    cv.poly(mirror_x(wing_l, 256.0), 255)
    # Negative-space angular fang V-cleft separating wings & spearhead core
    cv.polyline([(132, 176), (256, 334), (380, 176)], 30, closed=False, value=0, cap="butt")
    cv.poly([(256, 152), (296, 232), (256, 308), (216, 232)], 0)
    return cv


def icon_team_blue_crest() -> AlphaCanvas:
    """SpecGru/Vanguard octagonal armored bastion shield crest (Blue Team)."""
    cv = AlphaCanvas()
    shield = [(256, 54), (442, 148), (408, 344), (256, 458), (104, 344), (70, 148)]
    cv.poly(shield, 255)
    # Double upward bastion defender chevron cutouts + core diamond
    cv.polyline([(134, 214), (256, 128), (378, 214)], 34, closed=False, value=0, cap="butt")
    cv.polyline([(152, 294), (256, 220), (360, 294)], 32, closed=False, value=0, cap="butt")
    cv.poly([(256, 286), (304, 326), (256, 392), (208, 326)], 0)
    return cv


def icon_status_alive() -> AlphaCanvas:
    """Front-facing armored FPS tactical operator bust + flared helmet & visor (Combat Ready / Alive)."""
    cv = AlphaCanvas()
    # High-cut ballistic helmet with flared brow rim + tight comms earpro + faceted mask jaw
    head = arc_points(256.0, 144.0, 84.0, 192.0, 348.0, 30) + [
        (352, 132), (368, 150), (368, 168),
        (354, 174), (354, 202), (334, 208),
        (324, 212), (310, 236), (278, 256), (234, 256), (202, 236), (188, 212),
        (178, 208), (158, 202), (158, 174),
        (144, 168), (144, 150), (160, 132),
    ]
    cv.poly(head, 255)
    # Angular tactical ballistic visor / goggles cutout beneath brow ridge
    cv.poly(
        [
            (172, 148), (256, 160), (340, 148),
            (326, 188), (286, 198), (266, 192), (256, 174),
            (246, 192), (226, 198), (186, 188),
        ],
        0,
    )
    # Neck gap (y=256..288) above armored V-collar & chamfered plate-carrier shoulders
    cv.poly(
        [
            (178, 288), (212, 288), (256, 336), (300, 288), (334, 288),
            (396, 308), (430, 346), (430, 450), (82, 450), (82, 346), (116, 308),
        ],
        255,
    )
    # Symmetrical sleeve/torso separation notches + crisp sharp-apex combat chevron
    cv.poly([(136, 452), (136, 368), (150, 354), (162, 368), (162, 452)], 0)
    cv.poly([(350, 452), (350, 368), (362, 354), (376, 368), (376, 452)], 0)
    cv.poly([(206, 400), (256, 360), (306, 400), (306, 428), (256, 388), (206, 428)], 0)
    return cv


def icon_status_respawn() -> AlphaCanvas:
    """Battlefield Air-Drop Deploy tactical parachute & drop chevron over timer arcs (Respawn)."""
    cv = AlphaCanvas()
    # Segmented parachute canopy dome at top
    canopy = arc_points(256.0, 214.0, 152.0, 192.0, 348.0, 28) + [(108, 206)]
    cv.poly(canopy, 255)
    # Crisp vertical canopy gores/vents
    for gx in (198, 314):
        cv.line((256, 60), (gx, 216), 14, value=0, cap="butt")
    # Suspension riser cords converging down to operator/drop marker
    for cx in (118, 202, 310, 394):
        cv.line((cx, 204), (256, 346), 14, value=255, cap="butt")
    # Bold downward deploy drop-zone chevron & target base
    cv.poly([(196, 336), (316, 336), (256, 424)], 255)
    # Outer tactical deploy arc brackets left & right
    cv.thick_arc(256.0, 278.0, 198.0, 22.0, 132.0, 184.0, value=255, steps=16)
    cv.thick_arc(256.0, 278.0, 198.0, 22.0, -4.0, 48.0, value=255, steps=16)
    return cv


@dataclass(frozen=True)
class IconSpec:
    id: str
    category: str
    label_zh: str
    label_en: str
    usage: str
    default_tint: str
    builder: Callable[[], AlphaCanvas]


ICONS: list[IconSpec] = [
    # 1. Kill Feed 击杀方式与进阶勋标（14 枚；主爆头定稿为爆头 F · 弹道穿颅）
    IconSpec("kill_headshot", "kill_feed", "爆头击杀", "Headshot", "Kill Feed 爆头主图标与爆头统计（定稿：爆头 F · 弹道穿颅）", "#FF4D4F", icon_kill_headshot),
    IconSpec("kill_melee", "kill_feed", "近战 / 匕首", "Melee", "Kill Feed 非枪械击杀", "#FFFFFF", icon_kill_melee),
    IconSpec("kill_explosion", "kill_feed", "爆炸 / 破片", "Explosion", "Kill Feed 爆炸物/手雷击杀", "#FFB020", icon_kill_explosion),
    IconSpec("kill_wallbang", "kill_feed", "穿墙击杀", "Wallbang", "Kill Feed 穿透掩体击杀", "#FFFFFF", icon_kill_wallbang),
    IconSpec("kill_fall", "kill_feed", "坠落淘汰", "Fall", "Kill Feed 地形坠落淘汰", "#A6B3C2", icon_kill_fall),
    IconSpec("kill_suicide", "kill_feed", "自伤 / 自杀", "Suicide", "Kill Feed 自雷或自伤淘汰", "#FF6B6B", icon_kill_suicide),
    IconSpec("kill_assist", "kill_feed", "助攻协同", "Assist", "击杀结算与 HUD 助攻提示", "#7FD4FF", icon_kill_assist),
    IconSpec("kf_firstblood", "kill_feed", "首杀 / 一血勋章", "First Blood", "开局首次击杀提示", "#FF4D4F", icon_kf_firstblood),
    IconSpec("kf_revenge", "kill_feed", "复仇 / 终结连杀", "Kingslayer", "Kill Feed 复仇与终结提示", "#FF7A59", icon_kf_revenge),
    IconSpec("kf_longshot", "kill_feed", "远距狙杀 (Longshot)", "Marksman", "Kill Feed 超远距狙杀提示", "#7FD4FF", icon_kf_longshot),
    IconSpec("kf_noscope", "kill_feed", "盲狙 / 不开镜", "No-Scope", "Kill Feed 不开镜瞬狙提示", "#FFD166", icon_kf_noscope),
    IconSpec("kf_blindfire", "kill_feed", "混烟 / 致盲击杀", "Blind / Smoke", "Kill Feed 穿透烟雾/致盲击杀", "#9FB6CC", icon_kf_blindfire),
    IconSpec("kf_multikill", "kill_feed", "多杀 / 三颅连杀", "Multi-Kill", "短时间连续击杀提示", "#FFD166", icon_kf_multikill),
    IconSpec("kf_collateral", "kill_feed", "一穿二 / 双颅穿透", "Collateral", "单发高穿深击杀多人", "#7FD4FF", icon_kf_collateral),
    # 2. 准星命中反馈 HitMarker（3 枚）
    IconSpec("hitmarker_normal", "hitmarker", "普通命中反馈", "Hit Normal", "准星外围 150ms 命中脉冲", "#FFFFFF", icon_hitmarker_normal),
    IconSpec("hitmarker_headshot", "hitmarker", "爆头命中反馈", "Hit Headshot", "准星外围爆头加强反馈", "#FF4D4F", icon_hitmarker_headshot),
    IconSpec("hitmarker_kill", "hitmarker", "击杀确认反馈", "Hit Kill", "击杀瞬间准星确认脉冲", "#FFD166", icon_hitmarker_kill),
    # 3. 武器大类蓝图剪影（8 枚）
    IconSpec("weapon_rifle", "weapon_categories", "突击步枪 / 主武器", "Assault Rifle", "商城与枪匠分类标签", "#FFFFFF", icon_weapon_rifle),
    IconSpec("weapon_smg", "weapon_categories", "冲锋枪", "SMG", "商城与枪匠分类标签", "#FFFFFF", icon_weapon_smg),
    IconSpec("weapon_lmg", "weapon_categories", "轻机枪 / 压制火网", "LMG", "商城与枪匠分类标签", "#FFFFFF", icon_weapon_lmg),
    IconSpec("weapon_sniper", "weapon_categories", "狙击步枪 / 精确射手", "Sniper / DMR", "商城与枪匠分类标签", "#FFFFFF", icon_weapon_sniper),
    IconSpec("weapon_shotgun", "weapon_categories", "霰弹枪", "Shotgun", "商城与枪匠分类标签", "#FFFFFF", icon_weapon_shotgun),
    IconSpec("weapon_pistol", "weapon_categories", "手枪 / 副武器", "Pistol", "商城与枪匠分类标签", "#FFFFFF", icon_weapon_pistol),
    IconSpec("weapon_melee", "weapon_categories", "近战 / 战术军刀", "Combat Knife", "商城近战栏与配装近战位", "#FFFFFF", icon_weapon_melee),
    IconSpec("weapon_tactical_grenade", "weapon_categories", "投掷 / 战术道具", "Tactical", "商城与配装战术槽位", "#FFB020", icon_weapon_tactical_grenade),
    # 4. 枪匠台 6 大配件空槽（6 枚）
    IconSpec("slot_scope", "gunsmith_slots", "瞄具槽", "Scope", "枪匠台空槽位剪影", "#C8D4E3", icon_slot_scope),
    IconSpec("slot_muzzle", "gunsmith_slots", "枪口槽", "Muzzle", "枪匠台空槽位剪影", "#C8D4E3", icon_slot_muzzle),
    IconSpec("slot_stock", "gunsmith_slots", "枪托槽", "Stock", "枪匠台空槽位剪影", "#C8D4E3", icon_slot_stock),
    IconSpec("slot_grip", "gunsmith_slots", "握把槽", "Grip", "枪匠台空槽位剪影", "#C8D4E3", icon_slot_grip),
    IconSpec("slot_extended_mag", "gunsmith_slots", "扩容弹匣槽", "Extended Mag", "枪匠台空槽位剪影", "#C8D4E3", icon_slot_extended_mag),
    IconSpec("slot_laser", "gunsmith_slots", "镭射槽", "Laser", "枪匠台空槽位剪影", "#C8D4E3", icon_slot_laser),
    # 5. 枪匠全套属性对比栏（11 枚）
    IconSpec("stat_damage", "gunsmith_stats", "单发伤害", "Damage", "枪匠属性对比条", "#FF6B6B", icon_stat_damage),
    IconSpec("stat_rpm", "gunsmith_stats", "射速 (RPM)", "Fire Rate", "枪匠属性对比条", "#FFB020", icon_stat_rpm),
    IconSpec("stat_armor_pierce", "gunsmith_stats", "穿甲能力", "Armor Pierce", "枪匠属性对比条", "#63C5FF", icon_stat_armor_pierce),
    IconSpec("stat_headshot_mult", "gunsmith_stats", "爆头倍率", "Headshot Mult", "枪匠属性对比条", "#FF4D4F", icon_stat_headshot_mult),
    IconSpec("stat_range", "gunsmith_stats", "有效射程", "Range", "枪匠属性对比条", "#52E06B", icon_stat_range),
    IconSpec("stat_muzzle_velocity", "gunsmith_stats", "枪口弹速", "Velocity", "枪匠属性对比条", "#7FD4FF", icon_stat_muzzle_velocity),
    IconSpec("stat_ads_speed", "gunsmith_stats", "开镜速度", "ADS Speed", "枪匠属性对比条", "#7FD4FF", icon_stat_ads_speed),
    IconSpec("stat_recoil", "gunsmith_stats", "后坐力控制", "Control", "枪匠属性对比条", "#A6E22E", icon_stat_recoil),
    IconSpec("stat_mobility", "gunsmith_stats", "机动性 / 重量", "Mobility", "枪匠属性对比条", "#FFD166", icon_stat_mobility),
    IconSpec("stat_silence", "gunsmith_stats", "消音隐蔽", "Suppression", "枪匠属性对比条", "#9FB6CC", icon_stat_silence),
    IconSpec("stat_ammo_cap", "gunsmith_stats", "实际弹容", "Capacity", "枪匠属性对比条", "#C8D4E3", icon_stat_ammo_cap),
    # 6. 局内机制 / 物资中心 / 荣誉 HUD（10 枚）
    IconSpec("hud_spawn_shield", "hud_lobby", "出生无敌保护", "Spawn Shield", "局内底栏无敌计时提示", "#63C5FF", icon_hud_spawn_shield),
    IconSpec("hud_heal_regen", "hud_lobby", "呼吸回血 / 生命", "Health Regen", "回血状态与血条提示", "#52E06B", icon_hud_heal_regen),
    IconSpec("hud_bomb_plant", "hud_lobby", "C4 装包 / 拆包", "C4 Timer", "爆破模式 C4 读秒指示", "#FFB020", icon_hud_bomb_plant),
    IconSpec("hud_capture_flag", "hud_lobby", "据点战旗", "Conquest Flag", "据点争夺 A/B/C 占领进度", "#7FD4FF", icon_hud_capture_flag),
    IconSpec("hud_ammo_supply", "hud_lobby", "备弹补给箱", "Ammo Supply", "物资中心备弹包 / 补给提示", "#FFD166", icon_hud_ammo_supply),
    IconSpec("hud_preset_kit", "hud_lobby", "战术套装背心", "Loadout Rig", "商城与配装套装卡片", "#C8D4E3", icon_hud_preset_kit),
    IconSpec("hud_boost_card", "hud_lobby", "双倍加成军牌", "Boost Token", "物资中心双倍击杀点卡", "#63C5FF", icon_hud_boost_card),
    IconSpec("hud_killstreak", "hud_lobby", "连杀烈焰徽", "Killstreak", "Tab 战绩板与高光连杀", "#FF7A59", icon_hud_killstreak),
    IconSpec("hud_spectate", "hud_lobby", "战术观战视角", "Recon Spec", "战绩板观战状态与按钮", "#9AA8B8", icon_hud_spectate),
    IconSpec("hud_leaderboard", "hud_lobby", "全服荣誉榜", "Honor Board", "玩家中心排行榜 Tab", "#FFD166", icon_hud_leaderboard),
    # 7. 阵营队徽与战备状态（4 枚）
    IconSpec("team_red_crest", "team_status", "红队阵营徽章", "Crimson Wing", "阵营选择与顶部比分条", "#FF5C5C", icon_team_red_crest),
    IconSpec("team_blue_crest", "team_status", "蓝队阵营徽章", "Bastion Shield", "阵营选择与顶部比分条", "#4DA6FF", icon_team_blue_crest),
    IconSpec("status_alive", "team_status", "参战就绪 / 存活", "Combat Ready", "Tab 战绩板存活状态列", "#52E06B", icon_status_alive),
    IconSpec("status_respawn", "team_status", "空降部署 / 复活", "Air Deploy", "Tab 战绩板与复活读秒", "#F5D042", icon_status_respawn),
    # 8. Ping 网络信号格（5 枚）
    IconSpec("ping_4", "ping_signal", "Ping 极佳 (4格)", "Ping 0-59ms", "Tab 战绩板与角标状态条", "#52E06B", lambda: make_ping_icon(4)),
    IconSpec("ping_3", "ping_signal", "Ping 良好 (3格)", "Ping 60-119ms", "Tab 战绩板与角标状态条", "#F5D042", lambda: make_ping_icon(3)),
    IconSpec("ping_2", "ping_signal", "Ping 偏高 (2格)", "Ping 120-199ms", "Tab 战绩板与角标状态条", "#FF9A3C", lambda: make_ping_icon(2)),
    IconSpec("ping_1", "ping_signal", "Ping 卡顿 (1格)", "Ping >=200ms", "Tab 战绩板与角标状态条", "#FF4D4F", lambda: make_ping_icon(1)),
    IconSpec("ping_0", "ping_signal", "Ping 超时/丢包", "Ping Timeout", "连接超时或高丢包告警", "#FF4D4F", lambda: make_ping_icon(0)),
    # 9. 玩家中心 / 商城 / 经济通用图标（10 枚）
    IconSpec("currency_killpoint", "ui_economy", "击杀点", "Kill Point", "击杀点解锁余额图标", "#FF6B6B", icon_currency_killpoint),
    IconSpec("currency_coin", "ui_economy", "竞技币", "Arena Coin", "枪械商城通用货币图标", "#FFD166", icon_currency_coin),
    IconSpec("ui_lock", "ui_economy", "未解锁", "Locked", "未解锁武器/配件角标", "#9AA8B8", icon_ui_lock),
    IconSpec("ui_check", "ui_economy", "已装备 / 就绪", "Ready / Check", "当前出战方案或准备状态", "#52E06B", icon_ui_check),
    IconSpec("ui_supply_crate", "ui_economy", "物资中心", "Supply", "物资中心导航与补给包", "#63C5FF", icon_ui_supply_crate),
    IconSpec("ui_shop_tag", "ui_economy", "枪械商城", "Shop", "枪械商城导航与商品标识", "#FFD166", icon_ui_shop_tag),
    IconSpec("ui_gunsmith", "ui_economy", "枪匠台", "Gunsmith", "枪匠改枪入口图标", "#FFFFFF", icon_ui_gunsmith),
    IconSpec("ui_dogtag", "ui_economy", "玩家中心 / 战绩", "Player Center", "玩家中心主页与个人战绩", "#FFFFFF", icon_ui_dogtag),
    IconSpec("ui_match", "ui_economy", "房间大厅", "Room Lobby", "加入/匹配大厅入口图标", "#7FD4FF", icon_ui_match),
    IconSpec("ui_settings", "ui_economy", "设置", "Settings", "HUD/快捷键本机设置入口", "#C8D4E3", icon_ui_settings),
    # 10. 玩法模式徽章（4 枚）
    IconSpec("mode_td", "modes", "团队死斗 (td)", "TDM", "房间卡片与顶部记分条", "#FFFFFF", icon_mode_td),
    IconSpec("mode_dom", "modes", "据点争夺 (dom)", "DOM", "房间卡片与顶部记分条", "#63C5FF", icon_mode_dom),
    IconSpec("mode_snd", "modes", "爆破模式 (snd)", "SND", "房间卡片与顶部记分条", "#FFB020", icon_mode_snd),
    IconSpec("mode_ffa", "modes", "个人死斗 (ffa)", "FFA", "房间卡片与顶部记分条", "#FFD166", icon_mode_ffa),
]

CATEGORIES: list[tuple[str, str]] = [
    ("kill_feed", "1. Kill Feed 击杀方式与进阶勋标（含定稿主爆头：爆头 F · 弹道穿颅）"),
    ("hitmarker", "2. 准星命中反馈（HitMarker）"),
    ("weapon_categories", "3. 武器大类蓝图剪影（商城 / 枪匠分类）"),
    ("gunsmith_slots", "4. 枪匠台 6 大配件空槽"),
    ("gunsmith_stats", "5. 枪匠全套属性对比栏"),
    ("hud_lobby", "6. 局内机制 / 物资中心 / 荣誉 HUD"),
    ("team_status", "7. 派系阵营军徽与战备状态"),
    ("ping_signal", "8. Ping 网络信号格"),
    ("ui_economy", "9. 玩家中心 / 商城 / 经济通用图标"),
    ("modes", "10. 玩法模式徽章"),
]


def hex_to_rgb(hex_color: str) -> tuple[int, int, int]:
    h = hex_color.lstrip("#")
    return int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)


def tint_rgba(img: Image.Image, hex_color: str) -> Image.Image:
    r, g, b = hex_to_rgb(hex_color)
    out = Image.new("RGBA", img.size, (r, g, b, 0))
    out.putalpha(img.getchannel("A"))
    return out


def load_font(size: int, bold: bool = False) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    candidates = (
        ["C:/Windows/Fonts/msyhbd.ttc", "C:/Windows/Fonts/segoeuib.ttf", "C:/Windows/Fonts/msyh.ttc"]
        if bold
        else ["C:/Windows/Fonts/msyh.ttc", "C:/Windows/Fonts/segoeui.ttf"]
    )
    for path in candidates:
        if Path(path).exists():
            return ImageFont.truetype(path, size)
    return ImageFont.load_default()


def build_catalog_sheet(
    title: str,
    specs: list[IconSpec],
    categories: list[tuple[str, str]],
    rendered: dict[str, Image.Image],
    out_path: Path,
) -> None:
    cols, cell_w, cell_h, pad_x, gap = 6, 212, 128, 32, 14
    header_h, sec_title_h = 92, 38

    total_h = header_h + 24
    for cat_key, _ in categories:
        count = sum(1 for s in specs if s.category == cat_key)
        rows = math.ceil(count / cols)
        total_h += sec_title_h + rows * (cell_h + gap) + 18

    w = pad_x * 2 + cols * cell_w + (cols - 1) * gap
    sheet = Image.new("RGBA", (w, total_h), (14, 18, 24, 255))
    draw = ImageDraw.Draw(sheet)

    f_title = load_font(26, bold=True)
    f_sub = load_font(15, bold=False)
    f_sec = load_font(19, bold=True)
    f_name = load_font(14, bold=True)
    f_id = load_font(11, bold=False)

    draw.text((pad_x, 22), f"{title}（共 {len(specs)} 枚）", font=f_title, fill=(244, 248, 252, 255))
    draw.text(
        (pad_x, 60),
        "每格左侧 64x64 纯白源图，右侧推荐染色，右端 18px 缩略对比；正式目录 resources/client/icons/",
        font=f_sub,
        fill=(152, 166, 184, 255),
    )

    y = header_h
    for cat_key, cat_title in categories:
        draw.text((pad_x, y + 4), cat_title, font=f_sec, fill=(120, 200, 255, 255))
        draw.line([(pad_x, y + 32), (w - pad_x, y + 32)], fill=(40, 50, 66, 255), width=1)
        y += sec_title_h
        items = [s for s in specs if s.category == cat_key]
        for idx, spec in enumerate(items):
            r = idx // cols
            c = idx % cols
            x0 = pad_x + c * (cell_w + gap)
            y0 = y + r * (cell_h + gap)
            draw.rounded_rectangle([x0, y0, x0 + cell_w, y0 + cell_h], radius=10, fill=(22, 28, 38, 255), outline=(48, 60, 78, 255), width=1)

            raw = rendered[spec.id]
            tinted = tint_rgba(raw, spec.default_tint)

            draw.rounded_rectangle([x0 + 12, y0 + 12, x0 + 76, y0 + 76], radius=7, fill=(12, 16, 22, 255), outline=(38, 46, 60, 255))
            sheet.alpha_composite(raw.resize((54, 54), Image.Resampling.LANCZOS), (x0 + 17, y0 + 17))

            draw.rounded_rectangle([x0 + 84, y0 + 12, x0 + 148, y0 + 76], radius=7, fill=(12, 16, 22, 255), outline=(38, 46, 60, 255))
            sheet.alpha_composite(tinted.resize((54, 54), Image.Resampling.LANCZOS), (x0 + 89, y0 + 17))

            sheet.alpha_composite(tinted.resize((18, 18), Image.Resampling.LANCZOS), (x0 + 172, y0 + 34))
            draw.text((x0 + 162, y0 + 58), "18px", font=f_id, fill=(116, 130, 148, 255))

            draw.text((x0 + 12, y0 + 84), spec.label_zh, font=f_name, fill=(238, 242, 248, 255))
            draw.text((x0 + 12, y0 + 104), f"{spec.id}.png", font=f_id, fill=(136, 150, 168, 255))

        rows = math.ceil(len(items) / cols)
        y += rows * (cell_h + gap) + 18

    sheet.save(out_path, "PNG")


def export_final_icons(out_root: Path, preview_dir: Path | None) -> None:
    out_root.mkdir(parents=True, exist_ok=True)
    # Remove any legacy batch-* draft directories and stale root PNGs
    for child in list(out_root.iterdir()):
        if child.is_dir() and child.name.startswith("batch-"):
            shutil.rmtree(child)
        elif child.is_file() and child.suffix.lower() == ".png":
            child.unlink()

    rendered: dict[str, Image.Image] = {}
    entries: list[dict[str, object]] = []
    for spec in ICONS:
        img = spec.builder().to_rgba(OUT_SIZE)
        img.save(out_root / f"{spec.id}.png", "PNG", optimize=True)
        rendered[spec.id] = img
        entries.append({
            "id": spec.id,
            "file": f"{spec.id}.png",
            "category": spec.category,
            "labelZh": spec.label_zh,
            "labelEn": spec.label_en,
            "usage": spec.usage,
            "size": [OUT_SIZE, OUT_SIZE],
            "tintableWhiteMask": True,
            "defaultTint": spec.default_tint,
        })

    manifest = {
        "schemaVersion": 2,
        "title": "基岩行动 (Bedrock Ops) 客户端正式定稿图标库（战地 × COD 融合军工风）",
        "style": "bf_cod_military_flat_silhouette",
        "format": "RGBA8_straight_white_mask",
        "sizePx": OUT_SIZE,
        "headshotIcon": "kill_headshot",
        "totalIcons": len(entries),
        "icons": entries,
    }
    (out_root / "manifest.json").write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )

    if preview_dir is not None:
        preview_dir.mkdir(parents=True, exist_ok=True)
        for stale in preview_dir.glob("*.png"):
            stale.unlink()
        build_catalog_sheet(
            "基岩行动 (Bedrock Ops) 客户端定稿图标库 · 战地 × COD 融合军工风",
            ICONS,
            CATEGORIES,
            rendered,
            preview_dir / "client-icons-final.png",
        )


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--out-root", type=Path, default=Path("resources/client/icons"))
    parser.add_argument("--preview-dir", type=Path, default=None)
    args = parser.parse_args()

    export_final_icons(args.out_root, args.preview_dir)
    print(f"Generated {len(ICONS)} finalized icons into {args.out_root}")


if __name__ == "__main__":
    main()
