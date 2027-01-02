#!/usr/bin/env python3
"""E72 Maps / BookReader / FileManager 1:1 Byte-Diff Harness & 3-Panel PNG Generator."""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import re
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

REPO_ROOT = Path(__file__).resolve().parents[1]
REF_DIR = REPO_ROOT / "design" / "references" / "e72"
BUILD_DIR = REPO_ROOT / "build-host"
DEFAULT_OUT = Path("/tmp/e72_diff_maps")

SCREENS: list[tuple[str, str]] = [
    ("Maps", "maps_01.jpg"),
    ("MapsRoute", "maps_route.jpg"),
    ("MapsCompass", "maps_compass.jpg"),
    ("BookReader", "pdf_01.jpg"),
    ("FileManager", "gallery_01.jpg"),
]

DUMPER_CPP = r"""
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include "gbx/Api/Graphics/E72Renderer.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

using namespace gbx::apps::desktop_shell;
using R = gbx::api::graphics::e72::E72Renderer;

static DesktopShell g_shell{};
static std::array<std::uint16_t, 320 * 240> g_fb{};
static std::uint64_t g_now = 1000ULL;

static void Press(ShellKey key, char ascii = '\0')
{
    g_now += 200ULL;
    g_shell.HandleInput({key, ascii, true}, g_now);
}

static void Dump(const char* dir, const char* name)
{
    g_shell.Tick(g_now + 200ULL);
    g_shell.Render(g_fb);
    std::array<char, 512> path{};
    std::snprintf(path.data(), path.size(), "%s/%s.ppm", dir, name);
    std::FILE* fp = std::fopen(path.data(), "wb");
    if (!fp)
    {
        std::fprintf(stderr, "Failed to open %s\n", path.data());
        std::exit(1);
    }
    std::fprintf(fp, "P6\n320 240\n255\n");
    for (std::uint16_t w : g_fb)
    {
        const auto c = R::C565(w);
        const std::array<unsigned char, 3> rgb{c.r8(), c.g8(), c.b8()};
        std::fwrite(rgb.data(), 1U, 3U, fp);
    }
    std::fclose(fp);
}

int main(int argc, char** argv)
{
    const char* outDir = (argc > 1) ? argv[1] : "/tmp/e72_diff_maps/after";
    LiveWallClockSnapshot clk{};
    clk.year = 2009;
    clk.month = 11;
    clk.day = 27;
    clk.weekday = 5;
    clk.hour = 10;
    clk.minute = 35;
    clk.synced = true;
    g_shell.SetLiveWallClock(clk);
    g_shell.SetBatteryState(100, false);
    g_shell.SetThemeEffectsEnabled(true);

    // 1. Offline Maps (Map tab)
    g_shell.OpenApp(ActiveAppId::OfflineMaps, g_now += 200ULL);
    Dump(outDir, "Maps");

    // 2. Offline Maps (Route tab)
    Press(ShellKey::Tab);
    Dump(outDir, "MapsRoute");

    // 3. Offline Maps (Compass / GPS tab)
    Press(ShellKey::Tab);
    Press(ShellKey::Tab);
    Dump(outDir, "MapsCompass");

    // 4. BookReader (Paper reading tab)
    g_shell.OpenApp(ActiveAppId::BookReader, g_now += 200ULL);
    Press(ShellKey::Tab);
    Dump(outDir, "BookReader");

    // 5. FileManager (Browse tab)
    g_shell.OpenApp(ActiveAppId::FileManager, g_now += 200ULL);
    Press(ShellKey::Enter);
    Dump(outDir, "FileManager");

    return 0;
}
"""


