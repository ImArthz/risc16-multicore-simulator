#ifndef SCHEDULER_HPP
#define SCHEDULER_HPP

#include "pcb.hpp"
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

/**
 * Políticas de escalonamento exigidas em trabalho final.pdf.
 */
enum class SchedulingPolicy {
    FCFS,     ///< First Come, First Served
    SJN,      ///< Shortest Job Next (em lote fechado sem chegadas dinâmicas, SRTN equivale a SJN)
    RR,       ///< Round Robin (alternância circular com quantum)
    PRIORITY  ///< Escalonamento por Prioridade (maior valor = maior prioridade)
};

/**
 * Modos experimentais exigidos: não preemptivo vs. preemptivo (com quantum).
 */
enum class PreemptionMode {
    NON_PREEMPTIVE,
    PREEMPTIVE
};

/**
 * Escalonador SMP (fila global determinística) para distribuição de processos
 * entre n núcleos de processamento.
 */
class Scheduler {
private:
    SchedulingPolicy policy;
    PreemptionMode mode;
    std::deque<std::size_t> readyQueue;

public:
    Scheduler(SchedulingPolicy policy = SchedulingPolicy::FCFS,
              PreemptionMode mode = PreemptionMode::NON_PREEMPTIVE);

    void configure(SchedulingPolicy newPolicy, PreemptionMode newMode);
    void clear();

    void enqueue(std::size_t pcbIndex);
    bool empty() const noexcept { return readyQueue.empty(); }
    std::size_t size() const noexcept { return readyQueue.size(); }

    /**
     * Seleciona e remove da fila de prontos o próximo processo segundo a política ativa.
     */
    std::size_t selectNext(const std::vector<PCB>& pcbs);

    /**
     * Avalia se o processo em execução deve sofrer preempção ao término de uma instrução,
     * respeitando o modo (não preemptivo vs. preemptivo) e o quantum configurado.
     */
    bool shouldPreempt(const PCB& runningPcb, const std::vector<PCB>& pcbs,
                       uint64_t quantum) const;

    SchedulingPolicy getPolicy() const noexcept { return policy; }
    PreemptionMode getMode() const noexcept { return mode; }

    static std::string policyToString(SchedulingPolicy p);
    static std::string modeToString(PreemptionMode m);
};

#endif // SCHEDULER_HPP
