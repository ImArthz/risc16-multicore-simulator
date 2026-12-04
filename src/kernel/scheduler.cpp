#include "scheduler.hpp"

#include <stdexcept>

Scheduler::Scheduler(SchedulingPolicy p, PreemptionMode m)
    : policy(p), mode(m) {}

void Scheduler::configure(SchedulingPolicy newPolicy, PreemptionMode newMode) {
    policy = newPolicy;
    mode = newMode;
    readyQueue.clear();
}

void Scheduler::clear() {
    readyQueue.clear();
}

void Scheduler::enqueue(std::size_t pcbIndex) {
    readyQueue.push_back(pcbIndex);
}

std::size_t Scheduler::selectNext(const std::vector<PCB>& pcbs) {
    if (readyQueue.empty()) {
        throw std::runtime_error("Scheduler::selectNext chamado com fila de prontos vazia.");
    }

    if (policy == SchedulingPolicy::FCFS || policy == SchedulingPolicy::RR) {
        std::size_t idx = readyQueue.front();
        readyQueue.pop_front();
        return idx;
    }

    if (policy == SchedulingPolicy::SJN) {
        std::size_t bestPos = 0;
        for (std::size_t pos = 1; pos < readyQueue.size(); ++pos) {
            const PCB& cand = pcbs[readyQueue[pos]];
            const PCB& best = pcbs[readyQueue[bestPos]];
            const uint64_t candKey =
                (mode == PreemptionMode::PREEMPTIVE) ? cand.remainingEstimate : cand.estimatedBurst;
            const uint64_t bestKey =
                (mode == PreemptionMode::PREEMPTIVE) ? best.remainingEstimate : best.estimatedBurst;

            if (candKey < bestKey) {
                bestPos = pos;
            }
        }
        std::size_t chosen = readyQueue[bestPos];
        readyQueue.erase(readyQueue.begin() + static_cast<std::ptrdiff_t>(bestPos));
        return chosen;
    }

    // SchedulingPolicy::PRIORITY (maior valor = maior prioridade efetiva; empate preserva ordem FIFO na fila)
    std::size_t bestPos = 0;
    for (std::size_t pos = 1; pos < readyQueue.size(); ++pos) {
        const PCB& cand = pcbs[readyQueue[pos]];
        const PCB& best = pcbs[readyQueue[bestPos]];
        if (cand.effectivePriority > best.effectivePriority) {
            bestPos = pos;
        }
    }
    std::size_t chosen = readyQueue[bestPos];
    readyQueue.erase(readyQueue.begin() + static_cast<std::ptrdiff_t>(bestPos));
    return chosen;
}

bool Scheduler::shouldPreempt(const PCB& runningPcb, const std::vector<PCB>& pcbs,
                              uint64_t quantum) const {
    if (mode == PreemptionMode::NON_PREEMPTIVE) {
        return false;
    }
    if (quantum == 0 || runningPcb.quantumUsed < quantum) {
        return false;
    }
    if (readyQueue.empty()) {
        return false;
    }

    if (policy == SchedulingPolicy::RR || policy == SchedulingPolicy::FCFS) {
        return true;
    }

    if (policy == SchedulingPolicy::SJN) {
        for (std::size_t idx : readyQueue) {
            if (pcbs[idx].remainingEstimate < runningPcb.remainingEstimate) {
                return true;
            }
        }
        return false;
    }

    // SchedulingPolicy::PRIORITY: alterna se existir processo pronto com prioridade efetiva >= atual
    for (std::size_t idx : readyQueue) {
        if (pcbs[idx].effectivePriority >= runningPcb.effectivePriority) {
            return true;
        }
    }
    return false;
}

std::string Scheduler::policyToString(SchedulingPolicy p) {
    switch (p) {
    case SchedulingPolicy::FCFS:     return "FCFS";
    case SchedulingPolicy::SJN:      return "SJN";
    case SchedulingPolicy::RR:       return "RR";
    case SchedulingPolicy::PRIORITY: return "PRIORITY";
    }
    return "UNKNOWN";
}

std::string Scheduler::modeToString(PreemptionMode m) {
    switch (m) {
    case PreemptionMode::NON_PREEMPTIVE: return "NON_PREEMPTIVE";
    case PreemptionMode::PREEMPTIVE:     return "PREEMPTIVE";
    }
    return "UNKNOWN";
}
