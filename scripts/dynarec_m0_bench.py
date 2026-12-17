#!/usr/bin/env python3
"""
86Box x86-64 Dynarec M0 Baseline Measurement, Profiling & Regression Runner.

Runs:
  1. ctest regression gate (timing models + CPU unit tests + dynarec-validate)
  2. Hardware PMU perf stat sweep on build-perf (Release, -fno-omit-frame-pointer -g, CODEGEN_PROFILE=OFF)
  3. Internal CODEGEN_PROFILE counter sweep on build-profile (CODEGEN_PROFILE=ON)
  4. Writes <tag>_perf.csv, <tag>_profile.csv, and <tag>_report.md.
"""
import argparse
import csv
import os
import re
import statistics
import subprocess
import sys
from datetime import datetime
from pathlib import Path

WORKLOADS = [
    "int_branchy",
    "int_indirect",
    "fpu_ftol_3d",
    "mmx_3dnow",
    "smc_heavy",
    "mem_paging",
]

CORE_EVENTS = [
    "cycles:u",
    "instructions:u",
    "branches:u",
    "branch-misses:u",
    "ex_ret_brn_ind_misp:u",
]

CACHE_EVENTS = [
    "L1-icache-load-misses:u",
    "L1-dcache-load-misses:u",
    "dTLB-load-misses:u",
    "iTLB-load-misses:u",
]

OPCACHE_EVENTS_AMD = [
    "op_cache_hit_miss.op_cache_hit:u",
    "op_cache_hit_miss.op_cache_miss:u",
]

OPCACHE_EVENTS_INTEL = [
    "idq.dsb_uops:u",
    "idq.mite_uops:u",
]


def run_cmd(cmd, cwd=None, check=True):
    return subprocess.run(cmd, cwd=cwd, text=True, capture_output=True, check=check)


def probe_perf_events(events):
    """Return subset of events supported by host perf stat."""
    supported = []
    for ev in events:
        res = subprocess.run(
            ["perf", "stat", "-x,", "-e", ev, "--", "true"],
            text=True,
            capture_output=True,
        )
        if res.returncode == 0 and "<not supported>" not in res.stderr:
            supported.append(ev)
    return supported


def parse_perf_csv(stderr_text):
    """Parse `perf stat -x,` output into {event_name: float_value}."""
    counts = {}
    for line in stderr_text.splitlines():
        parts = line.strip().split(",")
        if len(parts) < 3:
            continue
        raw_val, _, ev_name = parts[0], parts[1], parts[2]
        if not ev_name:
            continue
        if raw_val in ("<not supported>", "<not counted>", ""):
            counts[ev_name] = None
            continue
        try:
            counts[ev_name] = float(raw_val)
        except ValueError:
            counts[ev_name] = None
    return counts


def parse_workload_line(stdout_text):
    m = re.search(
        r"WORKLOAD=(\S+)\s+category=(\S+)\s+iters=(\d+)\s+wall_s=([\d.]+)\s+"
        r"guest_cycles=(\d+)\s+Mcyc_s=([\d.]+)\s+checksum=(0x[0-9a-fA-F]+)",
        stdout_text,
    )
    if not m:
        raise RuntimeError(f"Failed to parse dynarec_bench output:\n{stdout_text}")
    return {
        "workload": m.group(1),
        "category": m.group(2),
        "iters": int(m.group(3)),
        "wall_s": float(m.group(4)),
        "guest_cycles": int(m.group(5)),
        "mcyc_s": float(m.group(6)),
        "checksum": m.group(7),
    }


def run_perf_group(bench_bin, workload, scale, events, runs):
    """Run workload `runs` times under `perf stat -x,` and return median metrics."""
    if not events:
        return {}, None
    ev_arg = ",".join(events)
    all_counts = {ev: [] for ev in events}
    bench_runs = []

    for _ in range(runs):
        cmd = [
            "perf",
            "stat",
            "-x,",
            "-e",
            ev_arg,
            "--",
            str(bench_bin),
            "--workload",
            workload,
            "--scale",
            str(scale),
        ]
        res = run_cmd(cmd)
        bench_info = parse_workload_line(res.stdout)
        bench_runs.append(bench_info)
        parsed = parse_perf_csv(res.stderr)
        for ev in events:
            val = parsed.get(ev)
            if val is not None:
                all_counts[ev].append(val)

    medians = {}
    for ev in events:
        vals = all_counts[ev]
        medians[ev] = statistics.median(vals) if vals else 0.0

    # Checksum consistency check across runs
    checksums = {r["checksum"] for r in bench_runs}
    if len(checksums) != 1:
        raise RuntimeError(f"Non-deterministic checksum for {workload}: {checksums}")

    median_bench = dict(bench_runs[0])
    median_bench["wall_s"] = statistics.median(r["wall_s"] for r in bench_runs)
    median_bench["mcyc_s"] = (median_bench["guest_cycles"] / 1e6) / median_bench["wall_s"]
    return medians, median_bench


