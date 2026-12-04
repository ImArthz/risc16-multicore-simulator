#!/usr/bin/env python3
"""
Gera o lote fechado de 12 programas de teste (CPU-bound e Memory-bound)
na ISA RISC 16-bits do simulador OperationalSystem (CEFET-MG).

Compatibilidade ISA (sobreposicao de bits no OP_BEQ 0x7):
  0x00: 8002  -> JUMP 0x002 (salta sobre o HALT inicial)
  0x01: F000  -> HALT
  0x02..      -> corpo do programa; 7301 (BEQ R3, R0, 0x01) encerra o laco
                 preservando [7:4] (R0=0) e [7:0] (0x01).
"""

from __future__ import annotations

from pathlib import Path

OUT_DIR = Path(__file__).resolve().parent.parent / "tests" / "benchmark"
OUT_DIR.mkdir(parents=True, exist_ok=True)


def make_cpu_loop(name: str, count: int, priority: int, desc: str) -> str:
    """
    Loop CPU-bound: utiliza apenas blocos 0 (.text) e 1 (.data em 0x10..0x13).
    Prologo executa 5 instrucoes (0x00, 0x02..0x05); cada iteracao executa 6 instrucoes
    (0x06..0x0B); saida executa BEQ tomado + HALT (2 instrucoes).
    """
    est_burst = 5 + count * 6 + 2
    lines = [
        f"// {name} - {desc}",
        f"// Perfil: CPU-bound | Iteracoes={count} | Prioridade={priority} | BurstEst={est_burst}",
        f".priority {priority}",
        f".burst {est_burst}",
        ".text",
        "8002 // 0x00: JUMP 0x002",
        "F000 // 0x01: HALT",
        "1010 // 0x02: LOAD R0, [0x10] (Zero = 0)",
        "1111 // 0x03: LOAD R1, [0x11] (Um = 1)",
        "1312 // 0x04: LOAD R3, [0x12] (Contador)",
        "1413 // 0x05: LOAD R4, [0x13] (Acumulador)",
        "7301 // 0x06: BEQ R3, R0, 0x01 (se R3 == 0, salta p/ HALT)",
        "2443 // 0x07: ADD R4, R4, R3 (acumula contador)",
        "6541 // 0x08: OR  R5, R4, R1 (operacao logica)",
        "4331 // 0x09: SUB R3, R3, R1 (decrementa contador)",
        "3413 // 0x0A: STORE R4, [0x13] (salva acumulador)",
        "8006 // 0x0B: JUMP 0x006 (proxima iteracao)",
        ".data",
        "10 0000 // Zero",
        "11 0001 // Um",
        f"12 {count:04X} // Contador = {count}",
        "13 0000 // Acumulador",
    ]
    return "\n".join(lines) + "\n"


def make_mem_hotcold_large(
    name: str,
    count: int,
    priority: int,
    cold_blocks: list[int],
    dirty_writes: bool,
    desc: str,
) -> str:
    """
    Loop Memory-bound com ate 7 blocos frios e localidade temporal forte:
    intercala leituras dos blocos quentes 5 (0x50) e 6 (0x60) com varredura
    de cold_blocks (0x70..0xD0), acumulando o resultado em R4 sem sobrescrever
    o acumulador entre passos. Constantes em 0xF0..0xF2 garantem separacao de .text.
    """
    code = [
        ("8002", "JUMP 0x002"),
        ("F000", "HALT"),
        ("10F0", "LOAD R0, [0xF0] (Zero = 0)"),
        ("11F1", "LOAD R1, [0xF1] (Um = 1)"),
        ("13F2", "LOAD R3, [0xF2] (Contador)"),
        ("1450", "LOAD R4, [0x50] (Acumulador inicial de HOT bloco 5)"),
    ]
    loop_start = len(code)
    code.append(("7301", f"BEQ R3, R0, 0x01 (fim -> HALT)"))

    for cb in cold_blocks:
        code.append(("1550", "LOAD R5, [0x50] (HOT bloco 5)"))
        code.append(("1660", "LOAD R6, [0x60] (HOT bloco 6)"))
        code.append(("2445", "ADD  R4, R4, R5 (acumula HOT 5)"))
        code.append(("2446", "ADD  R4, R4, R6 (acumula HOT 6)"))
        code.append((f"17{cb:02X}", f"LOAD R7, [0x{cb:02X}] (COLD bloco {cb >> 4})"))
        code.append(("2447", "ADD  R4, R4, R7 (acumula COLD)"))
        if dirty_writes:
            code.append((f"34{cb:02X}", f"STORE R4, [0x{cb:02X}] (DIRTY bloco {cb >> 4})"))

    code.append(("3450", "STORE R4, [0x50] (atualiza HOT bloco 5)"))
    code.append(("3460", "STORE R4, [0x60] (atualiza HOT bloco 6)"))
    code.append(("4331", "SUB   R3, R3, R1 (decrementa contador)"))
    code.append((f"8{loop_start:03X}", f"JUMP  0x{loop_start:03X} (volta ao laco)"))

    assert len(code) < 0x50, f"Codigo muito longo ({len(code)} palavras) para base .data 0x50."
    iter_insts = len(code) - loop_start
    # Prologo pula 0x01 (executa loop_start - 1 instrucoes); fim executa BEQ + HALT (+2)
    est_burst = (loop_start - 1) + count * iter_insts + 2

    lines = [
        f"// {name} - {desc}",
        f"// Perfil: Memory-bound | Iteracoes={count} | ColdBlocks={len(cold_blocks)} | Dirty={dirty_writes}",
        f".priority {priority}",
        f".burst {est_burst}",
        ".text",
    ]
    for idx, (hex_op, comment) in enumerate(code):
        lines.append(f"{hex_op} // 0x{idx:02X}: {comment}")

    lines.append(".data")
    lines.append("50 0003 // Hot block 5")
    lines.append("60 0005 // Hot block 6")
    for idx, cb in enumerate(cold_blocks, start=1):
        lines.append(f"{cb:02X} {idx:04X} // Cold block {cb >> 4}")
    lines.append("F0 0000 // Zero")
    lines.append("F1 0001 // Um")
    lines.append(f"F2 {count:04X} // Contador = {count}")
    return "\n".join(lines) + "\n"


