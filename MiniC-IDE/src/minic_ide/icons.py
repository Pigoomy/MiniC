"""Small vector icons drawn directly on Tk canvases (no bitmap dependencies).

Each drawing maps a 24×24 design grid to the requested pixel size.  Icons are
single-colour strokes/fills so the owning button can recolour them for hover,
active and disabled states while staying crisp at 125–200% DPI scaling.
"""

from __future__ import annotations

import tkinter as tk


def _rounded_points(x1: float, y1: float, x2: float, y2: float, r: float) -> list[float]:
    return [
        x1 + r, y1, x2 - r, y1, x2, y1, x2, y1 + r,
        x2, y2 - r, x2, y2, x2 - r, y2, x1 + r, y2,
        x1, y2, x1, y2 - r, x1, y1 + r, x1, y1,
    ]


def draw_icon(
    canvas: tk.Canvas,
    name: str,
    x: float,
    y: float,
    size: float,
    color: str,
    width: float = 1.8,
) -> None:
    """Draw one icon at (x, y) with the requested pixel bounding size."""
    if name not in _DRAWERS:
        name = "file"
    _DRAWERS[name](canvas, x, y, size, color, width)


def _xy(x: float, y: float, size: float):
    scale = size / 24.0

    def point(px: float, py: float) -> tuple[float, float]:
        return x + px * scale, y + py * scale

    return point, scale


def _line(canvas, color, width, *points, **kwargs):
    props = dict(fill=color, width=width, capstyle="round", joinstyle="round", smooth=False)
    props.update(kwargs)
    return canvas.create_line(*points, **props)


def _polyline(canvas, X, Y, color, width, points, *, closed=False):
    coords: list[float] = []
    for px, py in points:
        coords.extend((X(px), Y(py)))
    if closed:
        coords.extend((X(points[0][0]), Y(points[0][1])))
    return canvas.create_line(*coords, fill=color, width=width, capstyle="round", joinstyle="round")


def _draw_new_file(canvas, x, y, size, color, width):
    p, _ = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    canvas.create_polygon(
        X(5), Y(3), X(14), Y(3), X(19), Y(8), X(19), Y(21), X(5), Y(21),
        fill="", outline=color, width=width, joinstyle="round",
    )
    _polyline(canvas, X, Y, color, width, [(14, 3), (14, 8), (19, 8)])
    _line(canvas, color, width, X(12), Y(12), X(12), Y(18))
    _line(canvas, color, width, X(9), Y(15), X(15), Y(15))


def _draw_file(canvas, x, y, size, color, width):
    p, _ = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    canvas.create_polygon(
        X(5), Y(3), X(14), Y(3), X(19), Y(8), X(19), Y(21), X(5), Y(21),
        fill="", outline=color, width=width, joinstyle="round",
    )
    _polyline(canvas, X, Y, color, width, [(14, 3), (14, 8), (19, 8)])
    _line(canvas, color, width, X(8), Y(13), X(16), Y(13))
    _line(canvas, color, width, X(8), Y(17), X(14), Y(17))


def _draw_folder(canvas, x, y, size, color, width):
    p, _ = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    _polyline(canvas, X, Y, color, width, [(3, 7), (3, 19), (21, 19), (21, 9), (11, 9), (9, 7), (3, 7)])
    _line(canvas, color, width, X(3), Y(12), X(21), Y(12))


def _draw_open_folder(canvas, x, y, size, color, width):
    p, _ = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    _polyline(canvas, X, Y, color, width, [(3, 18), (3, 6), (9, 6), (11, 8), (20, 8)])
    _polyline(canvas, X, Y, color, width, [(3, 18), (6, 11), (22, 11), (20, 19), (3, 19)])


def _draw_save(canvas, x, y, size, color, width):
    p, _ = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    _polyline(canvas, X, Y, color, width, [(4, 4), (17, 4), (20, 7), (20, 20), (4, 20)], closed=True)
    _polyline(canvas, X, Y, color, width, [(8, 4), (8, 9), (16, 9), (16, 4)])
    _polyline(canvas, X, Y, color, width, [(7, 19), (7, 13), (17, 13), (17, 19)])


def _draw_structure(canvas, x, y, size, color, width):
    p, _ = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    canvas.create_rectangle(X(8), Y(3), X(16), Y(8), outline=color, width=width)
    canvas.create_rectangle(X(3), Y(15), X(11), Y(20), outline=color, width=width)
    canvas.create_rectangle(X(14), Y(15), X(22), Y(20), outline=color, width=width)
    _line(canvas, color, width, X(12), Y(8), X(12), Y(12))
    _line(canvas, color, width, X(7), Y(12), X(18), Y(12))
    _line(canvas, color, width, X(7), Y(12), X(7), Y(15))
    _line(canvas, color, width, X(18), Y(12), X(18), Y(15))


