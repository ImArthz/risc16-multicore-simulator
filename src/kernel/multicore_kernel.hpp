#ifndef MULTICORE_KERNEL_HPP
#define MULTICORE_KERNEL_HPP

#include "pcb.hpp"
#include "scheduler.hpp"
#include "../cpu/cpu.hpp"
#include "../memory/memory_manager.hpp"

#include <cstdint>
#include <string>
#include <vector>

/**
 * Parâmetros globais de uma rodada experimental do simulador multicore.
 */
struct SimulationConfig {
    uint32_t numCores = 4;
    SchedulingPolicy schedPolicy = SchedulingPolicy::RR;
    PreemptionMode preemptionMode = PreemptionMode::PREEMPTIVE;
    uint64_t quantum = 20;                ///< Quantum em ciclos ativos de CPU/RAM (exclui stalls de disco)
    uint64_t contextSwitchCost = 2;       ///< Overhead de troca de contexto em ciclos
    bool modelBusContention = true;       ///< Arbitragem determinística no barramento da RAM unificada
    uint64_t maxInstructionsPerJob = 1000000;
    MemoryConfig memoryConfig;
    std::string logDir = "logs/default";
    std::string experimentLabel = "default";
    bool quiet = false;
};

/**
 * Estado operacional e telemetria individual de cada núcleo RISC 16-bits.
 */
struct CoreMetrics {
    uint32_t coreId = 0;
    uint64_t busyCycles = 0;      ///< useful + stall + overhead
    uint64_t usefulCycles = 0;    ///< Ciclos efetivos de execução / RAM hit
    uint64_t stallCycles = 0;     ///< Ciclos bloqueados em falta de bloco (disco) ou barramento
    uint64_t overheadCycles = 0;  ///< Ciclos gastos em troca de contexto
    uint64_t idleCycles = 0;      ///< Ciclos ociosos (sem processo pronto)
    uint64_t instructionsExecuted = 0;
    uint64_t contextSwitches = 0;
    double utilizationPct = 0.0;  ///< busyCycles / makespan * 100
    double efficiencyPct = 0.0;   ///< usefulCycles / makespan * 100
};

/**
 * Relatório consolidado de uma simulação multicore completa.
 */
struct SimulationReport {
    SimulationConfig config;
    uint64_t totalMakespanCycles = 0;
    uint32_t totalJobs = 0;
    uint32_t completedJobs = 0;
    uint32_t failedJobs = 0;
    uint64_t totalInstructions = 0;
    uint64_t totalContextSwitches = 0;
    uint64_t totalBusContentionCycles = 0;

    // Métricas obrigatórias (trabalho final.pdf)
    double avgWaitingTime = 0.0;
    double avgTurnaroundTime = 0.0;
    double avgResponseTime = 0.0;
    double avgCpuUtilizationPct = 0.0;
    double avgCoreEfficiencyPct = 0.0;
    double throughputJobsPer1kCycles = 0.0; ///< (completedJobs / makespan) * 1000
    double throughputIPC = 0.0;             ///< totalInstructions / makespan

    MemoryStats memoryStats;
    std::vector<PCB> pcbs;
    std::vector<CoreMetrics> coreMetrics;
};

/**
 * MulticoreKernel - Motor de Simulação Multicore Determinístico (Ciclos Discretos)
 *
 * Garante:
 * 1. Lote fechado carregado integralmente do disco em t = 0 (proibida admissão
 *    dinâmica de novos processos após o início da simulação).
 * 2. n núcleos independentes compartilhando uma única memória principal unificada
 *    (TanenbaumMemoryManager).
 * 3. Execução determinística em ciclos discretos, preempção por quantum com
 *    salvamento/restauração de CPUContext e coleta exata de métricas/logs.
 */
class MulticoreKernel {
private:
    struct CoreUnit {
        uint32_t coreId = 0;
        CPU cpu;
        int activePcbIdx = -1;
        uint64_t busyRemaining = 0;
        uint64_t pendingUsefulCycles = 0;
        uint64_t csOverheadRemaining = 0;
        bool pendingHalt = false;
        CoreMetrics metrics;
    };

    SimulationConfig config;
    TanenbaumMemoryManager mmu;
    Scheduler scheduler;
    std::vector<CoreUnit> cores;
    std::vector<PCB> pcbs;
    bool batchLoaded = false;
    bool batchLocked = false;
    uint64_t globalCycle = 0;
    uint64_t totalBusContentionCycles = 0;

    bool allProcessesFinished() const;

public:
    explicit MulticoreKernel(const SimulationConfig& cfg);

    /**
     * Carrega todo o lote inicial diretamente do disco antes do início da simulação.
     * Trava a tabela de processos para impedir novas admissões durante a execução.
     */
    bool loadBatchFromDisk(const std::vector<std::string>& jobFiles);

    /**
     * Carrega um lote a partir de estruturas JobData já construídas (útil para testes unitários).
     */
    void loadBatchFromJobs(const std::vector<JobData>& jobs);

    /**
     * Tenta admitir dinamicamente um processo durante a execução — estritamente proibido
     * pela especificação; lança std::logic_error se o lote já estiver travado.
     */
    void admitProcessRuntime(const JobData& job);

    /** Executa o lote até a conclusão de todos os processos e retorna o relatório consolidado. */
    SimulationReport run();

    /** Exporta logs legíveis (.log) e arquivos tabulares (.csv) para análise e gráficos IEEE. */
    static void exportLogs(const SimulationReport& report, const std::string& logDir,
                           const std::string& appendSummaryCsv = "");

    /** Imprime resumo executivo no terminal. */
    static void printSummary(const SimulationReport& report);

    const TanenbaumMemoryManager& getMMU() const noexcept { return mmu; }
    const std::vector<PCB>& getPCBs() const noexcept { return pcbs; }
};

#endif // MULTICORE_KERNEL_HPP
