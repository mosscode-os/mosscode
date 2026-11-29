#!/usr/bin/env python3
"""Draws the moss pictures of the Mosscode look as 1-bit LVGL images.

Writes components/mc_shell/src/mc_art.c. Each picture is a moss cushion (a
lumpy outline filled with a 2 x 2 dot raster) with a few sporophytes (thin
stalks with a capsule on top). Ink is palette index 1, everything else is
transparent, so a picture can be recolored (paper on the black clock card).
Run it only when the pictures change; the output is committed.

    python3 tools/art/gen_art.py
"""
import math
import os

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, "components", "mc_shell", "src", "mc_art.c")


class Bitmap:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.px = [[0] * w for _ in range(h)]

    def set(self, x, y):
        x, y = int(round(x)), int(round(y))
        if 0 <= x < self.w and 0 <= y < self.h:
            self.px[y][x] = 1

    def disc(self, cx, cy, r):
        for y in range(int(cy - r - 1), int(cy + r + 2)):
            for x in range(int(cx - r - 1), int(cx + r + 2)):
                if (x - cx) ** 2 + (y - cy) ** 2 <= r * r:
                    self.set(x, y)

    def cushion(self, x0, x1, base, bumps, outline=True, ramp=0):
        """Fills from the lumpy top edge down to the bottom: bumps are
        (center x, half width, height) half ellipses above base. The first
        @ramp pixels slope down to the bottom, so an open end has no edge."""
        top_prev = None
        for x in range(max(0, x0), min(self.w, x1)):
            top = base
            for cx, hw, hh in bumps:
                d = (x - cx) / hw
                if abs(d) < 1:
                    top = min(top, base - hh * math.sqrt(1 - d * d))
            if ramp and x - x0 < ramp:
                t = (x - x0) / ramp
                t = t * t * (3 - 2 * t)  # smoothstep
                top = self.h - 1 - (self.h - 1 - top) * t
            top = int(round(top))
            for y in range(top, self.h):
                if ((x // 2) + (y // 2)) % 2 == 0:  # 2 x 2 dot raster
                    self.set(x, y)
            if outline:
                self.set(x, top)
                self.set(x, top + 1)
                if top_prev is not None:  # close steep steps of the edge
                    for y in range(min(top, top_prev), max(top, top_prev)):
                        self.set(x, y)
            top_prev = top

    def stalk(self, x0, y0, x1, y1, bend, capsule=5, angle=0.0, width=1.0):
        """Quadratic curve from the cushion (x0, y0) up to (x1, y1), bent
        sideways by @bend, with a filled capsule (ellipse) on top."""
        mx, my = (x0 + x1) / 2 + bend, (y0 + y1) / 2
        steps = int(abs(y1 - y0) * 3) + 10
        for i in range(steps + 1):
            t = i / steps
            x = (1 - t) ** 2 * x0 + 2 * (1 - t) * t * mx + t * t * x1
            y = (1 - t) ** 2 * y0 + 2 * (1 - t) * t * my + t * t * y1
            self.disc(x, y, width)
        a = math.radians(angle)
        rx, ry = capsule * 0.6, capsule
        cx, cy = x1 + math.sin(a) * ry * 0.8, y1 - math.cos(a) * ry * 0.8
        for y in range(int(cy - ry - 2), int(cy + ry + 3)):
            for x in range(int(cx - ry - 2), int(cx + ry + 3)):
                dx, dy = x - cx, y - cy
                u = dx * math.cos(a) + dy * math.sin(a)
                v = -dx * math.sin(a) + dy * math.cos(a)
                if (u / rx) ** 2 + (v / ry) ** 2 <= 1:
                    self.set(x, y)

    def c_array(self, name):
        stride = (self.w + 7) // 8
        data = bytearray()
        data += bytes([0, 0, 0, 0])        # index 0: transparent
        data += bytes([0, 0, 0, 0xFF])     # index 1: black (B, G, R, A)
        for row in self.px:
            for b in range(stride):
                byte = 0
                for bit in range(8):
                    x = b * 8 + bit
                    if x < self.w and row[x]:
                        byte |= 0x80 >> bit
                data.append(byte)
        lines = []
        for i in range(0, len(data), 16):
            lines.append("    " + ", ".join("0x%02X" % v for v in data[i:i + 16]) + ",")
        body = "\n".join(lines)
        return (
            f"static const uint8_t {name}_data[] = {{\n{body}\n}};\n\n"
            f"const lv_image_dsc_t {name} = {{\n"
            f"    .header = {{.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_I1, "
            f".w = {self.w}, .h = {self.h}, .stride = {stride}}},\n"
            f"    .data_size = sizeof({name}_data),\n"
            f"    .data = {name}_data,\n"
            f"}};\n"
        )


def card():
    """Small cushion for the lower right corner of the clock card."""
    b = Bitmap(260, 80)
    b.cushion(0, 260, 62, ramp=40, bumps=[(24, 26, 14), (62, 24, 22), (100, 26, 16), (140, 26, 26),
                           (182, 26, 18), (222, 28, 24), (256, 20, 12)])
    b.stalk(70, 44, 80, 12, 4, capsule=6, angle=20)
    b.stalk(132, 40, 128, 6, -4, capsule=6, angle=-14)
    b.stalk(196, 46, 206, 18, 5, capsule=6, angle=28)
    return b


def hill():
    """Two cushions for the bottom of the standby screen."""
    b = Bitmap(480, 220)
    b.cushion(0, 190, 150, [(16, 30, 20), (52, 30, 40), (96, 32, 30), (140, 30, 44),
                            (178, 22, 18)])
    b.cushion(150, 480, 168, bumps=[(170, 30, 24), (214, 32, 50), (262, 32, 38), (306, 32, 58),
                              (350, 30, 40), (394, 32, 54), (438, 30, 36), (476, 26, 28)])
    b.stalk(56, 116, 46, 72, -6, capsule=8, angle=-24)
    b.stalk(214, 122, 226, 64, 6, capsule=9, angle=22)
    b.stalk(300, 116, 290, 50, -6, capsule=9, angle=-14)
    b.stalk(392, 118, 408, 70, 7, capsule=9, angle=32)
    return b


def edge():
    """Low cushion for the bottom of an app page (image widget "moos")."""
    b = Bitmap(448, 96)
    b.cushion(140, 448, 70, ramp=40, bumps=[(160, 26, 16), (198, 28, 34), (240, 30, 26), (282, 28, 40),
                             (322, 28, 28), (364, 30, 38), (406, 28, 26), (444, 22, 20)])
    b.stalk(244, 46, 254, 12, 5, capsule=7, angle=25)
    b.stalk(330, 44, 322, 10, -4, capsule=7, angle=-18)
    b.stalk(404, 48, 416, 20, 5, capsule=7, angle=30)
    return b


def main():
    parts = [
        "/* Moss pictures of the Mosscode look, 1 bit per pixel (index 1 = ink).\n"
        " * Generated by tools/art/gen_art.py - do not edit. */\n"
        '#include "mc_art.h"\n',
        card().c_array("mc_art_moss_card"),
        hill().c_array("mc_art_moss_hill"),
        edge().c_array("mc_art_moss_edge"),
    ]
    with open(OUT, "w") as f:
        f.write("\n".join(parts))
    print("wrote", os.path.relpath(OUT, ROOT))


if __name__ == "__main__":
    main()
