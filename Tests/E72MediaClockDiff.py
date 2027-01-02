#!/usr/bin/env python3
"""Nokia E72 1:1 Byte/Pixel-Diff Harness for Media, Equaliser, Clock, Calculator, Converter."""

import hashlib
import json
import math
import os
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

REPO_ROOT = Path(__file__).resolve().parent.parent
REF_DIR = REPO_ROOT / "design" / "references" / "e72"

SCREENS = [
    ("MusicLibrary", "music_01.jpg"),
    ("MusicNowPlaying", "music_02.jpg"),
    ("MusicEQ", "music_eq.jpg"),
    ("Clock", "clock_01.jpg"),
    ("Calculator", "calc_01.jpg"),
    ("Converter", "converter_01.jpg"),
]


def to_rgb565(arr: np.ndarray) -> np.ndarray:
    r = (arr[:, :, 0].astype(np.uint16) >> 3) << 11
    g = (arr[:, :, 1].astype(np.uint16) >> 2) << 5
    b = arr[:, :, 2].astype(np.uint16) >> 3
    return r | g | b


def make_heatmap(diff_abs: np.ndarray) -> np.ndarray:
    mag = np.clip(diff_abs.mean(axis=2) * 4.0, 0.0, 255.0)
    out = np.zeros_like(diff_abs, dtype=np.uint8)
    # Dark blue -> cyan -> yellow -> red heatmap for 4x amplified error
    out[:, :, 0] = np.clip((mag - 64.0) * 2.0, 0.0, 255.0).astype(np.uint8)
    out[:, :, 1] = np.clip(255.0 - np.abs(mag - 128.0) * 2.0, 0.0, 255.0).astype(np.uint8)
    out[:, :, 2] = np.clip((128.0 - mag) * 2.0, 0.0, 255.0).astype(np.uint8)
    zero_mask = mag < 1.0
    out[zero_mask] = (12, 16, 24)
    return out


def compute_metrics(ref_path: Path, ppm_path: Path) -> tuple[dict, np.ndarray, np.ndarray, np.ndarray]:
    ref_img = Image.open(ref_path).convert("RGB").resize((320, 240), Image.Resampling.BILINEAR)
    ren_img = Image.open(ppm_path).convert("RGB")
    ref = np.asarray(ref_img, dtype=np.float32)
    ren = np.asarray(ren_img, dtype=np.float32)
    diff = np.abs(ref - ren)
    mae = float(diff.mean())
    mse = float(np.mean((ref - ren) ** 2))
    rmse = math.sqrt(mse)
    psnr = 99.99 if mse == 0.0 else 10.0 * math.log10((255.0 * 255.0) / mse)
    max_ch_diff = diff.max(axis=2)
    pct_within_8 = float(np.mean(max_ch_diff <= 8.0) * 100.0)
    ref565 = to_rgb565(ref.astype(np.uint8))
    ren565 = to_rgb565(ren.astype(np.uint8))
    pct_exact_565 = float(np.mean(ref565 == ren565) * 100.0)
    sha256 = hashlib.sha256(ppm_path.read_bytes()).hexdigest()[:16]
    metrics = {
        "mae": round(mae, 3),
        "rmse": round(rmse, 3),
        "psnr_db": round(psnr, 2),
        "pct_within_8": round(pct_within_8, 2),
        "pct_exact_565": round(pct_exact_565, 2),
        "sha256": sha256,
    }
    return metrics, ref.astype(np.uint8), ren.astype(np.uint8), make_heatmap(diff)


def save_compare_png(out_png: Path, name: str, ref_u8: np.ndarray, ren_u8: np.ndarray, heat_u8: np.ndarray, metrics: dict) -> None:
    hdr_h = 24
    canvas = Image.new("RGB", (320 * 3, 240 + hdr_h), (24, 26, 30))
    canvas.paste(Image.fromarray(ref_u8), (0, hdr_h))
    canvas.paste(Image.fromarray(ren_u8), (320, hdr_h))
    canvas.paste(Image.fromarray(heat_u8), (640, hdr_h))
    draw = ImageDraw.Draw(canvas)
    draw.text((8, 6), f"Real E72 Ref: {name}", fill=(235, 235, 235))
    draw.text((328, 6), f"Gearbox6 Render (SHA {metrics['sha256'][:8]})", fill=(235, 235, 235))
    draw.text(
        (648, 6),
        f"4x Diff | MAE {metrics['mae']:.2f} | PSNR {metrics['psnr_db']:.2f}dB | <=8: {metrics['pct_within_8']:.1f}%",
        fill=(255, 220, 120),
    )
    canvas.save(out_png)


def run_stage(stage_dir: Path) -> dict:
    results = {}
    print(f"\n=== E72 Media/Clock/Calc Byte-Diff: {stage_dir} ===")
    print(f"{'Screen':<18} {'Ref':<18} {'MAE':>7} {'RMSE':>7} {'PSNR':>7} {'<=8%':>7} {'565%':>7} {'SHA256':<16}")
    print("-" * 95)
    for name, ref_file in SCREENS:
        ppm_path = stage_dir / f"{name}.ppm"
        ref_path = REF_DIR / ref_file
        if not ppm_path.exists():
            print(f"{name:<18} MISSING {ppm_path}")
            continue
        m, ref_u8, ren_u8, heat_u8 = compute_metrics(ref_path, ppm_path)
        results[name] = m
        save_compare_png(stage_dir / f"{name}_compare.png", name, ref_u8, ren_u8, heat_u8, m)
        print(
            f"{name:<18} {ref_file:<18} {m['mae']:7.2f} {m['rmse']:7.2f} {m['psnr_db']:7.2f} "
            f"{m['pct_within_8']:6.2f}% {m['pct_exact_565']:6.2f}% {m['sha256']}"
        )
    (stage_dir / "metrics.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    return results


def main() -> int:
    if len(sys.argv) < 2:
        print("Usage: E72MediaClockDiff.py <stage_dir> [before_dir]")
        return 1
    stage_dir = Path(sys.argv[1])
    after = run_stage(stage_dir)
    if len(sys.argv) >= 3:
        before_json = Path(sys.argv[2]) / "metrics.json"
        if before_json.exists():
            before = json.loads(before_json.read_text(encoding="utf-8"))
            print("\n=== BEFORE vs AFTER SUMMARY ===")
            print(f"{'Screen':<18} {'MAE B->A':>16} {'PSNR B->A':>16} {'<=8% B->A':>16}")
            print("-" * 70)
            for name, _ in SCREENS:
                if name in before and name in after:
                    b, a = before[name], after[name]
                    print(
                        f"{name:<18} {b['mae']:6.2f} -> {a['mae']:6.2f} "
                        f"{b['psnr_db']:6.2f} -> {a['psnr_db']:6.2f} "
                        f"{b['pct_within_8']:5.1f}% -> {a['pct_within_8']:5.1f}%"
                    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
