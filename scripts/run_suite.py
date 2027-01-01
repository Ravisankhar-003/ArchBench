#!/usr/bin/env python3
"""
ArchBench v2.0 — Multi-Optimization Build, Run & Visualization Suite.

Compiles src/archbench.c at -O0, -O2, and -O3, runs each benchmark,
aggregates results into JSON and CSV, and generates high-resolution
matplotlib charts (if matplotlib is installed).
"""

from __future__ import annotations

import argparse
import csv
import json
import os
import platform
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src" / "archbench.c"
BUILD_DIR = ROOT / "build"
RESULTS_DIR = ROOT / "results"
CHARTS_DIR = RESULTS_DIR / "charts"

OPT_LEVELS = ["-O0", "-O2", "-O3"]


def find_compiler() -> str:
    for candidate in ("gcc", "clang"):
        path = shutil.which(candidate)
        if path:
            return path
    win_mingw = Path(r"C:\mingw64\bin\gcc.exe")
    if win_mingw.exists():
        return str(win_mingw)
    raise FileNotFoundError("No C compiler (gcc/clang) found in PATH or C:\\mingw64\\bin.")


def compile_target(compiler: str, opt: str, out_exe: Path) -> None:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    cmd = [
        compiler,
        "-std=c11",
        "-Wall",
        "-Wextra",
        "-Wpedantic",
        opt,
        f'-DOPT_LEVEL_STR="{opt}"',
        str(SRC),
        "-o",
        str(out_exe),
        "-lm",
    ]
    print(f"[build] {' '.join(cmd)}")
    subprocess.run(cmd, check=True)


def run_target(exe: Path, opt: str, quick: bool, trials: int | None, iters: int | None) -> dict:
    RESULTS_DIR.mkdir(parents=True, exist_ok=True)
    tag = opt.lstrip("-")
    json_out = RESULTS_DIR / f"archbench_{tag}.json"
    csv_out = RESULTS_DIR / f"archbench_{tag}.csv"

    cmd = [str(exe), "--out", str(json_out), "--csv", str(csv_out)]
    if quick:
        cmd.append("--quick")
    if trials is not None:
        cmd.extend(["--trials", str(trials)])
    if iters is not None:
        cmd.extend(["--iters", str(iters)])

    print(f"\n[run] {' '.join(cmd)}")
    subprocess.run(cmd, check=True)

    with json_out.open("r", encoding="utf-8") as f:
        return json.load(f)


def write_combined_outputs(runs: dict[str, dict]) -> Path:
    combined = {
        "schema_version": "2.0",
        "host": {
            "platform": platform.platform(),
            "machine": platform.machine(),
            "processor": platform.processor() or "unknown",
            "python": platform.python_version(),
        },
        "runs": runs,
    }
    out_json = RESULTS_DIR / "combined_results.json"
    with out_json.open("w", encoding="utf-8") as f:
        json.dump(combined, f, indent=2)

    out_csv = RESULTS_DIR / "combined_calling_conventions.csv"
    with out_csv.open("w", newline="", encoding="utf-8") as f:
        writer = csv.writer(f)
        writer.writerow([
            "opt_level", "category", "name", "size_bytes",
            "median_ns", "mean_ns", "stddev_ns", "min_ns", "max_ns",
            "p95_ns", "cv_pct", "median_cycles",
        ])
        for opt, payload in runs.items():
            for row in payload["calling_conventions"]:
                writer.writerow([
                    opt,
                    row["category"],
                    row["name"],
                    row["size_bytes"],
                    row["ns_per_op"]["median"],
                    row["ns_per_op"]["mean"],
                    row["ns_per_op"]["stddev"],
                    row["ns_per_op"]["min"],
                    row["ns_per_op"]["max"],
                    row["ns_per_op"]["p95"],
                    row["ns_per_op"]["cv_pct"],
                    row["cycles_per_op"]["median"],
                ])
    print(f"\n[save] Combined JSON -> {out_json}")
    print(f"[save] Combined CSV  -> {out_csv}")
    return out_json


