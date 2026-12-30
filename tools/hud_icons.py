#!/usr/bin/env python3
"""Draws the pictures of the new in-game interface (data/engine/OpenEmery/UI/Hud).

    python3 -I tools/hud_icons.py

Icons are white, the page colours them. A livery is a strip as high as the title band (51) and wider
than any panel. Everything is drawn at twice its size. Needs rsvg-convert (librsvg).
"""
import pathlib
import subprocess

OUT = pathlib.Path(__file__).resolve().parent.parent / "data/engine/OpenEmery/UI/Hud"
ICONS = {  # on a 24 grid
    "pause": "M6 5h4v14H6zM14 5h4v14h-4z",
    "play": "M7 4l13 8-13 8z",
    "fast": "M3 5l9 7-9 7zM12 5l9 7-9 7z",
    "fastest": "M1 6l7 6-7 6zM8 6l7 6-7 6zM15 6l7 6-7 6z",
    "coin": "M12 2a10 10 0 1 0 0 20 10 10 0 0 0 0-20zm0 3.500a6.500 6.500 0 1 1 0 13 6.500 6.500 0 0 1 0-13zM10.500 8h3v8h-3z",
    "clock": "M12 2a10 10 0 1 0 0 20 10 10 0 0 0 0-20zm-1.200 4h2.400v5.500l4 2.500-1.300 2-5.100-3.200z",
    "hurt": "M4 13a2.700 2.700 0 1 0 0-.1zM10 10h10a2 2 0 0 1 2 2v3H10zM2 17h20v2H2z",
    "star": "M12 2l3 6.700 7 .7-5.300 4.700 1.600 7L12 17.400 5.700 21.100l1.600-7L2 9.400l7-.7z",
    "fire": "M12 2c1 4 6 6 6 12a6 6 0 0 1-12 0c0-3 2-4 2-7 2 1 3 2 3 4 1-2 2-5 1-9z",
    "people": "M12 3a4 4 0 1 0 .1 0zM4 21c0-5 3-8 8-8s8 3 8 8z",
    "truck": "M2 6h12v10H2zM15 9h4l3 4v3h-7zM6 15a2.500 2.500 0 1 0 .1 0zM18 15a2.500 2.500 0 1 0 .1 0z",
    "down": "M4 8h16l-8 9z",
    "up": "M4 16h16l-8-9z",
}
# background, colour of the chequer's other squares
LIVERIES = {"fire": ("#d63a2b", "#f7c600"), "police": ("#1f63b0", "#f7c600"), "medic": ("#f28a1e", "#ffffff"),
            "tec": ("#6a63d6", "#ffffff")}


def draw(name, svg, width, height):
    subprocess.run(["rsvg-convert", "-w", str(width), "-h", str(height), "-o", OUT / f"{name}.png"],
                   input=svg.encode(), check=True)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    for name, path in ICONS.items():
        draw(name, f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><path fill="#fff" '
                   f'fill-rule="evenodd" d="{path}"/></svg>', 48, 48)
    squares = "".join(f"M{x + 14} 41h14v5h-14zM{x} 46h14v5h-14z" for x in range(0, 1120, 28))
    for name, (ground, square) in LIVERIES.items():
        draw(f"livery_{name}", f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1120 51" '
             f'shape-rendering="crispEdges"><path fill="{ground}" d="M0 0h1120v51H0z"/>'
             f'<path fill="{square}" d="{squares}"/></svg>', 2240, 102)


if __name__ == "__main__":
    main()
