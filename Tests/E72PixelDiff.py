#!/usr/bin/env python3
"""Compare untouched 320x240 P6 shell exports with the E72 JPEGs using Pillow."""

import argparse
import hashlib
import json
import math
from pathlib import Path

from PIL import Image, ImageChops, __version__ as PILLOW_VERSION

REFERENCES = Path(__file__).resolve().parents[1] / "design/references/e72"
SCREENS = {
    "Home": "01_active_standby.jpg",
    "Grid": "02_main_menu_grid.jpg",
    "List": "05_main_menu_list.jpg",
    "Settings": "settings_01.jpg",
}
SIZE = (320, 240)
PIXELS = SIZE[0] * SIZE[1]


def read_rgb(path):
    with Image.open(path) as image:
        if image.size != SIZE:
            raise ValueError(f"{path} has size {image.size}, expected {SIZE}")
        return image.convert("RGB")


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def measure(reference, frame, difference):
    data = difference.tobytes()
    squared = sum(v * v for v in data)
    rmse = math.sqrt(squared / len(data))
    chrome = data[:23 * 320 * 3] + data[216 * 320 * 3:]
    within = exact = equal565 = 0
    for ref, rgb in zip(reference.get_flattened_data(), frame.get_flattened_data(), strict=True):
        # Compare the high 5/6/5 bits of both pixels, before RGB888 expansion.
        equal565 += (ref[0] >> 3, ref[1] >> 2, ref[2] >> 3) == (
            rgb[0] >> 3, rgb[1] >> 2, rgb[2] >> 3)
        exact += ref == rgb
        within += max(abs(x - y) for x, y in zip(ref, rgb)) <= 8
    return {
        "different_bytes": len(data) - data.count(0),
        "different_pixels": PIXELS - exact,
        "absolute_sum": sum(data),
        "squared_sum": squared,
        "mae": sum(data) / len(data),
        "rmse": rmse,
        "psnr_db": 20 * math.log10(255 / rmse) if rmse else "inf",
        "within_8_pixels": within,
        "within_8_pct": 100 * within / PIXELS,
        "equal565_pixels": equal565,
        "equal565_pct": 100 * equal565 / PIXELS,
        "chrome_mae": sum(chrome) / len(chrome),
        "rgb_sha256": hashlib.sha256(frame.tobytes()).hexdigest(),
    }


def compare(name, reference, before, after):
    results = {}
    for stage, folder in (("Before", before), ("After", after)):
        source = folder / f"{name}.ppm"
        with source.open("rb") as stream:
            if stream.read(2) != b"P6":
                raise ValueError(f"{source} is not a P6 framebuffer export")
        frame = read_rgb(source)
        difference = ImageChops.difference(reference, frame)
        results[stage] = measure(reference, frame, difference)
        results[stage]["ppm_sha256"] = sha256(source)
        if stage == "After":
            panels = Image.new("RGB", (960, 240))
            panels.paste(reference, (0, 0))
            panels.paste(frame, (320, 0))
            panels.paste(difference.point(lambda v: min(255, 4 * v)), (640, 0))
            panels.save(after / f"{name}_compare.png")
    return results


def markdown(results):
    yield "| Screen | Stage | Unequal bytes | MAE | RMSE | PSNR dB | Within 8 % | Exact RGB565 % | Chrome MAE | PPM SHA-256 |"
    yield "|---|---|---:|---:|---:|---:|---:|---:|---:|---|"
    for name, stages in results.items():
        for stage, m in stages.items():
            psnr = m["psnr_db"]
            if isinstance(psnr, float):
                psnr = f"{psnr:.6f}"
            yield (f"| {name} | {stage} | {m['different_bytes']} | {m['mae']:.6f} | "
                   f"{m['rmse']:.6f} | {psnr} | {m['within_8_pct']:.6f} | "
                   f"{m['equal565_pct']:.6f} | {m['chrome_mae']:.6f} | `{m['ppm_sha256']}` |")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("after", type=Path, nargs="?", default=Path("/tmp/e72_diff_core/after"))
    parser.add_argument("--before", type=Path, help="Defaults to the sibling before directory")
    args = parser.parse_args()
    before = args.before or args.after.parent / "before"
    if before.resolve() == args.after.resolve():
        parser.error("Provide distinct before and after directories")
    results = {}
    for name, filename in SCREENS.items():
        results[name] = compare(name, read_rgb(REFERENCES / filename), before, args.after)
    report = {"pillow": PILLOW_VERSION, "screens": results,
              "reference_sha256": {n: sha256(REFERENCES / f) for n, f in SCREENS.items()}}
    (args.after / "pixel_diff.json").write_text(json.dumps(report, indent=2) + "\n")
    table = "\n".join(markdown(results)) + "\n"
    (args.after / "pixel_diff.md").write_text(table)
    print(table, end="")


if __name__ == "__main__":
    main()