def _draw_line_numbers(canvas, x, y, size, color, width):
    p, _ = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    _line(canvas, color, width, X(9), Y(4), X(7), Y(20))
    _line(canvas, color, width, X(16), Y(4), X(14), Y(20))
    _line(canvas, color, width, X(4), Y(9), X(20), Y(9))
    _line(canvas, color, width, X(3), Y(15), X(19), Y(15))


def _draw_problems(canvas, x, y, size, color, width):
    p, _ = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    _polyline(canvas, X, Y, color, width, [(12, 3), (22, 20), (2, 20)], closed=True)
    _line(canvas, color, width, X(12), Y(9), X(12), Y(14))
    r = max(0.9, width * 0.7)
    canvas.create_oval(X(12) - r, Y(17) - r, X(12) + r, Y(17) + r, fill=color, outline=color)


def _draw_terminal(canvas, x, y, size, color, width):
    p, scale = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    pts = _rounded_points(X(3), Y(5), X(21), Y(19), 2.8 * scale)
    canvas.create_polygon(*pts, smooth=True, splinesteps=18, fill="", outline=color, width=width)
    _polyline(canvas, X, Y, color, width, [(7, 9), (10, 12), (7, 15)])
    _line(canvas, color, width, X(12), Y(15), X(17), Y(15))


def _draw_play(canvas, x, y, size, color, width):
    p, _ = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    canvas.create_polygon(X(7), Y(4), X(20), Y(12), X(7), Y(20), fill=color, outline=color, joinstyle="round")


def _draw_stop(canvas, x, y, size, color, width):
    p, scale = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    pts = _rounded_points(X(6), Y(6), X(18), Y(18), 2.2 * scale)
    canvas.create_polygon(*pts, smooth=True, splinesteps=12, fill=color, outline=color)


def _draw_settings(canvas, x, y, size, color, width):
    p, _ = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    for yy, knob in ((7, 8), (12, 16), (17, 10)):
        _line(canvas, color, width, X(3), Y(yy), X(knob - 3), Y(yy))
        _line(canvas, color, width, X(knob + 3), Y(yy), X(21), Y(yy))
        radius = 2.7 * (size / 24.0)
        cx, cy = X(knob), Y(yy)
        canvas.create_oval(cx - radius, cy - radius, cx + radius, cy + radius, outline=color, width=width)


def _draw_search(canvas, x, y, size, color, width):
    p, _ = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    canvas.create_oval(X(4), Y(4), X(16), Y(16), outline=color, width=width)
    _line(canvas, color, width, X(14), Y(14), X(21), Y(21))


def _draw_close(canvas, x, y, size, color, width):
    p, _ = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    _line(canvas, color, width, X(6), Y(6), X(18), Y(18))
    _line(canvas, color, width, X(18), Y(6), X(6), Y(18))


def _draw_chevron_down(canvas, x, y, size, color, width):
    p, _ = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    _polyline(canvas, X, Y, color, width, [(6, 9), (12, 15), (18, 9)])


def _draw_chevron_right(canvas, x, y, size, color, width):
    p, _ = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    _polyline(canvas, X, Y, color, width, [(9, 6), (15, 12), (9, 18)])


def _draw_replace(canvas, x, y, size, color, width):
    p, _ = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    _polyline(canvas, X, Y, color, width, [(4, 8), (19, 8), (16, 5)])
    _line(canvas, color, width, X(19), Y(8), X(16), Y(11))
    _polyline(canvas, X, Y, color, width, [(20, 16), (5, 16), (8, 13)])
    _line(canvas, color, width, X(5), Y(16), X(8), Y(19))


def _draw_gear(canvas, x, y, size, color, width):
    # A light settings symbol: outer ring plus four cardinal ticks.
    p, scale = _xy(x, y, size)
    X = lambda v: p(v, 0)[0]
    Y = lambda v: p(0, v)[1]
    canvas.create_oval(X(7), Y(7), X(17), Y(17), outline=color, width=width)
    canvas.create_oval(X(10), Y(10), X(14), Y(14), outline=color, width=max(1, width * 0.8))
    for a, b in ((12, 2), (12, 22), (2, 12), (22, 12)):
        _line(canvas, color, width, X(a), Y(b), X(a + (2 if a == 2 else -2 if a == 22 else 0)), Y(b + (2 if b == 2 else -2 if b == 22 else 0)))


_DRAWERS = {
    "new_file": _draw_new_file,
    "file": _draw_file,
    "folder": _draw_folder,
    "open_folder": _draw_open_folder,
    "save": _draw_save,
    "save_as": _draw_save,
    "project": _draw_folder,
    "structure": _draw_structure,
    "line_numbers": _draw_line_numbers,
    "problems": _draw_problems,
    "terminal": _draw_terminal,
    "play": _draw_play,
    "stop": _draw_stop,
    "settings": _draw_settings,
    "gear": _draw_gear,
    "search": _draw_search,
    "close": _draw_close,
    "chevron_down": _draw_chevron_down,
    "chevron_right": _draw_chevron_right,
    "replace": _draw_replace,
}
