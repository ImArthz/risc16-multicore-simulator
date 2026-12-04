# Simulador Multicore RISC 16-bits (Sistemas Operacionais Modernos — CEFET-MG)

[![Baixar Artigo IEEE (PDF)](https://img.shields.io/badge/Baixar_Artigo_IEEE-PDF-B31B1B?style=for-the-badge&logo=adobeacrobatreader&logoColor=white)](https://imarthz.github.io/risc16-multicore-simulator/artigo-ieee-risc16-multicore.pdf)
[![Acessar GitHub Pages](https://img.shields.io/badge/GitHub_Pages-Resultados_%26_Gr%C3%A1ficos-0A66C2?style=for-the-badge&logo=githubpages&logoColor=white)](https://imarthz.github.io/risc16-multicore-simulator/)
[![Build & Pages](https://github.com/ImArthz/risc16-multicore-simulator/actions/workflows/pages.yml/badge.svg)](https://github.com/ImArthz/risc16-multicore-simulator/actions/workflows/pages.yml)

Simulador multicore determinístico (`n` núcleos SMP) construído a partir do simulador single-core RISC 16-bits da disciplina. O projeto implementa gerenciamento de memória unificada no modelo de Tanenbaum (bit-slicing `bloco | deslocamento`, proteção de segmentos `.text`/`.data`, backing store em disco e substituição FIFO e LRU) e quatro políticas de escalonamento de processos (FCFS, SJN, Round Robin e Prioridade) nos modos não preemptivo e preemptivo.

> Disciplina: Sistemas Operacionais Modernos — Prof. Michel Pires da Silva (DECOM-DV / CEFET-MG)
> Autor: Arthur de Oliveira Mendonça (`Mendoncaoarthur@gmail.com`)

A cada push na branch `main`, o workflow em `.github/workflows/pages.yml` compila o simulador, executa as 8 suítes de testes em C++17, gera o PDF oficial do artigo IEEE (`article/main.tex`) e publica automaticamente a página com os resultados e o download direto do PDF no GitHub Pages.

## Estrutura do Projeto

```text
risc16-multicore-simulator/
├── .github/workflows/pages.yml       # CI: testes C++17, compilação LaTeX e deploy no Pages
├── main.cpp                          # CLI multicore e modo --baseline legado
├── Makefile                          # Build Linux (make) e Windows MinGW (mingw32-make)
├── requirements.txt                  # Dependências Python para geração dos gráficos
├── article/
│   ├── main.tex                      # Artigo científico no template IEEEtran
│   ├── references.bib                # Referências BibTeX
│   └── figures/                      # Figuras vetoriais (.pdf) e raster (.png) dos experimentos
├── site/
│   └── index.html                    # Página estática publicada no GitHub Pages
├── src/
│   ├── defines.hpp                   # ISA RISC 16-bits (LOAD, STORE, ADD, SUB, AND, OR, BEQ, JUMP, HALT)
│   ├── memory.{hpp,cpp}              # Interface legada preservada para testes de regressão
│   ├── memory/
│   │   ├── memory_bus.hpp            # Interface polimórfica IMemoryBus
│   │   └── memory_manager.{hpp,cpp}  # MMU Tanenbaum: bit-slicing, proteção, FIFO/LRU, write-back
│   ├── kernel/
│   │   ├── pcb.hpp                   # Process Control Block (PCB) e estados
│   │   ├── scheduler.{hpp,cpp}       # Escalonadores FCFS, SJN, RR e Prioridade (NP e P)
│   │   └── multicore_kernel.{hpp,cpp}# Kernel multicore por ciclos discretos e exportação LOG/CSV
│   └── cpu/                          # CPU modular: RegisterBank (CPUContext), ULA e ControlUnit
├── loader/                           # Parser (.text/.data/.priority/.burst), BatchManager legado
├── tests/
│   ├── job1_soma.txt ... job3_loop.txt  # Jobs clássicos compatíveis com o baseline
│   ├── benchmark/                       # Lote fechado heterogêneo de 12 workloads (CPU/Memory-bound)
│   ├── teste_mmu_tanenbaum.cpp          # Testes da MMU (bit-slicing, proteção, dirty WB, Belady)
│   └── teste_multicore_kernel.cpp       # Testes de lote fechado, 4 políticas, preempção e determinismo
├── experiments/
│   ├── results.csv                      # Resultados consolidados das 108 simulações (inclui calibração e aging)
│   ├── baseline_legacy.json             # Métricas do executor --baseline legado sobre os 12 workloads
│   └── analysis_summary.json            # Sumário numérico extraído dos experimentos
└── scripts/
    ├── generate_benchmarks.py           # Gera os 12 programas de teste do lote
    └── run_experiments_and_plot.py      # Executa os experimentos e gera os gráficos em experiments/figures/
```

## Compilação e Execução

### Pré-requisitos
- Compilador C++17 (`g++` com suporte a `-std=c++17`)
- `make` (Linux/macOS/WSL) ou `mingw32-make` (Windows MinGW-w64 / WinLibs)
- Python 3 com `matplotlib`, `numpy` e `pandas` (opcional, apenas para regerar gráficos)

### Compilar
```bash
# Linux / macOS / WSL
make clean && make

# Windows (MinGW-w64 / WinLibs)
mingw32-make clean && mingw32-make
```

### Testes
Executa as 8 suítes automatizadas (6 legadas do baseline, MMU Tanenbaum e Kernel Multicore):
```bash
make test          # Linux
mingw32-make test  # Windows
```

### Executar o Simulador
```bash
# Modo multicore padrão (4 núcleos, RR preemptivo, LRU, 16 molduras)
./simulador

# Modo single-core legado (baseline original)
./simulador --baseline

# Exemplo parametrizado sobre o lote de 12 benchmarks (em PowerShell/CMD use .\simulador.exe em uma única linha)
./simulador --cores 4 --policy rr --mode preemptive --quantum 20 --cs-cost 2 \
            --mem-policy lru --frames 32 --offset-bits 4 --trace --self-check \
            --log-dir logs/exp_4c_rr_lru \
            tests/benchmark/*.txt
```

### Opções de Linha de Comando (`--help`)
| Flag | Descrição | Padrão |
| :--- | :--- | :---: |
| `--cores <N>` | Número de núcleos SMP compartilhando a RAM unificada | `4` |
| `--policy <pol>` | `fcfs`, `sjn`, `rr` ou `priority` | `rr` |
| `--mode <modo>` | `non-preemptive` ou `preemptive` | `preemptive` |
| `--quantum <Q>` | Fatia de tempo (`quantum`) em ciclos ativos de CPU/RAM | `20` |
| `--cs-cost <C>` | Custo de salvamento/restauração de contexto (ciclos) | `2` |
| `--aging <A>` | Envelhecimento para `PRIORITY`: incrementa prioridade efetiva a cada `A` ciclos em `READY` (`0` desativa) | `0` |
| `--mem-policy <mp>` | Política de substituição de molduras: `fifo` ou `lru` | `lru` |
| `--frames <F>` | Número de molduras físicas de usuário na RAM unificada | `16` |
| `--offset-bits <K>` | Bits de deslocamento interno (tamanho do bloco = 2^K palavras) | `4` |
| `--ram-latency <L>` | Latência de acesso à RAM (ciclos) | `1` |
| `--disk-latency <D>` | Latência de leitura/write-back em disco (ciclos) | `50` |
| `--bus-contention <0\|1>` | Ativa (1) ou desativa (0) contenção no barramento de memória | `1` |
| `--trace` | Exporta linha do tempo por núcleo (`timeline.csv`) para diagrama de Gantt | *desligado* |
| `--self-check` | Audita paridade bit-a-bit (`R0..R7`, `PC` e RAM lógica) contra o executor legado | *desligado* |
| `--log-dir <dir>` | Pasta de saída (`simulation.log`, `summary.csv`, `processes.csv`, `cores.csv`) | `logs/default` |
| `--append-csv <arq>` | Anexa a linha de resumo ao CSV mestre especificado | *vazio* |
| `--label <nome>` | Rótulo identificador do experimento nos logs e CSVs | `default` |
| `--quiet` | Suprime a impressão do resumo no terminal | *desligado* |
| `--baseline` | Executa o modo single-core legado (`BatchManager`) | *desligado* |

## Reprodução dos Experimentos
Requer Python 3 com os pacotes listados em `requirements.txt`:
```bash
pip install -r requirements.txt
python3 scripts/generate_benchmarks.py
python3 scripts/run_experiments_and_plot.py
```
Os resultados consolidados são salvos em `experiments/results.csv` e os gráficos (`.pdf` e `.png`, 300 DPI) em `experiments/figures/`.
