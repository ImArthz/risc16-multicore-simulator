#!/usr/bin/env python3
"""
Orquestrador Experimental — Simulador Multicore RISC 16-bits (CEFET-MG)

Executa a matriz fatorial completa no simulador C++17 compilado (OperationalSystem/simulador),
consolida todas as metricas reais em experiments/results.csv e gera 5 figuras vetoriais
(PDF + PNG 300 DPI) em experiments/figures/ (espelhando para ../article/figures/ se
presente no workspace local), alem de um resumo JSON para conferencia exata.
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd

ROOT = Path(__file__).resolve().parent.parent
WORKSPACE = ROOT.parent
BIN = ROOT / ("simulador.exe" if os.name == "nt" else "simulador")
BENCH_DIR = ROOT / "tests" / "benchmark"
EXP_DIR = ROOT / "experiments"
LOGS_DIR = EXP_DIR / "logs"
DEFAULT_FIGS_DIR = EXP_DIR / "figures"
ARTICLE_FIGS_DIR = WORKSPACE / "article" / "figures"

EXP_DIR.mkdir(parents=True, exist_ok=True)
LOGS_DIR.mkdir(parents=True, exist_ok=True)

MASTER_CSV = EXP_DIR / "results.csv"


def get_benchmark_jobs() -> list[str]:
    jobs = sorted(BENCH_DIR.glob("*.txt"))
    if not jobs:
        raise FileNotFoundError(f"Nenhum job encontrado em {BENCH_DIR}")
    return [p.relative_to(ROOT).as_posix() for p in jobs]


def run_sim(
    label: str,
    cores: int,
    policy: str,
    mode: str,
    quantum: int = 20,
    cs_cost: int = 2,
    mem_policy: str = "lru",
    frames: int = 32,
    offset_bits: int = 4,
    bus_contention: int = 1,
    jobs: list[str] | None = None,
) -> None:
    if jobs is None:
        jobs = get_benchmark_jobs()
    log_dir = (LOGS_DIR / label).relative_to(ROOT).as_posix()
    cmd = [
        str(BIN),
        "--cores", str(cores),
        "--policy", policy,
        "--mode", mode,
        "--quantum", str(quantum),
        "--cs-cost", str(cs_cost),
        "--mem-policy", mem_policy,
        "--frames", str(frames),
        "--offset-bits", str(offset_bits),
        "--bus-contention", str(bus_contention),
        "--log-dir", log_dir,
        "--append-csv", MASTER_CSV.relative_to(ROOT).as_posix(),
        "--label", label,
        "--quiet",
        *jobs,
    ]
    res = subprocess.run(cmd, cwd=str(ROOT), capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"Falha no experimento {label}:\nSTDOUT: {res.stdout}\nSTDERR: {res.stderr}")


def setup_ieee_style() -> None:
    plt.rcParams.update({
        "font.family": "serif",
        "font.serif": ["Times New Roman", "DejaVu Serif", "Liberation Serif"],
        "font.size": 8.5,
        "axes.titlesize": 9.0,
        "axes.labelsize": 8.5,
        "xtick.labelsize": 8.0,
        "ytick.labelsize": 8.0,
        "legend.fontsize": 7.5,
        "axes.grid": True,
        "grid.alpha": 0.3,
        "grid.linestyle": "--",
        "axes.spines.top": False,
        "axes.spines.right": False,
        "savefig.bbox": "tight",
        "savefig.pad_inches": 0.04,
    })


def save_fig(fig: plt.Figure, stem: str, out_dirs: list[Path]) -> None:
    for d in out_dirs:
        d.mkdir(parents=True, exist_ok=True)
        fig.savefig(d / f"{stem}.pdf", dpi=300)
        fig.savefig(d / f"{stem}.png", dpi=300)
    plt.close(fig)


def run_all_experiments() -> pd.DataFrame:
    if MASTER_CSV.exists():
        MASTER_CSV.unlink()

    jobs = get_benchmark_jobs()
    policies = ["fcfs", "sjn", "rr", "priority"]
    modes = ["non-preemptive", "preemptive"]
    core_counts = [1, 2, 4, 8]

    print("==> Executando Experimento 1 & 2: Escalabilidade (1,2,4,8 nucleos) x 4 Politicas x 2 Modos (LRU, 32 e 64 frames)...")
    for frames in [32, 64]:
        for c in core_counts:
            for pol in policies:
                for mode in modes:
                    mshort = "np" if mode == "non-preemptive" else "p"
                    label = f"scale_f{frames}_c{c}_{pol}_{mshort}"
                    run_sim(label=label, cores=c, policy=pol, mode=mode,
                            quantum=20, cs_cost=2, mem_policy="lru", frames=frames, jobs=jobs)

    print("==> Executando Experimento 4: Memoria Tanenbaum FIFO vs LRU variando molduras (8..64 frames, 4 nucleos, RR-P)...")
    for mp in ["fifo", "lru"]:
        for f in [8, 12, 16, 20, 24, 32, 48, 64]:
            label = f"mem_4c_rr_{mp}_f{f}"
            run_sim(label=label, cores=4, policy="rr", mode="preemptive",
                    quantum=20, cs_cost=2, mem_policy=mp, frames=f, jobs=jobs)

    print("==> Executando Experimento 4b: Memoria FIFO vs LRU em 1 nucleo (baseline) para comparacao justa...")
    for mp in ["fifo", "lru"]:
        for f in [8, 16, 24, 32, 64]:
            label = f"mem_1c_fcfs_{mp}_f{f}"
            run_sim(label=label, cores=1, policy="fcfs", mode="non-preemptive",
                    quantum=20, cs_cost=2, mem_policy=mp, frames=f, jobs=jobs)

    print("==> Executando Experimento 5: Sensibilidade ao Quantum (RR Preemptivo, 4 nucleos, LRU, 32 frames)...")
    for q in [4, 8, 12, 20, 35, 60, 100, 200]:
        label = f"quantum_4c_rr_q{q}"
        run_sim(label=label, cores=4, policy="rr", mode="preemptive",
                quantum=q, cs_cost=2, mem_policy="lru", frames=32, jobs=jobs)

    df = pd.read_csv(MASTER_CSV)
    print(f"==> Concluido: {len(df)} simulacoes gravadas em {MASTER_CSV}")
    return df


def plot_fig1_speedup_throughput(df: pd.DataFrame, out_dirs: list[Path]) -> dict:
    """Fig 1: Speedup relativo por politica vs Amdahl/Linear e Throughput Global."""
    sub = df[df["label"].str.startswith("scale_f64_")].copy()
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(7.16, 2.75))

    styles = {
        ("FCFS", "NON_PREEMPTIVE"): ("FCFS (NP)", "#1f77b4", "o", "-"),
        ("SJN", "NON_PREEMPTIVE"):  ("SJN (NP)",  "#2ca02c", "s", "-"),
        ("RR", "PREEMPTIVE"):       ("RR (P, Q=20)", "#d62728", "^", "-"),
        ("PRIORITY", "PREEMPTIVE"): ("Prioridade (P)", "#9467bd", "D", "--"),
    }

    cores_arr = np.array([1, 2, 4, 8], dtype=float)
    summary_stats = {}

    t1_np_baseline = float(sub[(sub["sched_policy"] == "FCFS") & (sub["mode"] == "NON_PREEMPTIVE") & (sub["cores"] == 1)]["makespan_cycles"].iloc[0])

    for (pol, mode), (lbl, color, marker, ls) in styles.items():
        part = sub[(sub["sched_policy"] == pol) & (sub["mode"] == mode)].sort_values("cores")
        t1 = float(part[part["cores"] == 1]["makespan_cycles"].iloc[0])
        rel_speedups = t1 / part["makespan_cycles"].to_numpy(dtype=float)
        abs_speedups = t1_np_baseline / part["makespan_cycles"].to_numpy(dtype=float)
        ipc = part["throughput_ipc"].to_numpy(dtype=float)
        ax1.plot(part["cores"], rel_speedups, label=lbl, color=color, marker=marker, linestyle=ls, linewidth=1.5, markersize=5)
        ax2.plot(part["cores"], ipc, label=lbl, color=color, marker=marker, linestyle=ls, linewidth=1.5, markersize=5)
        summary_stats[f"{pol}_{mode}"] = {
            "makespan": {int(k): int(v) for k, v in zip(part["cores"], part["makespan_cycles"])},
            "rel_speedup": {int(k): round(float(v), 3) for k, v in zip(part["cores"], rel_speedups)},
            "abs_speedup_vs_fcfs1": {int(k): round(float(v), 3) for k, v in zip(part["cores"], abs_speedups)},
            "ipc": {int(k): round(float(v), 4) for k, v in zip(part["cores"], ipc)},
            "wt": {int(k): round(float(v), 2) for k, v in zip(part["cores"], part["avg_waiting_time"])},
            "tt": {int(k): round(float(v), 2) for k, v in zip(part["cores"], part["avg_turnaround_time"])},
            "util": {int(k): round(float(v), 2) for k, v in zip(part["cores"], part["avg_cpu_utilization_pct"])},
        }

    ax1.plot(cores_arr, cores_arr, label="Ideal Linear ($S=n$)", color="#444444", linestyle=":", linewidth=1.2)
    amdahl_85 = 1.0 / ((1.0 - 0.85) + (0.85 / cores_arr))
    ax1.plot(cores_arr, amdahl_85, label="Amdahl ($f_p=0{,}85$)", color="#ff7f0e", linestyle="-.", linewidth=1.3)

    ax1.set_xlabel("Número de Núcleos ($n$)")
    ax1.set_ylabel("Speedup Relativo ($T_1 / T_n$)")
    ax1.set_xticks([1, 2, 4, 8])
    ax1.set_ylim(0.5, 8.3)
    ax1.legend(loc="upper left", frameon=True, framealpha=0.92)
    ax1.set_title("(a) Escalabilidade Multicore vs. Baseline ($n=1$)")

    ax2.set_xlabel("Número de Núcleos ($n$)")
    ax2.set_ylabel("Throughput Global (IPC — instr./ciclo)")
    ax2.set_xticks([1, 2, 4, 8])
    ax2.legend(loc="upper left", frameon=True, framealpha=0.92)
    ax2.set_title("(b) Vazão Global do Sistema (64 molduras, LRU)")

    fig.tight_layout()
    save_fig(fig, "fig1_speedup_throughput", out_dirs)
    return summary_stats


def plot_fig2_policies_wt_tt(df: pd.DataFrame, out_dirs: list[Path]) -> dict:
    """Fig 2: Comparação das 4 políticas em WT médio e TT médio (1c NP baseline vs 4c NP vs 4c P)."""
    sub = df[df["label"].str.startswith("scale_f32_")].copy()
    policies = ["FCFS", "SJN", "RR", "PRIORITY"]
    labels = ["FCFS", "SJN", "RR", "Prioridade"]
    x = np.arange(len(policies))
    w = 0.25

    def get_vals(cores: int, mode: str, col: str) -> list[float]:
        out = []
        for p in policies:
            row = sub[(sub["cores"] == cores) & (sub["mode"] == mode) & (sub["sched_policy"] == p)]
            out.append(float(row[col].iloc[0]))
        return out

    wt_1np = get_vals(1, "NON_PREEMPTIVE", "avg_waiting_time")
    wt_4np = get_vals(4, "NON_PREEMPTIVE", "avg_waiting_time")
    wt_4p  = get_vals(4, "PREEMPTIVE", "avg_waiting_time")

    tt_1np = get_vals(1, "NON_PREEMPTIVE", "avg_turnaround_time")
    tt_4np = get_vals(4, "NON_PREEMPTIVE", "avg_turnaround_time")
    tt_4p  = get_vals(4, "PREEMPTIVE", "avg_turnaround_time")

    rt_4np = get_vals(4, "NON_PREEMPTIVE", "avg_response_time")
    rt_4p  = get_vals(4, "PREEMPTIVE", "avg_response_time")

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(7.16, 3.15))

    b1 = ax1.bar(x - w, wt_1np, width=w, label="1 núcleo NP (Baseline)", color="#7f7f7f", hatch="///", edgecolor="black", linewidth=0.5)
    b2 = ax1.bar(x,     wt_4np, width=w, label="4 núcleos NP",           color="#1f77b4", edgecolor="black", linewidth=0.5)
    b3 = ax1.bar(x + w, wt_4p,  width=w, label="4 núcleos Preemptivo",   color="#d62728", hatch="..", edgecolor="black", linewidth=0.5)

    ax1.set_xticks(x)
    ax1.set_xticklabels(labels)
    ax1.set_ylabel("Tempo Médio de Espera (ciclos)")
    ax1.set_ylim(0, max(wt_1np) * 1.25)
    ax1.set_title("(a) Tempo Médio de Espera ($\\overline{WT}$)")

    b4 = ax2.bar(x - w, tt_1np, width=w, label="1 núcleo NP (Baseline)", color="#7f7f7f", hatch="///", edgecolor="black", linewidth=0.5)
    b5 = ax2.bar(x,     tt_4np, width=w, label="4 núcleos NP",           color="#1f77b4", edgecolor="black", linewidth=0.5)
    b6 = ax2.bar(x + w, tt_4p,  width=w, label="4 núcleos Preemptivo",   color="#d62728", hatch="..", edgecolor="black", linewidth=0.5)

    ax2.set_xticks(x)
    ax2.set_xticklabels(labels)
    ax2.set_ylabel("Tempo Médio de Retorno (ciclos)")
    ax2.set_ylim(0, max(tt_1np) * 1.25)
    ax2.set_title("(b) Tempo Médio de Retorno ($\\overline{TT}$)")

    for bars in [b1, b2, b3]:
        for bar in bars:
            h = bar.get_height()
            ax1.annotate(f"{int(round(h))}", xy=(bar.get_x() + bar.get_width() / 2, h),
                         xytext=(0, 3), textcoords="offset points", ha="center", va="bottom",
                         fontsize=6.2, rotation=90)

    for bars in [b4, b5, b6]:
        for bar in bars:
            h = bar.get_height()
            ax2.annotate(f"{int(round(h))}", xy=(bar.get_x() + bar.get_width() / 2, h),
                         xytext=(0, 3), textcoords="offset points", ha="center", va="bottom",
                         fontsize=6.2, rotation=90)

    handles, leg_labels = ax1.get_legend_handles_labels()
    fig.legend(handles, leg_labels, loc="upper center", bbox_to_anchor=(0.5, 1.03),
               ncol=3, frameon=True, framealpha=0.95)
    fig.tight_layout(rect=[0, 0, 1, 0.93])
    save_fig(fig, "fig2_policies_wt_tt", out_dirs)
    return {
        "wt_1np": dict(zip(policies, [round(v, 2) for v in wt_1np])),
        "wt_4np": dict(zip(policies, [round(v, 2) for v in wt_4np])),
        "wt_4p":  dict(zip(policies, [round(v, 2) for v in wt_4p])),
        "tt_1np": dict(zip(policies, [round(v, 2) for v in tt_1np])),
        "tt_4np": dict(zip(policies, [round(v, 2) for v in tt_4np])),
        "tt_4p":  dict(zip(policies, [round(v, 2) for v in tt_4p])),
        "rt_4np": dict(zip(policies, [round(v, 2) for v in rt_4np])),
        "rt_4p":  dict(zip(policies, [round(v, 2) for v in rt_4p])),
    }


def plot_fig3_per_core_efficiency(df: pd.DataFrame, out_dirs: list[Path]) -> dict:
    """Fig 3: Decomposição de ciclos por núcleo e Utilização vs Eficiência Paralela."""
    core_df_32 = pd.read_csv(LOGS_DIR / "scale_f32_c4_rr_p" / "cores.csv")
    core_df_64 = pd.read_csv(LOGS_DIR / "scale_f64_c4_rr_p" / "cores.csv")

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(7.16, 2.85))

    cids = [f"Core {i}" for i in core_df_64["core_id"]]
    tot64 = core_df_64["busy_cycles"] + core_df_64["idle_cycles"]
    u64 = core_df_64["useful_cycles"] / tot64 * 100.0
    s64 = core_df_64["stall_cycles"] / tot64 * 100.0
    o64 = core_df_64["overhead_cycles"] / tot64 * 100.0
    i64 = core_df_64["idle_cycles"] / tot64 * 100.0

    x = np.arange(len(cids))
    ax1.bar(x, u64, label="Execução Útil", color="#2ca02c", edgecolor="black", linewidth=0.5)
    ax1.bar(x, s64, bottom=u64, label="Stall (Disco/Barramento)", color="#ff7f0e", edgecolor="black", linewidth=0.5)
    ax1.bar(x, o64, bottom=u64 + s64, label="Overhead Troca Contexto", color="#d62728", edgecolor="black", linewidth=0.5)
    ax1.bar(x, i64, bottom=u64 + s64 + o64, label="Ocioso (Efeito de Cauda)", color="#d9d9d9", edgecolor="black", linewidth=0.5)
    ax1.set_xticks(x)
    ax1.set_xticklabels(cids)
    ax1.set_ylim(0, 128)
    ax1.set_yticks([0, 20, 40, 60, 80, 100])
    ax1.set_ylabel("Fração do Makespan (%)")
    ax1.set_title("(a) Decomposição por Núcleo (RR-P, 4c, 64 molduras)")
    ax1.legend(loc="upper center", ncol=2, frameon=True, framealpha=0.95, fontsize=6.7)

    sub = df[(df["label"].str.startswith("scale_f64_")) & (df["sched_policy"] == "RR") & (df["mode"] == "PREEMPTIVE")].sort_values("cores")
    t1 = float(sub[sub["cores"] == 1]["makespan_cycles"].iloc[0])
    par_eff = (t1 / (sub["cores"].to_numpy(dtype=float) * sub["makespan_cycles"].to_numpy(dtype=float))) * 100.0
    util = sub["avg_cpu_utilization_pct"].to_numpy(dtype=float)
    core_eff = sub["avg_core_efficiency_pct"].to_numpy(dtype=float)

    ax2.plot(sub["cores"], util, label="Utilização Média CPU (%)", color="#1f77b4", marker="o", linewidth=1.6)
    ax2.plot(sub["cores"], par_eff, label="Eficiência Paralela $S(n)/n$ (%)", color="#9467bd", marker="s", linestyle="--", linewidth=1.6)
    ax2.plot(sub["cores"], core_eff, label="Eficiência Útil/Núcleo (%)", color="#2ca02c", marker="^", linestyle="-.", linewidth=1.6)
    ax2.set_xticks([1, 2, 4, 8])
    ax2.set_ylim(0, 108)
    ax2.set_xlabel("Número de Núcleos ($n$)")
    ax2.set_ylabel("Percentual (%)")
    ax2.set_title("(b) Utilização vs. Eficiência (RR-P, 64 molduras)")
    ax2.legend(loc="lower left", frameon=True, framealpha=0.92)

    fig.tight_layout()
    save_fig(fig, "fig3_per_core_efficiency", out_dirs)
    return {
        "core_32_util": [round(float(v), 2) for v in core_df_32["utilization_pct"]],
        "core_64_util": [round(float(v), 2) for v in core_df_64["utilization_pct"]],
        "core_64_eff":  [round(float(v), 2) for v in core_df_64["efficiency_pct"]],
        "core_64_overhead_pct": [round(float(v), 2) for v in o64],
        "par_eff_rr_64": {int(k): round(float(v), 2) for k, v in zip(sub["cores"], par_eff)},
        "avg_util_rr_64": {int(k): round(float(v), 2) for k, v in zip(sub["cores"], util)},
    }


def plot_fig4_memory_fifo_vs_lru(df: pd.DataFrame, out_dirs: list[Path]) -> dict:
    """Fig 4: Comparação FIFO vs LRU variando molduras físicas (8..64)."""
    sub = df[df["label"].str.startswith("mem_4c_rr_")].copy()
    fifo = sub[sub["mem_policy"] == "FIFO"].sort_values("user_frames")
    lru  = sub[sub["mem_policy"] == "LRU"].sort_values("user_frames")

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(7.16, 2.75))

    ax1.plot(fifo["user_frames"], fifo["mem_faults"], label="FIFO (Faltas)", color="#d62728", marker="o", linestyle="--", linewidth=1.6)
    ax1.plot(lru["user_frames"],  lru["mem_faults"],  label="LRU (Faltas)",  color="#1f77b4", marker="s", linestyle="-",  linewidth=1.6)
    ax1.set_xlabel("Número de Molduras Físicas de Usuário")
    ax1.set_ylabel("Total de Faltas de Bloco")
    ax1.set_title("(a) Faltas de Bloco: FIFO vs. LRU (4 núcleos, RR-P)")
    ax1.legend(loc="upper right", frameon=True, framealpha=0.92)

    ax2.plot(fifo["user_frames"], fifo["makespan_cycles"], label="FIFO (Makespan)", color="#d62728", marker="o", linestyle="--", linewidth=1.6)
    ax2.plot(lru["user_frames"],  lru["makespan_cycles"],  label="LRU (Makespan)",  color="#2ca02c", marker="s", linestyle="-",  linewidth=1.6)
    ax2.set_xlabel("Número de Molduras Físicas de Usuário")
    ax2.set_ylabel("Makespan Global (ciclos)")
    ax2.set_title("(b) Impacto da Substituição no Tempo Total")
    ax2.legend(loc="upper right", frameon=True, framealpha=0.92)

    fig.tight_layout()
    save_fig(fig, "fig4_memory_fifo_vs_lru", out_dirs)
    return {
        "frames": [int(v) for v in fifo["user_frames"]],
        "fifo_faults": [int(v) for v in fifo["mem_faults"]],
        "lru_faults":  [int(v) for v in lru["mem_faults"]],
        "fifo_hit_rate": [round(float(v), 2) for v in fifo["mem_hit_rate_pct"]],
        "lru_hit_rate":  [round(float(v), 2) for v in lru["mem_hit_rate_pct"]],
        "fifo_makespan": [int(v) for v in fifo["makespan_cycles"]],
        "lru_makespan":  [int(v) for v in lru["makespan_cycles"]],
        "fifo_wb": [int(v) for v in fifo["dirty_writebacks"]],
        "lru_wb":  [int(v) for v in lru["dirty_writebacks"]],
        "fifo_f32": {
            "makespan": int(fifo[fifo["user_frames"] == 32]["makespan_cycles"].iloc[0]),
            "wt": round(float(fifo[fifo["user_frames"] == 32]["avg_waiting_time"].iloc[0]), 2),
            "tt": round(float(fifo[fifo["user_frames"] == 32]["avg_turnaround_time"].iloc[0]), 2),
            "util": round(float(fifo[fifo["user_frames"] == 32]["avg_cpu_utilization_pct"].iloc[0]), 2),
            "ipc": round(float(fifo[fifo["user_frames"] == 32]["throughput_ipc"].iloc[0]), 4),
            "faults": int(fifo[fifo["user_frames"] == 32]["mem_faults"].iloc[0]),
        },
        "lru_f32": {
            "makespan": int(lru[lru["user_frames"] == 32]["makespan_cycles"].iloc[0]),
            "wt": round(float(lru[lru["user_frames"] == 32]["avg_waiting_time"].iloc[0]), 2),
            "tt": round(float(lru[lru["user_frames"] == 32]["avg_turnaround_time"].iloc[0]), 2),
            "util": round(float(lru[lru["user_frames"] == 32]["avg_cpu_utilization_pct"].iloc[0]), 2),
            "ipc": round(float(lru[lru["user_frames"] == 32]["throughput_ipc"].iloc[0]), 4),
            "faults": int(lru[lru["user_frames"] == 32]["mem_faults"].iloc[0]),
        },
    }


def plot_fig5_quantum_sensitivity(df: pd.DataFrame, out_dirs: list[Path]) -> dict:
    """Fig 5: Sensibilidade ao Quantum (trocas de contexto vs Tempo de Resposta/Makespan)."""
    sub = df[df["label"].str.startswith("quantum_4c_rr_q")].sort_values("quantum")

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(7.16, 2.7))

    ax1.plot(sub["quantum"], sub["total_context_switches"], color="#d62728", marker="o", linewidth=1.6, label="Trocas de Contexto")
    ax1.set_xscale("log", base=2)
    ax1.set_xticks(sub["quantum"])
    ax1.get_xaxis().set_major_formatter(matplotlib.ticker.ScalarFormatter())
    ax1.set_xlabel("Tamanho do Quantum $Q$ (ciclos)")
    ax1.set_ylabel("Total de Trocas de Contexto")
    ax1.set_title("(a) Overhead de Chaveamento vs. Quantum")
    ax1.legend(loc="upper right", frameon=True)

    ax2.plot(sub["quantum"], sub["avg_response_time"], color="#1f77b4", marker="s", linewidth=1.6, label="Tempo Médio Resposta ($\\overline{RT}$)")
    ax2_twin = ax2.twinx()
    ax2_twin.grid(False)
    ax2_twin.spines["top"].set_visible(False)
    ax2_twin.plot(sub["quantum"], sub["makespan_cycles"], color="#2ca02c", marker="^", linestyle="--", linewidth=1.5, label="Makespan Global")

    ax2.set_xscale("log", base=2)
    ax2.set_xticks(sub["quantum"])
    ax2.get_xaxis().set_major_formatter(matplotlib.ticker.ScalarFormatter())

    rt_min, rt_max = float(sub["avg_response_time"].min()), float(sub["avg_response_time"].max())
    mk_min, mk_max = float(sub["makespan_cycles"].min()), float(sub["makespan_cycles"].max())
    rt_span = max(10.0, rt_max - rt_min)
    mk_span = max(100.0, mk_max - mk_min)
    ax2.set_ylim(max(0.0, rt_min - 0.12 * rt_span), rt_max + 0.35 * rt_span)
    ax2_twin.set_ylim(max(0.0, mk_min - 0.12 * mk_span), mk_max + 0.35 * mk_span)

    ax2.set_xlabel("Tamanho do Quantum $Q$ (ciclos)")
    ax2.set_ylabel("Tempo Médio de Resposta (ciclos)", color="#1f77b4")
    ax2_twin.set_ylabel("Makespan Global (ciclos)", color="#2ca02c")
    ax2.set_title("(b) Compromisso Resposta vs. Makespan (4c, LRU)")

    lines1, labels1 = ax2.get_legend_handles_labels()
    lines2, labels2 = ax2_twin.get_legend_handles_labels()
    ax2.legend(lines1 + lines2, labels1 + labels2, loc="upper center", frameon=True, framealpha=0.95)

    fig.tight_layout()
    save_fig(fig, "fig5_quantum_sensitivity", out_dirs)
    return {
        "quantum": [int(v) for v in sub["quantum"]],
        "context_switches": [int(v) for v in sub["total_context_switches"]],
        "avg_rt": [round(float(v), 2) for v in sub["avg_response_time"]],
        "makespan": [int(v) for v in sub["makespan_cycles"]],
        "avg_tt": [round(float(v), 2) for v in sub["avg_turnaround_time"]],
    }


def main() -> None:
    parser = argparse.ArgumentParser(description="Executa experimentos e gera graficos IEEE.")
    parser.add_argument("--figs-dir", type=Path, default=DEFAULT_FIGS_DIR,
                        help="Diretorio de saida para os graficos (padrao: experiments/figures)")
    args = parser.parse_args()

    if not BIN.exists():
        print(f"[Erro] Binario nao encontrado em {BIN}. Compile primeiro com 'make' (ou 'mingw32-make').",
              file=sys.stderr)
        sys.exit(1)

    out_dirs = [args.figs_dir]
    repo_article_figs = ROOT / "article" / "figures"
    if (ROOT / "article" / "main.tex").exists() and args.figs_dir.resolve() != repo_article_figs.resolve():
        out_dirs.append(repo_article_figs)
    if (WORKSPACE / "article" / "main.tex").exists() and args.figs_dir.resolve() != ARTICLE_FIGS_DIR.resolve():
        out_dirs.append(ARTICLE_FIGS_DIR)

    setup_ieee_style()
    df = run_all_experiments()

    # Coleta estatisticas exatas dos 12 workloads a partir de scale_f64_c1_fcfs_np
    proc_df = pd.read_csv(LOGS_DIR / "scale_f64_c1_fcfs_np" / "processes.csv")
    workloads = []
    for _, row in proc_df.iterrows():
        workloads.append({
            "pid": int(row["pid"]),
            "name": str(row["name"]),
            "priority": int(row["priority"]),
            "estimated_burst": int(row["estimated_burst"]),
            "instructions": int(row["instructions"]),
            "blocks": int(row["mem_faults"]),
        })

    summary = {
        "total_runs": int(len(df)),
        "total_instructions_batch": int(proc_df["instructions"].sum()),
        "total_blocks_batch": int(proc_df["mem_faults"].sum()),
        "workloads": workloads,
        "fig1_scalability_f64": plot_fig1_speedup_throughput(df, out_dirs),
        "fig2_policies_f32": plot_fig2_policies_wt_tt(df, out_dirs),
        "fig3_efficiency": plot_fig3_per_core_efficiency(df, out_dirs),
        "fig4_memory_fifo_lru": plot_fig4_memory_fifo_vs_lru(df, out_dirs),
        "fig5_quantum": plot_fig5_quantum_sensitivity(df, out_dirs),
    }

    summary_path = EXP_DIR / "analysis_summary.json"
    summary_path.write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(f"==> Figuras exportadas em: {', '.join(str(d) for d in out_dirs)}")
    print(f"==> Resumo numerico salvo em: {summary_path}")


if __name__ == "__main__":
    main()