def _extract_test_desktop_shell_flags(build_dir: Path) -> tuple[list[str], list[str], str]:
    ninja_text = (build_dir / "build.ninja").read_text(encoding="utf-8")
    obj_match = re.search(
        r"build CMakeFiles/TestDesktopShell\.dir/Tests/TestDesktopShell\.cpp\.o:.*?\n(.*?)(?:\n\n|\Z)",
        ninja_text,
        re.S,
    )
    link_match = re.search(
        r"build TestDesktopShell:.*?\n(.*?)(?:\n\n|\Z)",
        ninja_text,
        re.S,
    )
    if not obj_match or not link_match:
        raise RuntimeError("Could not locate TestDesktopShell rules in build-host/build.ninja")

    obj_block = obj_match.group(1)
    link_block = link_match.group(1)

    def _get_var(block: str, name: str) -> str:
        m = re.search(rf"^\s*{name}\s*=\s*(.+)$", block, re.M)
        return m.group(1).strip() if m else ""

    cxx_flags = _get_var(obj_block, "FLAGS").split()
    includes = _get_var(obj_block, "INCLUDES").split()
    defines = _get_var(obj_block, "DEFINES").split()
    link_flags = _get_var(link_block, "LINK_FLAGS").split()
    link_libs = _get_var(link_block, "LINK_LIBRARIES").split()
    compiler = "c++"
    m_cc = re.search(r"rule CXX_COMPILER__TestDesktopShell.*?\n\s*command\s*=\s*(\S+)", ninja_text, re.S)
    if m_cc:
        compiler = m_cc.group(1)
    return cxx_flags + defines + includes, link_flags + link_libs, compiler