def generate_charts(combined_path: Path) -> None:
    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        print("[plot] matplotlib not installed — skipping PNG chart generation.")
        return

    with combined_path.open("r", encoding="utf-8") as f:
        combined = json.load(f)

    runs = combined["runs"]
    CHARTS_DIR.mkdir(parents=True, exist_ok=True)
    plt.style.use("dark_background")

    primary_opt = "-O2" if "-O2" in runs else next(iter(runs.keys()))
    primary = runs[primary_opt]
    cpu_model = primary.get("meta", {}).get("cpu_model", "")
    cpu_suffix = f" · {cpu_model}" if cpu_model and cpu_model != "Unknown CPU" else ""

    sizes = [16, 64, 256, 1024, 4096]
    labels = ["16 B", "64 B", "256 B", "1 KB", "4 KB"]
    val_map = {r["name"]: r["ns_per_op"]["median"] for r in primary["calling_conventions"]}
    val_times = [
        val_map["struct_16B_value"],
        val_map["struct_64B_value"],
        val_map["struct_256B_value"],
        val_map["struct_1KB_value"],
        val_map["struct_4KB_value"],
    ]
    ptr_times = [
        val_map["struct_16B_ptr"],
        val_map["struct_64B_ptr"],
        val_map["struct_256B_ptr"],
        val_map["struct_1KB_ptr"],
        val_map["struct_4KB_ptr"],
    ]

    fig, ax = plt.subplots(figsize=(9, 5))
    x = range(len(sizes))
    width = 0.36
    ax.bar([i - width / 2 for i in x], val_times, width, label="Pass by Value (copy)", color="#38bdf8")
    ax.bar([i + width / 2 for i in x], ptr_times, width, label="Pass by Pointer (const T*)", color="#a855f7")
    ax.set_xticks(list(x))
    ax.set_xticklabels(labels)
    ax.set_ylabel("Median Latency (ns / call)")
    ax.set_xlabel("Struct Size")
    ax.set_title(f"True Struct Pass-by-Value vs. Pass-by-Pointer ({primary_opt})")
    fig.suptitle(cpu_model if cpu_suffix else "ArchBench v2.0", fontsize=8.5, color="#94a3b8", y=0.98)
    ax.legend()
    ax.grid(axis="y", alpha=0.2)
    fig.tight_layout(rect=[0, 0, 1, 0.94])
    fig.savefig(CHARTS_DIR / "struct_value_vs_ptr.png", dpi=150)
    plt.close(fig)

    fig, ax = plt.subplots(figsize=(9.5, 5))
    palette = {"-O0": "#f59e0b", "-O2": "#38bdf8", "-O3": "#34d399"}
    for opt, payload in runs.items():
        pts = payload["cache_latency"]
        xs = [p["size_kb"] for p in pts]
        ys = [p["median_ns"] for p in pts]
        ax.plot(xs, ys, marker="o", linewidth=2.2, label=opt, color=palette.get(opt, "#e2e8f0"))
    ax.set_xscale("log", base=2)
    ax.set_xlabel("Working Set Size (KB, log2 scale)")
    ax.set_ylabel("Median Pointer-Chase Latency (ns / hop)")
    ax.set_title("Cache Hierarchy Latency Sweep (L1 → L2 → L3 → DRAM)")
    fig.suptitle(cpu_model if cpu_suffix else "ArchBench v2.0", fontsize=8.5, color="#94a3b8", y=0.98)
    ax.legend()
    ax.grid(True, which="both", alpha=0.2)
    fig.tight_layout(rect=[0, 0, 1, 0.94])
    fig.savefig(CHARTS_DIR / "cache_latency_sweep.png", dpi=150)
    plt.close(fig)

    fig, ax = plt.subplots(figsize=(9, 5))
    st_pts = primary["stride_sweep"]
    st_labels = [f"{p['stride_bytes']} B" for p in st_pts]
    st_bw = [p["effective_bw_gbs"] for p in st_pts]
    bars = ax.bar(st_labels, st_bw, color="#22d3ee")
    ax.set_xlabel("Memory Access Stride (Bytes)")
    ax.set_ylabel("Effective Read Bandwidth (GB/s)")
    ax.set_title(f"Cache-Line Spatial Locality & Prefetcher Sensitivity ({primary_opt})")
    fig.suptitle(cpu_model if cpu_suffix else "ArchBench v2.0", fontsize=8.5, color="#94a3b8", y=0.98)
    ax.grid(axis="y", alpha=0.2)
    for bar, val in zip(bars, st_bw):
        ax.text(bar.get_x() + bar.get_width() / 2, val, f"{val:.2f}",
                ha="center", va="bottom", fontsize=9)
    fig.tight_layout(rect=[0, 0, 1, 0.94])
    fig.savefig(CHARTS_DIR / "stride_bandwidth.png", dpi=150)
    plt.close(fig)

    key_benches = [
        "scalar_by_value",
        "scalar_by_ptr",
        "array_bracket_param",
        "array_pointer_param",
        "struct_64B_value",
        "struct_1KB_value",
    ]
    opts = list(runs.keys())
    fig, ax = plt.subplots(figsize=(10.5, 5.2))
    n_opts = len(opts)
    bar_w = 0.75 / max(n_opts, 1)
    xs = list(range(len(key_benches)))
    for idx, opt in enumerate(opts):
        m = {r["name"]: r["ns_per_op"]["median"] for r in runs[opt]["calling_conventions"]}
        ys = [m.get(k, 0.0) for k in key_benches]
        offset = (idx - (n_opts - 1) / 2) * bar_w
        ax.bar([i + offset for i in xs], ys, bar_w, label=opt, color=palette.get(opt, "#94a3b8"))
    ax.set_xticks(xs)
    ax.set_xticklabels(key_benches, rotation=20, ha="right")
    ax.set_ylabel("Median Latency (ns / op)")
    ax.set_title("Calling Convention Latency Across Compiler Optimization Levels")
    fig.suptitle(cpu_model if cpu_suffix else "ArchBench v2.0", fontsize=8.5, color="#94a3b8", y=0.98)
    ax.legend()
    ax.grid(axis="y", alpha=0.2)
    fig.tight_layout(rect=[0, 0, 1, 0.94])
    fig.savefig(CHARTS_DIR / "opt_level_comparison.png", dpi=150)
    plt.close(fig)

    print(f"[plot] Generated 4 charts in {CHARTS_DIR}")


