#ifndef PCB_HPP
#define PCB_HPP

#include "../cpu/registers/register_bank.hpp"
#include <cstdint>
#include <limits>
#include <string>

/**
 * Estados do ciclo de vida de um processo no simulador em lote fechado.
 */
enum class ProcessState {
    NEW,
    READY,
    RUNNING,
    TERMINATED,
    ERROR
};

inline std::string processStateToString(ProcessState state) {
    switch (state) {
    case ProcessState::NEW:        return "NEW";
    case ProcessState::READY:      return "READY";
    case ProcessState::RUNNING:    return "RUNNING";
    case ProcessState::TERMINATED: return "TERMINATED";
    case ProcessState::ERROR:      return "ERROR";
    }
    return "UNKNOWN";
}

/**
 * Bloco de Controle de Processo (PCB — Process Control Block, Tanenbaum Cap. 2).
 * Armazena identidade, prioridade, estimativa de burst, contexto de hardware
 * completo (R0..R7, PC, IR) para troca de contexto e telemetria por processo.
 */
struct PCB {
    int pid = 0;
    std::string name;
    int priority = 1;                ///< Prioridade base (maior valor = maior prioridade)
    int effectivePriority = 1;       ///< Prioridade efetiva considerando envelhecimento (aging)
    uint64_t readyAgeCycles = 0;     ///< Ciclos acumulados em READY desde a última promoção ou despacho
    uint64_t estimatedBurst = 1;     ///< Estimativa inicial (instruções) usada pelo SJN
    uint64_t remainingEstimate = 1;  ///< Trabalho restante estimado (SJN preemptivo / SRTN)
    ProcessState state = ProcessState::NEW;

    // Contexto de hardware salvo/restaurado nas trocas de contexto
    CPUContext context{{0, 0, 0, 0, 0, 0, 0, 0}, 0, 0};

    // Controle de escalonamento
    int assignedCore = -1;
    uint64_t quantumUsed = 0;

    // Telemetria temporal (em ciclos globais)
    uint64_t arrivalCycle = 0; ///< Sempre 0 em lote fechado determinístico
    uint64_t firstRunCycle = std::numeric_limits<uint64_t>::max();
    uint64_t finishCycle = 0;
    uint64_t waitingCycles = 0;
    uint64_t runningCycles = 0;
    uint64_t stallCycles = 0;

    // Telemetria de execução e memória
    uint64_t instructionsExecuted = 0;
    uint64_t contextSwitches = 0;
    uint64_t memAccesses = 0;
    uint64_t memHits = 0;
    uint64_t memFaults = 0;
    uint64_t memEvictions = 0;
    uint64_t dirtyWriteBacks = 0;

    std::string errorMessage;

    uint64_t turnaroundTime() const {
        return finishCycle >= arrivalCycle ? (finishCycle - arrivalCycle) : 0;
    }

    uint64_t responseTime() const {
        return (firstRunCycle != std::numeric_limits<uint64_t>::max() &&
                firstRunCycle >= arrivalCycle)
                   ? (firstRunCycle - arrivalCycle)
                   : 0;
    }
};

#endif // PCB_HPP