def get_host_info(repo_root):
    git_head = run_cmd(["git", "rev-parse", "--short", "HEAD"], cwd=repo_root).stdout.strip()
    git_branch = run_cmd(["git", "rev-parse", "--abbrev-ref", "HEAD"], cwd=repo_root).stdout.strip()
    cpu_model = "unknown"
    try:
        with open("/proc/cpuinfo", "r", encoding="utf-8") as f:
            for line in f:
                if line.startswith("model name"):
                    cpu_model = line.split(":", 1)[1].strip()
                    break
    except OSError:
        pass
    kernel = run_cmd(["uname", "-srm"]).stdout.strip()
    gcc_ver = run_cmd(["gcc", "--version"]).stdout.splitlines()[0].strip()
    return {
        "git_head": git_head,
        "git_branch": git_branch,
        "cpu_model": cpu_model,
        "kernel": kernel,
        "compiler": gcc_ver,
    }


def main():
    ap = argparse.ArgumentParser(description="86Box x86-64 Dynarec M0 Benchmark & Regression Runner")
    ap.add_argument("--tag", default="m0_baseline", help="Output filename prefix tag")
    ap.add_argument("--out-dir", default="doc/dynarec_perf", help="Output directory for CSV/report")
    ap.add_argument("--build-test", default="build-test", help="Path to verification build dir")
    ap.add_argument("--build-perf", default="build-perf", help="Path to Release perf build dir")
    ap.add_argument("--build-profile", default="build-profile", help="Path to CODEGEN_PROFILE build dir")
    ap.add_argument("--runs", type=int, default=3, help="Runs per perf group (median taken)")
    ap.add_argument("--scale", type=float, default=1.0, help="Workload iteration scale")
    ap.add_argument("--skip-ctest", action="store_true", help="Skip ctest regression gate")
    ap.add_argument("--compare", default=None, help="Optional baseline perf CSV to compare against")
    args = ap.parse_args()

    repo_root = Path(__file__).resolve().parent.parent
    out_dir = (repo_root / args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    bench_perf = (repo_root / args.build_perf / "src/codegen/tests/dynarec_bench").resolve()
    bench_profile = (repo_root / args.build_profile / "src/codegen/tests/dynarec_bench").resolve()
    build_test = (repo_root / args.build_test).resolve()

    if not bench_perf.exists():
        sys.exit(f"ERROR: perf binary not found: {bench_perf}")

    host = get_host_info(repo_root)
    print(f"=== 86Box x86-64 Dynarec Harness ({args.tag}) ===")
    print(f"Commit: {host['git_head']} ({host['git_branch']}) | CPU: {host['cpu_model']}")

    # 1. Automated Regression Gate
    ctest_summary = "SKIPPED"
    if not args.skip_ctest:
        print("\n[1/4] Running ctest regression gate...")
        ctest_cmd = [
            "ctest",
            "--test-dir",
            str(build_test),
            "--output-on-failure",
            "-R",
            "^(timing-|k5-|throughput-control|x87_f2xm1|CodegenReuse|dynarec-validate)",
        ]
        res = run_cmd(ctest_cmd)
        print(res.stdout)
        m = re.search(r"(\d+% tests passed.*)", res.stdout)
        ctest_summary = m.group(1) if m else "PASSED"

        print("[1b/4] Running CPU validation suite on build-perf...")
        val_res = run_cmd([str(bench_perf), "--validate"])
        print(val_res.stdout)

    # 2. Probe supported perf PMU events
    print("[2/4] Probing hardware PMU events...")
    core_evs = probe_perf_events(CORE_EVENTS)
    cache_evs = probe_perf_events(CACHE_EVENTS)
    opcache_evs = probe_perf_events(OPCACHE_EVENTS_AMD)
    if not opcache_evs:
        opcache_evs = probe_perf_events(OPCACHE_EVENTS_INTEL)
    print(f"  Core events:    {core_evs}")
    print(f"  Cache events:   {cache_evs}")
    print(f"  OpCache events: {opcache_evs}")

    # 3. Run perf stat sweep on build-perf
    print(f"\n[3/4] Running hardware PMU benchmarks (median of {args.runs} runs per group)...")
    perf_rows = []
    for wl in WORKLOADS:
        core_m, bench_info = run_perf_group(bench_perf, wl, args.scale, core_evs, args.runs)
        cache_m, _ = run_perf_group(bench_perf, wl, args.scale, cache_evs, args.runs)
        oc_m, _ = run_perf_group(bench_perf, wl, args.scale, opcache_evs, args.runs)

        cycles = core_m.get("cycles:u", 0.0)
        insns = core_m.get("instructions:u", 0.0)
        branches = core_m.get("branches:u", 0.0)
        br_misses = core_m.get("branch-misses:u", 0.0)
        ind_br_misses = core_m.get("ex_ret_brn_ind_misp:u", 0.0)
        l1i_misses = cache_m.get("L1-icache-load-misses:u", 0.0)
        l1d_misses = cache_m.get("L1-dcache-load-misses:u", 0.0)
        dtlb_misses = cache_m.get("dTLB-load-misses:u", 0.0)
        itlb_misses = cache_m.get("iTLB-load-misses:u", 0.0)
        oc_hits = oc_m.get("op_cache_hit_miss.op_cache_hit:u", oc_m.get("idq.dsb_uops:u", 0.0))
        oc_misses = oc_m.get("op_cache_hit_miss.op_cache_miss:u", oc_m.get("idq.mite_uops:u", 0.0))

        ipc = (insns / cycles) if cycles > 0 else 0.0
        br_miss_pct = (100.0 * br_misses / branches) if branches > 0 else 0.0
        oc_total = oc_hits + oc_misses
        oc_hit_pct = (100.0 * oc_hits / oc_total) if oc_total > 0 else 0.0
        host_insns_per_gcyc = (insns / bench_info["guest_cycles"]) if bench_info["guest_cycles"] > 0 else 0.0

        row = {
            "workload": wl,
            "category": bench_info["category"],
            "iters": bench_info["iters"],
            "wall_s": round(bench_info["wall_s"], 4),
            "guest_cycles": bench_info["guest_cycles"],
            "mcyc_s": round(bench_info["mcyc_s"], 2),
            "checksum": bench_info["checksum"],
            "cycles": int(round(cycles)),
            "instructions": int(round(insns)),
            "ipc": round(ipc, 3),
            "host_insns_per_gcyc": round(host_insns_per_gcyc, 3),
            "branches": int(round(branches)),
            "branch_misses": int(round(br_misses)),
            "branch_miss_pct": round(br_miss_pct, 3),
            "ind_branch_misses": int(round(ind_br_misses)),
            "l1i_misses": int(round(l1i_misses)),
            "l1d_misses": int(round(l1d_misses)),
            "dtlb_misses": int(round(dtlb_misses)),
            "itlb_misses": int(round(itlb_misses)),
            "op_cache_hits": int(round(oc_hits)),
            "op_cache_misses": int(round(oc_misses)),
            "op_cache_hit_pct": round(oc_hit_pct, 2),
        }
        perf_rows.append(row)
        print(
            f"  {wl:<14} wall={row['wall_s']:.4f}s  Mcyc/s={row['mcyc_s']:6.2f}  "
            f"IPC={row['ipc']:.2f}  br_miss={row['branch_miss_pct']:5.2f}%  "
            f"ind_misp={row['ind_branch_misses']:>10,d}  oc_hit={row['op_cache_hit_pct']:5.1f}%  "
            f"chk={row['checksum']}"
        )

    perf_csv_path = out_dir / f"{args.tag}_perf.csv"
    with open(perf_csv_path, "w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=list(perf_rows[0].keys()))
        writer.writeheader()
        writer.writerows(perf_rows)
    print(f"Wrote {perf_csv_path}")

    # 4. Run CODEGEN_PROFILE internal counters on build-profile
    profile_rows = []
    profile_csv_path = out_dir / f"{args.tag}_profile.csv"
    if bench_profile.exists():
        print("\n[4/4] Capturing internal CODEGEN_PROFILE counters on build-profile...")
        prof_res = run_cmd([str(bench_profile), "--all", "--scale", str(args.scale), "--profile-csv"])
        with open(profile_csv_path, "w", encoding="utf-8") as f:
            f.write(prof_res.stdout)
        reader = csv.DictReader(prof_res.stdout.splitlines())
        profile_rows = list(reader)
        for pr in profile_rows:
            print(
                f"  {pr['workload']:<14} blks={pr['blocks_compiled']:>4}  "
                f"B/insn={pr['bytes_per_guest_insn']:>6}  dyn_ins/blk={pr['avg_dyn_insns_per_block']:>5}  "
                f"gpr_sp/blk={pr['gpr_spills_per_block']:>5}  xmm_ev/blk={pr['xmm_evictions_per_block']:>6}  "
                f"link_ent={int(pr['link_entries']):>10,d}  swaps={int(pr['link_swaps']):>8,d}  "
                f"misses={int(pr['link_misses']):>8,d}"
            )
        print(f"Wrote {profile_csv_path}")
    else:
        print(f"\n[4/4] Skipping CODEGEN_PROFILE (binary not found: {bench_profile})")

    # Optional comparison against prior baseline CSV
    compare_map = {}
    if args.compare:
        with open(args.compare, "r", encoding="utf-8") as f:
            for r in csv.DictReader(f):
                compare_map[r["workload"]] = r

    # 5. Write Markdown report
    report_path = out_dir / f"{args.tag}_report.md"
    now = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    lines = [
        f"# 86Box x86-64 Dynarec Performance Report — `{args.tag}`",
        "",
        f"- **Timestamp:** {now}",
        f"- **Git Commit:** `{host['git_head']}` (`{host['git_branch']}`)",
        f"- **Host CPU:** {host['cpu_model']}",
        f"- **OS / Kernel:** {host['kernel']}",
        f"- **Compiler:** {host['compiler']}",
        f"- **Regression Gate (`ctest`):** {ctest_summary}",
        f"- **Perf Runs / Group:** {args.runs} (median reported; scale={args.scale})",
        "",
        "## Hardware PMU Baseline (`build-perf`, `CODEGEN_PROFILE=OFF`)",
        "",
        "| Workload | Category | Wall (s) | Guest Mcyc/s | Host Cycles | Host Insns | IPC | Branch Miss % | Ind. Br. Mispredicts | L1i Misses | L1d Misses | dTLB Misses | iTLB Misses | OpCache Hit % | Checksum |",
        "| :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | :--- |",
    ]
    for r in perf_rows:
        lines.append(
            f"| `{r['workload']}` | {r['category']} | {r['wall_s']:.4f} | {r['mcyc_s']:.2f} | "
            f"{r['cycles']:,} | {r['instructions']:,} | {r['ipc']:.3f} | {r['branch_miss_pct']:.2f}% | "
            f"{r['ind_branch_misses']:,} | {r['l1i_misses']:,} | {r['l1d_misses']:,} | "
            f"{r['dtlb_misses']:,} | {r['itlb_misses']:,} | {r['op_cache_hit_pct']:.1f}% | `{r['checksum']}` |"
        )

    if compare_map:
        lines += [
            "",
            f"## Comparison vs `{args.compare}`",
            "",
            "| Workload | Speedup (Wall) | Host Cycles Delta | Host Insns Delta | Branch Misses Delta | Ind. Br. Mispredicts Delta |",
            "| :--- | ---: | ---: | ---: | ---: | ---: |",
        ]
        for r in perf_rows:
            b = compare_map.get(r["workload"])
            if not b:
                continue
            bw = float(b["wall_s"])
            bc = float(b["cycles"])
            bi = float(b["instructions"])
            bbm = float(b["branch_misses"])
            bind = float(b["ind_branch_misses"])
            spd = bw / r["wall_s"] if r["wall_s"] > 0 else 0.0
            dc = 100.0 * (r["cycles"] - bc) / bc if bc > 0 else 0.0
            di = 100.0 * (r["instructions"] - bi) / bi if bi > 0 else 0.0
            dbm = 100.0 * (r["branch_misses"] - bbm) / bbm if bbm > 0 else 0.0
            dind = 100.0 * (r["ind_branch_misses"] - bind) / bind if bind > 0 else 0.0
            lines.append(
                f"| `{r['workload']}` | **{spd:.2f}x** | {dc:+.1f}% | {di:+.1f}% | {dbm:+.1f}% | {dind:+.1f}% |"
            )

    if profile_rows:
        lines += [
            "",
            "## Internal Dynarec Counters (`build-profile`, `CODEGEN_PROFILE=ON`)",
            "",
            "| Workload | Blocks Compiled | Emitted Bytes | Bytes / Guest Insn | Dyn Insns / Block | GPR Spills / Blk | GPR Reloads / Blk | XMM Spills / Blk | XMM Evicts / Blk | Link Entries | Primary Hits | Link Swaps | Link Misses |",
            "| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
        ]
        for pr in profile_rows:
            lines.append(
                f"| `{pr['workload']}` | {int(pr['blocks_compiled']):,} | {int(pr['host_bytes_emitted']):,} | "
                f"{pr['bytes_per_guest_insn']} | {pr['avg_dyn_insns_per_block']} | "
                f"{pr['gpr_spills_per_block']} | {pr['gpr_reloads_per_block']} | "
                f"{pr['xmm_spills_per_block']} | {pr['xmm_evictions_per_block']} | "
                f"{int(pr['link_entries']):,} | {int(pr['link_primary_hits']):,} | "
                f"{int(pr['link_swaps']):,} | {int(pr['link_misses']):,} |"
            )

    report_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"Wrote {report_path}")


if __name__ == "__main__":
    main()