def render_scenes(out_dir: Path, build_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    src_path = out_dir.parent / "dump_e72_maps_reader.cpp"
    bin_path = out_dir.parent / "dump_e72_maps_reader"
    src_path.write_text(DUMPER_CPP, encoding="utf-8")

    compile_flags, link_flags, compiler = _extract_test_desktop_shell_flags(build_dir)
    cmd = [compiler, *compile_flags, str(src_path), "-o", str(bin_path), *link_flags]
    subprocess.run(cmd, cwd=build_dir, check=True)
    subprocess.run([str(bin_path), str(out_dir)], check=True)


def rgb888_to_rgb565(arr: np.ndarray) -> np.ndarray:
    r = (arr[:, :, 0].astype(np.uint16) >> 3) << 11
    g = (arr[:, :, 1].astype(np.uint16) >> 2) << 5
    b = arr[:, :, 2].astype(np.uint16) >> 3
    return r | g | b


def make_heatmap(diff_abs: np.ndarray) -> np.ndarray:
    amp = np.clip(diff_abs.astype(np.float32) * 4.0, 0.0, 255.0)
    mag = np.max(amp, axis=2)
    heat = np.zeros_like(diff_abs, dtype=np.uint8)
    # Dark blue -> cyan -> yellow -> red heatmap
    heat[:, :, 0] = np.clip(mag * 1.4, 0, 255).astype(np.uint8)
    heat[:, :, 1] = np.clip(np.where(mag < 128, mag * 1.5, (255 - mag) * 2.0), 0, 255).astype(np.uint8)
    heat[:, :, 2] = np.clip(np.where(mag < 128, 40 + (128 - mag), 0), 0, 255).astype(np.uint8)
    return heat


def evaluate_screen(name: str, ref_file: str, phase_dir: Path) -> dict[str, object]:
    ppm_path = phase_dir / f"{name}.ppm"
    ref_path = REF_DIR / ref_file
    if not ppm_path.exists():
        raise FileNotFoundError(f"Missing rendered PPM: {ppm_path}")

    ref_img = Image.open(ref_path).convert("RGB").resize((320, 240))
    ren_img = Image.open(ppm_path).convert("RGB")
    if ren_img.size != (320, 240):
        raise ValueError(f"{name}: expected 320x240, got {ren_img.size}")

    ref_arr = np.asarray(ref_img, dtype=np.int16)
    ren_arr = np.asarray(ren_img, dtype=np.int16)
    diff = np.abs(ren_arr - ref_arr)

    mae = float(np.mean(diff))
    mse = float(np.mean(diff.astype(np.float64) ** 2))
    rmse = math.sqrt(mse)
    psnr = 99.99 if mse == 0.0 else 10.0 * math.log10((255.0 * 255.0) / mse)
    within8 = float(np.mean(np.max(diff, axis=2) <= 8) * 100.0)
    exact565 = float(
        np.mean(rgb888_to_rgb565(ref_arr.astype(np.uint8)) == rgb888_to_rgb565(ren_arr.astype(np.uint8)))
        * 100.0
    )
    sha256 = hashlib.sha256(ppm_path.read_bytes()).hexdigest()

    # Build 3-panel comparison PNG with header strip
    heat_img = Image.fromarray(make_heatmap(diff.astype(np.uint8)), mode="RGB")
    panel = Image.new("RGB", (320 * 3 + 8, 240 + 22), (24, 24, 28))
    panel.paste(ref_img, (0, 22))
    panel.paste(ren_img, (324, 22))
    panel.paste(heat_img, (648, 22))
    draw = ImageDraw.Draw(panel)
    draw.text((6, 5), f"Ref: {ref_file}", fill=(230, 230, 230))
    draw.text((330, 5), f"Gearbox6: {name}", fill=(180, 240, 180))
    draw.text(
        (654, 5),
        f"4x Diff | MAE={mae:.2f} RMSE={rmse:.2f} PSNR={psnr:.2f}dB",
        fill=(255, 200, 140),
    )
    compare_path = phase_dir / f"{name}_compare.png"
    panel.save(compare_path)

    return {
        "screen": name,
        "reference": ref_file,
        "mae": round(mae, 3),
        "rmse": round(rmse, 3),
        "psnr_db": round(psnr, 2),
        "within_delta_8_pct": round(within8, 2),
        "exact_rgb565_pct": round(exact565, 2),
        "sha256": sha256,
        "compare_png": str(compare_path),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="E72 Maps/Reader/Files 1:1 Byte-Diff Harness")
    parser.add_argument("--phase", default="after", choices=["before", "after"])
    parser.add_argument("--out-root", type=Path, default=DEFAULT_OUT)
    parser.add_argument("--build-dir", type=Path, default=BUILD_DIR)
    parser.add_argument("--no-render", action="store_true")
    parser.add_argument("--compare-before", action="store_true")
    args = parser.parse_args()

    phase_dir = args.out_root / args.phase
    if not args.no_render:
        render_scenes(phase_dir, args.build_dir)

    results = [evaluate_screen(name, ref, phase_dir) for name, ref in SCREENS]
    (phase_dir / "metrics.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")

    print(f"\n=== E72 Byte-Diff Metrics ({args.phase}) ===")
    print(f"{'Screen':<13} {'MAE':>7} {'RMSE':>7} {'PSNR':>7} {'<=8%':>7} {'565%':>7}  SHA-256 (16)")
    for r in results:
        print(
            f"{r['screen']:<13} {r['mae']:7.3f} {r['rmse']:7.3f} {r['psnr_db']:7.2f} "
            f"{r['within_delta_8_pct']:7.2f} {r['exact_rgb565_pct']:7.2f}  {str(r['sha256'])[:16]}"
        )

    before_json = args.out_root / "before" / "metrics.json"
    if args.compare_before and args.phase == "after" and before_json.exists():
        before_map = {e["screen"]: e for e in json.loads(before_json.read_text(encoding="utf-8"))}
        print("\n=== Before vs After Delta ===")
        print(f"{'Screen':<13} {'MAE B->A':>16} {'RMSE B->A':>16} {'PSNR B->A':>16} {'<=8% B->A':>16}")
        for r in results:
            b = before_map.get(r["screen"])
            if not b:
                continue
            print(
                f"{r['screen']:<13} {b['mae']:6.2f}->{r['mae']:6.2f}   "
                f"{b['rmse']:6.2f}->{r['rmse']:6.2f}   "
                f"{b['psnr_db']:5.2f}->{r['psnr_db']:5.2f}   "
                f"{b['within_delta_8_pct']:5.2f}->{r['within_delta_8_pct']:5.2f}"
            )
    return 0


if __name__ == "__main__":
    sys.exit(main())
