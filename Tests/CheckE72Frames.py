#!/usr/bin/env python3
"""Compare RGB565 shell exports to the E72 hardware crops and design coordinates."""
import json
from pathlib import Path
import sys

from PIL import Image, ImageChops, ImageStat

DESIGN = Path(__file__).resolve().parents[1] / "design"
LAYOUT = json.loads((DESIGN / "e72_theme_spec.json").read_text())["layout"]
# Exclude device text, process badges and application-specific artwork from palette tests.
REGIONS = {
    "Home": ("01_active_standby", [
        (5, 28, 10, 31), (38, 70, 42, 75), (280, 90, 308, 100),
        (120, 200, 156, 212), (244, 202, 254, 211), (135, 0, 152, 21)]),
    "Grid": ("02_main_menu_grid", [(6, y, 14, y+1) for y in (89, 104, 118, 133, 148)]),
    "List": ("05_main_menu_list", [(275, y, 295, y+1) for y in (29, 37, 45, 53, 60)]),
    "Settings": ("settings_01", [
        (280, 62, 300, 78), (73, 32, 100, 38), (220, 120, 250, 136)]),
}


def check(ok, message):
    if not ok:
        raise ValueError(message)


def compare(name, image, output):
    ref, regions = REGIONS[name]
    source = Image.open(DESIGN / "references/e72" / (ref + ".jpg")).convert("RGB")
    error = ImageChops.difference(image, source)
    error.save(output / (name + "-diff.png"))
    samples = []
    for rect in regions:
        actual, target = (ImageStat.Stat(im.crop(rect)).median for im in (image, source))
        delta = max(abs(a-b) for a, b in zip(actual, target))
        samples.append(dict(box=rect, rgb=actual, reference=target, max_delta=delta))
        # Two 5-bit steps allow for RGB565, the reconstructed theme and JPEG ringing.
        check(delta <= 16, f"{name} palette at {rect}: {actual} vs {target}")
    return dict(reference=ref, mean_absolute_channel_error=round(sum(ImageStat.Stat(error).mean)/3, 3),
                palette=samples)


def geometry(frames):
    home, grid, menu, settings, popup = (frames[k] for k in ("Home","Grid","List","Settings","Popup"))
    for y in LAYOUT["separators"] + [176]:
        check(all(home.getpixel((x,y)) == (231,227,231) for x in range(65,320,2)), f"separator {y}")
    check(home.getpixel((20,26)) == (255,255,255), "clock border")
    check(home.getpixel((31,64))[1] > 225 and home.getpixel((39,30))[1] > 200, "06:03 hands")
    check(home.getpixel((238,207)) == (115,105,115), "notification fill")
    check(any(r>170 and g<85 for r,g,b in grid.crop((29,39,53,56)).get_flattened_data()), "calendar numerals")
    for x in (120,200,280):
        check(grid.crop((x-38,201,x+38,215)).getextrema()[1][1] > 180, f"grid label at {x}")
    check(grid.crop((0,216,320,219)).getextrema()[1][1] < 150, "grid footer clearance")
    for im, x, y, w, h in ((grid,1,87,78,64), (menu,2,27,307,36), (settings,2,27,307,60)):
        for point in ((x+8,y),(x,y+9),(x+w-1,y+9),(x+8,y+h-1)):
            check(im.getpixel(point) == (41,40,41), f"selection rim {point}")
    for i in range(3):
        check(settings.getpixel((139,62+61*i)) == (115,105,115), f"value {i}")
    check(menu.crop((74,135,87,148)).getextrema()[1][1] > 150, "running indicator")
    x,y,w,h = LAYOUT["popup"]
    check(popup.getpixel((x+5,y)) == popup.getpixel((x+w-5,y+h-1)) == (255,255,255), "popup")
    check(popup.getpixel((263,72)) == (255,255,255) and popup.getpixel((263,193))[1] < 180,
          "popup scrollbar")


def main(output):
    frames, report = {}, {}
    for name in (*REGIONS, "Popup"):
        image = Image.open(output / (name + ".ppm")).convert("RGB")
        check(image.size == (320,240), f"{name} frame size")
        image.save(output / (name + ".png"))
        frames[name] = image
        if name in REGIONS:
            report[name] = compare(name, image, output)
            print(name, report[name]["mean_absolute_channel_error"],
                  "max palette delta", max(s["max_delta"] for s in report[name]["palette"]))
    geometry(frames)
    report["Popup"] = dict(reference="e72_theme_spec.json", geometry="passed")
    (output / "metrics.json").write_text(json.dumps(report,indent=2)+"\n")
    print("PASS five 320x240 frames, geometry and palette")


if __name__ == "__main__":
    main(Path(sys.argv[1] if len(sys.argv)>1 else "/tmp/e72_renders"))
