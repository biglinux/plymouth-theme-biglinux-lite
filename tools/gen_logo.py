#!/usr/bin/env python3
"""Turn assets/big-logo.svg into src/logo_data.h (cubic Bezier segments).

Only needed when the logo changes: python3 tools/gen_logo.py
"""
import math
import pathlib
import re
import xml.etree.ElementTree as ET

ROOT = pathlib.Path(__file__).resolve().parent.parent
NUM = re.compile(r"[-+]?(?:\d*\.\d+|\d+\.?)(?:[eE][-+]?\d+)?")


def arc_to_cubics(p0, rx, ry, phi, large, sweep, p1):
    """SVG endpoint arc -> list of cubic control point triples."""
    x1, y1 = p0
    x2, y2 = p1
    cp, sp = math.cos(math.radians(phi)), math.sin(math.radians(phi))
    dx, dy = (x1 - x2) / 2, (y1 - y2) / 2
    xp, yp = cp * dx + sp * dy, -sp * dx + cp * dy
    k = xp * xp / (rx * rx) + yp * yp / (ry * ry)
    if k > 1:
        rx, ry = rx * math.sqrt(k), ry * math.sqrt(k)
    num = rx * rx * ry * ry - rx * rx * yp * yp - ry * ry * xp * xp
    den = rx * rx * yp * yp + ry * ry * xp * xp
    co = math.sqrt(max(0.0, num / den)) * (-1 if large == sweep else 1)
    cxp, cyp = co * rx * yp / ry, -co * ry * xp / rx
    cx = cp * cxp - sp * cyp + (x1 + x2) / 2
    cy = sp * cxp + cp * cyp + (y1 + y2) / 2
    a0 = math.atan2((yp - cyp) / ry, (xp - cxp) / rx)
    a1 = math.atan2((-yp - cyp) / ry, (-xp - cxp) / rx)
    da = a1 - a0
    if sweep and da < 0:
        da += 2 * math.pi
    if not sweep and da > 0:
        da -= 2 * math.pi
    n = max(1, math.ceil(abs(da) / (math.pi / 2)))
    da /= n
    h = 4 / 3 * math.tan(da / 4)

    def pt(u, v):
        return (cx + rx * u * cp - ry * v * sp, cy + rx * u * sp + ry * v * cp)

    out = []
    for i in range(n):
        s, e = a0 + i * da, a0 + (i + 1) * da
        out.append((pt(math.cos(s) - h * math.sin(s), math.sin(s) + h * math.cos(s)),
                    pt(math.cos(e) + h * math.sin(e), math.sin(e) - h * math.cos(e)),
                    pt(math.cos(e), math.sin(e))))
    return out


def parse_path(d):
    tokens = re.findall(r"[A-Za-z]|" + NUM.pattern, d)
    i, cmd, cur, last_c2 = 0, None, (0.0, 0.0), None
    start, segs = None, []

    def take(n):
        nonlocal i
        vals = [float(t) for t in tokens[i:i + n]]
        i += n
        return vals

    while i < len(tokens):
        if tokens[i].isalpha():
            cmd = tokens[i]
            i += 1
        rel = cmd.islower()
        ox, oy = cur if rel else (0.0, 0.0)
        c = cmd.upper()
        if c == "M":
            x, y = take(2)
            cur = start = (x + ox, y + oy)
            cmd, last_c2 = ("l" if rel else "L"), None
        elif c == "C":
            v = take(6)
            c1, c2, p = ((v[0] + ox, v[1] + oy), (v[2] + ox, v[3] + oy), (v[4] + ox, v[5] + oy))
            segs.append((cur, c1, c2, p))
            cur, last_c2 = p, c2
        elif c == "S":
            v = take(4)
            c1 = (2 * cur[0] - last_c2[0], 2 * cur[1] - last_c2[1]) if last_c2 else cur
            c2, p = (v[0] + ox, v[1] + oy), (v[2] + ox, v[3] + oy)
            segs.append((cur, c1, c2, p))
            cur, last_c2 = p, c2
        elif c == "A":
            rx, ry, phi, large, sweep, x, y = take(7)
            p = (x + ox, y + oy)
            for c1, c2, e in arc_to_cubics(cur, rx, ry, phi, int(large), int(sweep), p):
                segs.append((cur, c1, c2, e))
                cur = e
            cur, last_c2 = p, None
        else:
            raise SystemExit(f"unsupported path command {cmd}")
    if cur != start:  # close with a straight segment
        third = ((start[0] - cur[0]) / 3, (start[1] - cur[1]) / 3)
        segs.append((cur, (cur[0] + third[0], cur[1] + third[1]),
                     (start[0] - third[0], start[1] - third[1]), start))
    return segs