def embed_snapshot_in_dashboard(combined_path: Path) -> None:
    dash = ROOT / "dashboard" / "index.html"
    if not dash.exists():
        return
    with combined_path.open("r", encoding="utf-8") as f:
        payload = json.dumps(json.load(f))
    marker_start = "/*__ARCHBENCH_DATA_START__*/"
    marker_end = "/*__ARCHBENCH_DATA_END__*/"
    html = dash.read_text(encoding="utf-8")
    if marker_start in html and marker_end in html:
        pre, rest = html.split(marker_start, 1)
        _, post = rest.split(marker_end, 1)
        updated = f"{pre}{marker_start}const EMBEDDED_DATA = {payload};{marker_end}{post}"
        dash.write_text(updated, encoding="utf-8")
        print(f"[dash] Embedded latest benchmark snapshot into {dash}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Build, run, and plot ArchBench v2.0.")
    parser.add_argument("--quick", action="store_true", help="Use fast smoke-test settings.")
    parser.add_argument("--trials", type=int, default=None, help="Override trial count.")
    parser.add_argument("--iters", type=int, default=None, help="Override base iterations.")
    parser.add_argument("--no-plots", action="store_true", help="Skip chart generation.")
    parser.add_argument("--clean", action="store_true", help="Remove temporary build/ and per-opt files after run.")
    args = parser.parse_args()

    compiler = find_compiler()
    print(f"Using compiler: {compiler}")

    exe_ext = ".exe" if os.name == "nt" else ""
    runs: dict[str, dict] = {}
    for opt in OPT_LEVELS:
        exe = BUILD_DIR / f"archbench_{opt.lstrip('-')}{exe_ext}"
        compile_target(compiler, opt, exe)
        runs[opt] = run_target(exe, opt, args.quick, args.trials, args.iters)

    combined_path = write_combined_outputs(runs)
    embed_snapshot_in_dashboard(combined_path)
    if not args.no_plots:
        generate_charts(combined_path)

    if args.clean:
        shutil.rmtree(BUILD_DIR, ignore_errors=True)
        for opt in OPT_LEVELS:
            tag = opt.lstrip("-")
            for ext in ("json", "csv"):
                p = RESULTS_DIR / f"archbench_{tag}.{ext}"
                if p.exists():
                    p.unlink()
        print("[clean] Removed temporary build/ and per-opt JSON/CSV files.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