def main() -> None:
    jobs = {
        "b01_heavy_cpu_low.txt": make_cpu_loop(
            "b01_heavy_cpu_low", count=80, priority=1, desc="CPU-bound longo, baixa prioridade (efeito comboio FCFS)"
        ),
        "b02_mem_hotcold_mid.txt": make_mem_hotcold_large(
            "b02_mem_hotcold_mid", count=10, priority=3,
            cold_blocks=[0x70, 0x80, 0x90, 0xA0, 0xB0, 0xC0], dirty_writes=False,
            desc="Memory-bound com forte localidade temporal (2 hot + 6 cold)"
        ),
        "b03_short_crit.txt": make_cpu_loop(
            "b03_short_crit", count=4, priority=8, desc="Job curto de prioridade critica"
        ),
        "b04_mem_dirty_high.txt": make_mem_hotcold_large(
            "b04_mem_dirty_high", count=8, priority=5,
            cold_blocks=[0x70, 0x80, 0x90, 0xA0], dirty_writes=True,
            desc="Memory-bound com escrita suja (dirty write-backs)"
        ),
        "b05_short_low.txt": make_cpu_loop(
            "b05_short_low", count=3, priority=1, desc="Job muito curto, baixa prioridade"
        ),
        "b06_heavy_mem_low.txt": make_mem_hotcold_large(
            "b06_heavy_mem_low", count=12, priority=2,
            cold_blocks=[0x70, 0x80, 0x90, 0xA0, 0xB0, 0xC0, 0xD0], dirty_writes=True,
            desc="Memory-bound pesado (2 hot + 7 cold com escrita)"
        ),
        "b07_med_cpu_high.txt": make_cpu_loop(
            "b07_med_cpu_high", count=30, priority=6, desc="CPU-bound medio, alta prioridade"
        ),
        "b08_short_mid.txt": make_cpu_loop(
            "b08_short_mid", count=5, priority=4, desc="Job curto, prioridade media"
        ),
        "b09_mem_locality_crit.txt": make_mem_hotcold_large(
            "b09_mem_locality_crit", count=8, priority=8,
            cold_blocks=[0x70, 0x80, 0x90, 0xA0, 0xB0], dirty_writes=False,
            desc="Memory-bound critico com alta localidade temporal"
        ),
        "b10_long_cpu_mid.txt": make_cpu_loop(
            "b10_long_cpu_mid", count=60, priority=3, desc="CPU-bound longo, prioridade media"
        ),
        "b11_short_high.txt": make_cpu_loop(
            "b11_short_high", count=2, priority=7, desc="Job muito curto, alta prioridade"
        ),
        "b12_mem_mixed_mid.txt": make_mem_hotcold_large(
            "b12_mem_mixed_mid", count=9, priority=4,
            cold_blocks=[0x70, 0x80, 0x90, 0xA0, 0xB0], dirty_writes=True,
            desc="Memory-bound misto com leitura e escrita"
        ),
    }

    for fname, content in jobs.items():
        (OUT_DIR / fname).write_text(content, encoding="utf-8")
    print(f"Gerados {len(jobs)} workloads de benchmark em {OUT_DIR}")


if __name__ == "__main__":
    main()