def ellipse(el):
    cx, cy, rx, ry = (float(el.get(k)) for k in ("cx", "cy", "rx", "ry"))
    k = 0.5522847498
    q = [((cx + rx, cy), (cx + rx, cy + k * ry), (cx + k * rx, cy + ry), (cx, cy + ry)),
         ((cx, cy + ry), (cx - k * rx, cy + ry), (cx - rx, cy + k * ry), (cx - rx, cy)),
         ((cx - rx, cy), (cx - rx, cy - k * ry), (cx - k * rx, cy - ry), (cx, cy - ry)),
         ((cx, cy - ry), (cx + k * rx, cy - ry), (cx + rx, cy - k * ry), (cx + rx, cy))]
    return q


def transform(spec, p):
    x, y = p
    for name, args in reversed(re.findall(r"(\w+)\(([^)]*)\)", spec or "")):
        v = [float(t) for t in NUM.findall(args)]
        if name == "translate":
            x, y = x + v[0], y + (v[1] if len(v) > 1 else 0)
        elif name == "scale":
            x, y = x * v[0], y * (v[1] if len(v) > 1 else v[0])
        elif name == "rotate":
            a = math.radians(v[0])
            ox, oy = (v[1], v[2]) if len(v) > 2 else (0, 0)
            x, y = (ox + (x - ox) * math.cos(a) - (y - oy) * math.sin(a),
                    oy + (x - ox) * math.sin(a) + (y - oy) * math.cos(a))
    return x, y


def main():
    ns = "{http://www.w3.org/2000/svg}"
    group = ET.parse(ROOT / "assets/big-logo.svg").getroot().find(ns + "g")
    shapes = []
    for el in group:
        segs = ellipse(el) if el.tag == ns + "ellipse" else parse_path(el.get("d"))
        shapes.append([[transform(group.get("transform"), transform(el.get("transform"), p))
                        for p in s] for s in segs])

    # Normalise to the tight bounding box of the artwork: width 1.0.
    pts = []
    for shape in shapes:
        for p0, p1, p2, p3 in shape:
            for t in (i / 32 for i in range(33)):
                pts.append(tuple((1 - t) ** 3 * p0[k] + 3 * (1 - t) ** 2 * t * p1[k]
                                 + 3 * (1 - t) * t * t * p2[k] + t ** 3 * p3[k] for k in (0, 1)))
    x0, y0 = min(p[0] for p in pts), min(p[1] for p in pts)
    width = max(p[0] for p in pts) - x0
    height = max(p[1] for p in pts) - y0

    out = ["/* Generated by tools/gen_logo.py from assets/big-logo.svg. Do not edit. */",
           "#pragma once", "",
           f"#define LOGO_ASPECT {height / width:.6f}f",
           f"#define LOGO_SHAPES {len(shapes)}", "",
           "static const unsigned short logo_shape_segments[LOGO_SHAPES] = { "
           + ", ".join(str(len(s)) for s in shapes) + " };", "",
           "/* x0 y0 x1 y1 x2 y2 x3 y3, in units of the logo width */",
           "static const float logo_segments[][8] = {"]
    for shape in shapes:
        for seg in shape:
            out.append("        { " + ", ".join(
                f"{(p[0] - x0) / width:.5f}f, {(p[1] - y0) / width:.5f}f" for p in seg) + " },")
    out.append("};")
    (ROOT / "src/logo_data.h").write_text("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
