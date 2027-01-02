#!/usr/bin/env python3
"""Capture synthetic shell scenes or compare full RGB888 frames against E72 JPEGs."""
import argparse
import hashlib
import math
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[1]
SCREENS = {
    "CalendarAgenda": "cal_agenda",
    "CalendarDay": "cal_day",
    "CalendarWeek": "cal_week",
    "CalendarEvent": "cal_event",
    "Contacts": "contacts_01",
    "ContactsFiltered": "contacts_02",
    "EmailInbox": "email_inbox_01",
    "EmailFolders": "email_inbox_02",
    "EmailCompose": "email_compose",
    "SMS": "sms_01",
}


def capture(build, folder):
    """Reuse the host test's compiler flags, sanitizer settings and linked libraries."""
    folder.mkdir(parents=True, exist_ok=True)
    commands = subprocess.check_output(
        ["ninja", "-j4", "-t", "commands", "TestDesktopShell"], cwd=build, text=True)
    compile_cmd, link_cmd = [shlex.split(line) for line in commands.splitlines()
                             if "TestDesktopShell.cpp" in line]
    source = ROOT / "Tests/E72PimMailFrames.cpp"
    obj = folder / "frames.o"
    exe = folder / "frames"
    flags = compile_cmd[:compile_cmd.index("-MD")]
    subprocess.run([*flags, "-c", source, "-o", obj], cwd=build, check=True)
    start = link_cmd.index("&&") + 1
    link = link_cmd[start:link_cmd.index("&&", start)]
    link[link.index("-o") - 1] = obj
    link[link.index("-o") + 1] = exe
    subprocess.run(link, cwd=build, check=True)
    subprocess.run([exe, folder, folder.name], check=True)


def compare(reference, render, png):
    from PIL import Image, ImageChops
    if reference.size != (320, 240) or render.size != reference.size or render.mode != "RGB":
        raise ValueError("Expected two 320x240 RGB frames")
    diff = ImageChops.difference(reference, render)
    hist = diff.histogram()
    n = 320 * 240
    mae = sum((i % 256) * count for i, count in enumerate(hist)) / (3 * n)
    mse = sum((i % 256)**2 * count for i, count in enumerate(hist)) / (3 * n)
    psnr = 10 * math.log10(255**2 / mse) if mse else math.inf
    red, green, blue = diff.split()
    maximum = ImageChops.lighter(red, ImageChops.lighter(green, blue))
    close = sum(maximum.histogram()[:9])
    a, b = reference.tobytes(), render.tobytes()
    exact = sum(((a[i] ^ b[i]) & 248 | (a[i+1] ^ b[i+1]) & 252 |
                 (a[i+2] ^ b[i+2]) & 248) == 0 for i in range(0, len(a), 3))
    if png:
        panel = Image.new("RGB", (960, 240))
        panel.paste(reference, (0, 0))
        panel.paste(render, (320, 0))
        panel.paste(diff.point(lambda x: min(255, x * 4)), (640, 0))
        panel.save(png)
    return (f"{mae:.6f} | {math.sqrt(mse):.6f} | {psnr:.6f} | "
            f"{100 * close/n:.6f} | {100 * exact/n:.6f} | `{hashlib.sha256(b).hexdigest()}`")


def report(folder):
    from PIL import Image
    rows = ["| Screen | Render | MAE | RMSE | PSNR dB | Δ ≤ 8 % | Exact RGB565 % | RGB888 SHA-256 |",
            "|---|---|---:|---:|---:|---:|---:|---|"]
    for name, stem in SCREENS.items():
        ref = Image.open(ROOT / f"design/references/e72/{stem}.jpg").convert("RGB")
        for stage in ("before", "after"):
            path = folder / stage / f"{name}.ppm"
            png = folder / f"{name}_compare.png" if stage == "after" else None
            with Image.open(path) as image:
                metrics = compare(ref, image, png)
            rows.append(f"| {name} | {stage} | {metrics} |")
    table = "\n".join(rows) + "\n"
    (folder / "metrics.md").write_text(table, encoding="utf-8")
    print(table, end="")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--capture", choices=["before", "after"])
    parser.add_argument("--build", type=Path, default=ROOT / "build-host")
    parser.add_argument("--output", type=Path, default=Path("/tmp/e72_diff_pim"))
    args = parser.parse_args()
    if args.capture:
        capture(args.build.resolve(), args.output.resolve() / args.capture)
    else:
        report(args.output.resolve())
