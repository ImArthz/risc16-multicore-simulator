#include "multicore_kernel.hpp"
#include "../../loader/parser.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

namespace fs = std::filesystem;

namespace {

std::string csvEscape(const std::string& field) {
    if (field.find_first_of(",\"\r\n") == std::string::npos) {
        return field;
    }
    std::string escaped = "\"";
    for (char ch : field) {
        if (ch == '"') {
            escaped += "\"\"";
        } else {
            escaped += ch;
        }
    }
    escaped += '"';
    return escaped;
}

void ensureStreamGood(const std::ofstream& out, const fs::path& filePath) {
    if (!out.is_open() || !out.good()) {
        throw std::runtime_error("Falha de E/S ao gravar arquivo de log/CSV: " + filePath.string());
    }
}

} // namespace

MulticoreKernel::MulticoreKernel(const SimulationConfig& cfg)
    : config(cfg),
      mmu(cfg.memoryConfig),
      scheduler(cfg.schedPolicy, cfg.preemptionMode) {
    if (config.numCores == 0) {
        throw std::invalid_argument("MulticoreKernel: numCores deve ser >= 1.");
    }
    if (config.preemptionMode == PreemptionMode::PREEMPTIVE && config.quantum == 0) {
        throw std::invalid_argument("MulticoreKernel: quantum deve ser >= 1 no modo preemptivo.");
    }
    cores.resize(config.numCores);
    for (uint32_t c = 0; c < config.numCores; ++c) {
        cores[c].coreId = c;
        cores[c].metrics.coreId = c;
    }
}

bool MulticoreKernel::loadBatchFromDisk(const std::vector<std::string>& jobFiles) {
    if (batchLocked) {
        throw std::logic_error(
            "Violacao de lote fechado: entrada de novos processos durante a execucao e proibida.");
    }

    std::vector<JobData> loadedJobs;
    loadedJobs.reserve(jobFiles.size());

    for (std::size_t i = 0; i < jobFiles.size(); ++i) {
        JobData job;
        if (!JobParser::carregarArquivo(jobFiles[i], job)) {
            std::cerr << "[Kernel] Falha ao carregar job do disco: " << jobFiles[i] << std::endl;
            return false;
        }
        job.id = static_cast<int>(i) + 1;
        loadedJobs.push_back(std::move(job));
    }

    loadBatchFromJobs(loadedJobs);
    return true;
}

void MulticoreKernel::loadBatchFromJobs(const std::vector<JobData>& jobs) {
    if (batchLocked) {
        throw std::logic_error(
            "Violacao de lote fechado: entrada de novos processos durante a execucao e proibida.");
    }

    mmu.reset();
    scheduler.configure(config.schedPolicy, config.preemptionMode);
    pcbs.clear();
    globalCycle = 0;
    totalBusContentionCycles = 0;

    for (uint32_t c = 0; c < config.numCores; ++c) {
        cores[c].cpu.reset();
        cores[c].activePcbIdx = -1;
        cores[c].busyRemaining = 0;
        cores[c].pendingUsefulCycles = 0;
        cores[c].csOverheadRemaining = 0;
        cores[c].pendingHalt = false;
        cores[c].metrics = CoreMetrics{};
        cores[c].metrics.coreId = c;
    }

    std::unordered_set<int> usedPids;
    int nextAutoPid = 1;

    pcbs.reserve(jobs.size());
    for (std::size_t i = 0; i < jobs.size(); ++i) {
        const JobData& job = jobs[i];
        int assignedPid = job.id;
        if (assignedPid <= 0 || usedPids.count(assignedPid) > 0) {
            while (usedPids.count(nextAutoPid) > 0) {
                ++nextAutoPid;
            }
            assignedPid = nextAutoPid++;
        }
        usedPids.insert(assignedPid);

        PCB pcb;
        pcb.pid = assignedPid;
        if (job.nomeArquivo.empty()) {
            pcb.name = "job_" + std::to_string(pcb.pid);
        } else {
            const std::string base = fs::path(job.nomeArquivo).filename().string();
            pcb.name = base.empty() ? job.nomeArquivo : base;
        }
        pcb.priority = job.priority;
        pcb.estimatedBurst = (job.estimatedBurst > 0)
                                 ? job.estimatedBurst
                                 : std::max<uint64_t>(1, static_cast<uint64_t>(job.instrucoes.size()));
        pcb.remainingEstimate = pcb.estimatedBurst;
        pcb.state = ProcessState::READY;
        pcb.context = CPUContext{{0, 0, 0, 0, 0, 0, 0, 0}, 0, 0}; // PC lógico inicia em 0x0000
        pcb.arrivalCycle = 0;

        mmu.registerProcess(pcb.pid, job);
        pcbs.push_back(std::move(pcb));
        scheduler.enqueue(pcbs.size() - 1);
    }

    batchLoaded = true;
    batchLocked = true; // Trava definitivamente a entrada de novos processos
}

void MulticoreKernel::admitProcessRuntime(const JobData& /*job*/) {
    if (batchLocked) {
        throw std::logic_error(
            "Violacao de lote fechado: entrada de novos processos durante a execucao e proibida.");
    }
    throw std::logic_error("Use loadBatchFromDisk/loadBatchFromJobs antes de iniciar a simulacao.");
}

bool MulticoreKernel::allProcessesFinished() const {
    for (const auto& pcb : pcbs) {
        if (pcb.state != ProcessState::TERMINATED && pcb.state != ProcessState::ERROR) {
            return false;
        }
    }
    return true;
}

SimulationReport MulticoreKernel::run() {
    if (!batchLoaded) {
        throw std::logic_error("MulticoreKernel::run chamado antes de carregar o lote inicial.");
    }

    if (!config.quiet) {
        if (config.schedPolicy == SchedulingPolicy::RR &&
            config.preemptionMode == PreemptionMode::NON_PREEMPTIVE) {
            std::cout << "[Aviso Conceitual] Round Robin (RR) e intrinsecamente preemptivo; "
                         "no modo nao preemptivo degenera para ordem FCFS (quantum infinito)."
                      << std::endl;
        } else if (config.schedPolicy == SchedulingPolicy::FCFS &&
                   config.preemptionMode == PreemptionMode::PREEMPTIVE) {
            std::cout << "[Aviso Conceitual] FCFS submetido ao modo preemptivo com quantum "
                         "degenera para alternancia circular (Round Robin)."
                      << std::endl;
        } else if (config.schedPolicy == SchedulingPolicy::SJN &&
                   config.preemptionMode == PreemptionMode::PREEMPTIVE) {
            std::cout << "[Aviso Conceitual] Em lote fechado sem chegadas dinamicas, "
                         "SJN preemptivo (SRTN) reduz-se ao SJN nao preemptivo (0 preempcoes)."
                      << std::endl;
        }
    }

    // Laço determinístico de ciclos discretos para os n núcleos
    while (!allProcessesFinished()) {
        // 1. Despacho de processos prontos para núcleos ociosos
        for (uint32_t c = 0; c < config.numCores; ++c) {
            CoreUnit& core = cores[c];
            if (core.activePcbIdx == -1 && core.csOverheadRemaining == 0 && !scheduler.empty()) {
                std::size_t idx = scheduler.selectNext(pcbs);
                PCB& pcb = pcbs[idx];
                core.activePcbIdx = static_cast<int>(idx);
                core.busyRemaining = 0;
                core.pendingUsefulCycles = 0;
                core.pendingHalt = false;

                pcb.state = ProcessState::RUNNING;
                pcb.assignedCore = static_cast<int>(c);
                pcb.quantumUsed = 0;
                if (pcb.firstRunCycle == std::numeric_limits<uint64_t>::max()) {
                    pcb.firstRunCycle = globalCycle;
                }
                core.cpu.loadContext(pcb.context);
            }
        }

        // 2. Emissão de instrução nos núcleos prontos (com arbitragem determinística do barramento)
        uint64_t busQueueDelay = 0;
        for (uint32_t c = 0; c < config.numCores; ++c) {
            CoreUnit& core = cores[c];
            if (core.activePcbIdx != -1 && core.busyRemaining == 0 && core.csOverheadRemaining == 0) {
                PCB& pcb = pcbs[static_cast<std::size_t>(core.activePcbIdx)];

                if (pcb.instructionsExecuted >= config.maxInstructionsPerJob) {
                    pcb.state = ProcessState::ERROR;
                    pcb.errorMessage = "Limite maximo de instrucoes excedido (possivel laco infinito).";
                    pcb.finishCycle = globalCycle;
                    pcb.assignedCore = -1;
                    pcb.context = core.cpu.saveContext();
                    mmu.releaseProcessFrames(pcb.pid);
                    core.activePcbIdx = -1;
                    continue;
                }

                StepOutcome out = core.cpu.stepWithBus(mmu, pcb.pid, globalCycle);

                // Contabiliza acessos já ocorridos na MMU mesmo se EXECUTE gerar exceção
                pcb.memAccesses += out.memAccesses;
                pcb.memHits += out.memHits;
                pcb.memFaults += out.memFaults;
                pcb.memEvictions += out.memEvictions;
                pcb.dirtyWriteBacks += out.dirtyWriteBacks;

                if (out.error) {
                    pcb.state = ProcessState::ERROR;
                    pcb.errorMessage = out.errorMessage;
                    pcb.finishCycle = globalCycle;
                    pcb.assignedCore = -1;
                    pcb.context = core.cpu.saveContext();
                    mmu.releaseProcessFrames(pcb.pid);
                    core.activePcbIdx = -1;
                    continue;
                }

                pcb.instructionsExecuted++;
                core.metrics.instructionsExecuted++;

                if (pcb.remainingEstimate > 0) {
                    pcb.remainingEstimate--;
                }

                uint64_t contention = 0;
                if (config.modelBusContention && out.memAccesses > 0) {
                    contention = busQueueDelay;
                    busQueueDelay += out.memAccesses;
                    totalBusContentionCycles += contention;
                }

                const uint64_t totalInstrCycles = std::max<uint64_t>(1, out.totalCycles + contention);
                core.busyRemaining = totalInstrCycles;
                core.pendingUsefulCycles = std::min<uint64_t>(out.ramCycles, totalInstrCycles);
                core.pendingHalt = out.halted;
            }
        }

        if (allProcessesFinished()) {
            break;
        }

        // 3. Avanço de 1 ciclo discreto e contabilização de espera, execução, stall e overhead
        for (auto& pcb : pcbs) {
            if (pcb.state == ProcessState::READY) {
                pcb.waitingCycles++;
            }
        }

        for (uint32_t c = 0; c < config.numCores; ++c) {
            CoreUnit& core = cores[c];

            if (core.csOverheadRemaining > 0) {
                core.csOverheadRemaining--;
                core.metrics.overheadCycles++;
                core.metrics.busyCycles++;
                continue;
            }

            if (core.activePcbIdx != -1 && core.busyRemaining > 0) {
                PCB& pcb = pcbs[static_cast<std::size_t>(core.activePcbIdx)];
                core.busyRemaining--;
                core.metrics.busyCycles++;

                if (core.pendingUsefulCycles > 0) {
                    core.pendingUsefulCycles--;
                    core.metrics.usefulCycles++;
                    pcb.runningCycles++;
                    // Quantum consome apenas ciclos ativos de CPU/RAM, preservando a escala frente a stalls de disco
                    pcb.quantumUsed++;
                } else {
                    core.metrics.stallCycles++;
                    pcb.stallCycles++;
                }

                if (core.busyRemaining == 0) {
                    pcb.context = core.cpu.saveContext();
                    if (core.pendingHalt) {
                        pcb.state = ProcessState::TERMINATED;
                        pcb.finishCycle = globalCycle + 1;
                        pcb.assignedCore = -1;
                        mmu.releaseProcessFrames(pcb.pid);
                        core.activePcbIdx = -1;
                        core.pendingHalt = false;
                    } else if (scheduler.shouldPreempt(pcb, pcbs, config.quantum)) {
                        pcb.state = ProcessState::READY;
                        pcb.assignedCore = -1;
                        pcb.contextSwitches++;
                        scheduler.enqueue(static_cast<std::size_t>(core.activePcbIdx));

                        core.activePcbIdx = -1;
                        core.metrics.contextSwitches++;
                        core.csOverheadRemaining = config.contextSwitchCost;
                    } else if (config.preemptionMode == PreemptionMode::PREEMPTIVE &&
                               config.quantum > 0 && pcb.quantumUsed >= config.quantum) {
                        pcb.quantumUsed = 0;
                    }
                }
            } else {
                core.metrics.idleCycles++;
            }
        }

        globalCycle++;
    }

    // 4. Consolidação do Relatório Final
    SimulationReport report;
    report.config = config;
    report.totalMakespanCycles = globalCycle;
    report.totalJobs = static_cast<uint32_t>(pcbs.size());
    report.totalBusContentionCycles = totalBusContentionCycles;
    report.memoryStats = mmu.getStats();
    report.pcbs = pcbs;

    double sumWait = 0.0;
    double sumTurnaround = 0.0;
    double sumResponse = 0.0;

    for (const auto& pcb : pcbs) {
        report.totalInstructions += pcb.instructionsExecuted;
        report.totalContextSwitches += pcb.contextSwitches;
        if (pcb.state == ProcessState::TERMINATED) {
            report.completedJobs++;
            sumWait += static_cast<double>(pcb.waitingCycles);
            sumTurnaround += static_cast<double>(pcb.turnaroundTime());
            sumResponse += static_cast<double>(pcb.responseTime());
        } else {
            report.failedJobs++;
        }
    }

    if (report.completedJobs > 0) {
        report.avgWaitingTime = sumWait / static_cast<double>(report.completedJobs);
        report.avgTurnaroundTime = sumTurnaround / static_cast<double>(report.completedJobs);
        report.avgResponseTime = sumResponse / static_cast<double>(report.completedJobs);
    }

    double sumUtil = 0.0;
    double sumEff = 0.0;
    report.coreMetrics.reserve(config.numCores);

    for (uint32_t c = 0; c < config.numCores; ++c) {
        CoreMetrics cm = cores[c].metrics;
        if (report.totalMakespanCycles > 0) {
            cm.utilizationPct = (static_cast<double>(cm.busyCycles) /
                                 static_cast<double>(report.totalMakespanCycles)) *
                                100.0;
            cm.efficiencyPct = (static_cast<double>(cm.usefulCycles) /
                                static_cast<double>(report.totalMakespanCycles)) *
                               100.0;
        }
        sumUtil += cm.utilizationPct;
        sumEff += cm.efficiencyPct;
        report.coreMetrics.push_back(cm);
    }

    report.avgCpuUtilizationPct = sumUtil / static_cast<double>(config.numCores);
    report.avgCoreEfficiencyPct = sumEff / static_cast<double>(config.numCores);

    if (report.totalMakespanCycles > 0) {
        report.throughputJobsPer1kCycles =
            (static_cast<double>(report.completedJobs) /
             static_cast<double>(report.totalMakespanCycles)) *
            1000.0;
        report.throughputIPC =
            static_cast<double>(report.totalInstructions) /
            static_cast<double>(report.totalMakespanCycles);
    }

    return report;
}

void MulticoreKernel::printSummary(const SimulationReport& r) {
    std::cout << "====================================================================\n";
    std::cout << "[SIMULADOR MULTICORE RISC 16-BITS - MODELO TANENBAUM]\n";
    std::cout << "Nucleos: " << r.config.numCores
              << " | Politica: " << Scheduler::policyToString(r.config.schedPolicy)
              << " | Modo: " << Scheduler::modeToString(r.config.preemptionMode)
              << " | Quantum: " << r.config.quantum
              << " | CS Cost: " << r.config.contextSwitchCost << "\n";
    std::cout << "Memoria: " << TanenbaumMemoryManager::policyToString(r.config.memoryConfig.policy)
              << " | Molduras Usuario: " << r.config.memoryConfig.userFrames
              << " | Offset Bits: " << static_cast<int>(r.config.memoryConfig.offsetBits)
              << " (Bloco = " << (1u << r.config.memoryConfig.offsetBits) << " palavras de "
              << static_cast<int>(r.config.memoryConfig.wordBits) << " bits)\n";
    std::cout << "--------------------------------------------------------------------\n";
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "Jobs Concluidos / Total      : " << r.completedJobs << " / " << r.totalJobs
              << " (Falhas: " << r.failedJobs << ")\n";
    std::cout << "Makespan Global (ciclos)     : " << r.totalMakespanCycles << "\n";
    std::cout << "Instrucoes Executadas        : " << r.totalInstructions << "\n";
    std::cout << "Trocas de Contexto           : " << r.totalContextSwitches << "\n";
    std::cout << "Tempo Medio de Espera (WT)   : " << r.avgWaitingTime << " ciclos\n";
    std::cout << "Tempo Medio de Retorno (TT)  : " << r.avgTurnaroundTime << " ciclos\n";
    std::cout << "Tempo Medio de Resposta (RT) : " << r.avgResponseTime << " ciclos\n";
    std::cout << "Utilizacao Media da CPU      : " << r.avgCpuUtilizationPct << " %\n";
    std::cout << "Eficiencia Media por Nucleo  : " << r.avgCoreEfficiencyPct << " %\n";
    std::cout << "Throughput Global            : " << r.throughputJobsPer1kCycles
              << " jobs/1000 ciclos (" << std::setprecision(4) << r.throughputIPC << " IPC)\n";
    std::cout << std::setprecision(2);
    std::cout << "Memoria (Hits / Faults)      : " << r.memoryStats.hits << " / "
              << r.memoryStats.faults << " (Hit Rate: " << r.memoryStats.hitRate()
              << "% | Evictions: " << r.memoryStats.evictions
              << " | Write-Backs: " << r.memoryStats.dirtyWriteBacks << ")\n";
    std::cout << "Contencao de Barramento      : " << r.totalBusContentionCycles << " ciclos\n";
    std::cout << "--------------------------------------------------------------------\n";
    for (const auto& cm : r.coreMetrics) {
        std::cout << "  Core " << cm.coreId
                  << " | Util: " << std::setw(6) << cm.utilizationPct << "%"
                  << " | Efic: " << std::setw(6) << cm.efficiencyPct << "%"
                  << " | Inst: " << std::setw(6) << cm.instructionsExecuted
                  << " | Busy/Useful/Stall/CS/Idle: "
                  << cm.busyCycles << "/" << cm.usefulCycles << "/"
                  << cm.stallCycles << "/" << cm.overheadCycles << "/" << cm.idleCycles << "\n";
    }
    std::cout << "====================================================================\n";
}

void MulticoreKernel::exportLogs(const SimulationReport& r, const std::string& logDir,
                                 const std::string& appendSummaryCsv) {
    fs::create_directories(logDir);

    // 1. Log legível completo (simulation.log)
    {
        const fs::path logPath = fs::path(logDir) / "simulation.log";
        std::ofstream logOut(logPath);
        ensureStreamGood(logOut, logPath);

        logOut << "====================================================================\n";
        logOut << "SIMULADOR MULTICORE RISC 16-BITS - LOG DE EXECUCAO\n";
        logOut << "====================================================================\n";
        logOut << "Experimento     : " << r.config.experimentLabel << "\n";
        logOut << "Nucleos (n)     : " << r.config.numCores << "\n";
        logOut << "Escalonamento   : " << Scheduler::policyToString(r.config.schedPolicy)
               << " (" << Scheduler::modeToString(r.config.preemptionMode) << ")\n";
        logOut << "Quantum         : " << r.config.quantum << " ciclos\n";
        logOut << "Troca Contexto  : " << r.config.contextSwitchCost << " ciclos\n";
        logOut << "Memoria         : " << TanenbaumMemoryManager::policyToString(r.config.memoryConfig.policy)
               << " | Molduras Usuario=" << r.config.memoryConfig.userFrames
               << " | Molduras SO=" << r.config.memoryConfig.osReservedFrames
               << " | Palavra=" << static_cast<int>(r.config.memoryConfig.wordBits) << "b"
               << " | Offset=" << static_cast<int>(r.config.memoryConfig.offsetBits) << "b\n";
        logOut << "Contencao Bus   : " << (r.config.modelBusContention ? "ON" : "OFF") << "\n\n";

        logOut << std::fixed << std::setprecision(4);
        logOut << "-- METRICAS GLOBAIS --\n";
        logOut << "Makespan (ciclos)        : " << r.totalMakespanCycles << "\n";
        logOut << "Jobs Concluidos / Total  : " << r.completedJobs << " / " << r.totalJobs << "\n";
        logOut << "Instrucoes Totais        : " << r.totalInstructions << "\n";
        logOut << "Trocas de Contexto       : " << r.totalContextSwitches << "\n";
        logOut << "Tempo Medio de Espera    : " << r.avgWaitingTime << "\n";
        logOut << "Tempo Medio de Retorno   : " << r.avgTurnaroundTime << "\n";
        logOut << "Tempo Medio de Resposta  : " << r.avgResponseTime << "\n";
        logOut << "Utilizacao Media CPU (%) : " << r.avgCpuUtilizationPct << "\n";
        logOut << "Eficiencia Media (%)     : " << r.avgCoreEfficiencyPct << "\n";
        logOut << "Throughput (jobs/1k cyc) : " << r.throughputJobsPer1kCycles << "\n";
        logOut << "Throughput (IPC)         : " << r.throughputIPC << "\n";
        logOut << "Mem Accesses             : " << r.memoryStats.totalAccesses << "\n";
        logOut << "Mem Hits / Faults        : " << r.memoryStats.hits << " / " << r.memoryStats.faults << "\n";
        logOut << "Mem Hit Rate (%)         : " << r.memoryStats.hitRate() << "\n";
        logOut << "Mem Evictions / WriteBks : " << r.memoryStats.evictions << " / " << r.memoryStats.dirtyWriteBacks << "\n";
        logOut << "Bus Contention (ciclos)  : " << r.totalBusContentionCycles << "\n\n";

        logOut << "-- METRICAS POR NUCLEO --\n";
        for (const auto& cm : r.coreMetrics) {
            logOut << "Core " << cm.coreId
                   << " | Util=" << cm.utilizationPct << "%"
                   << " | Efic=" << cm.efficiencyPct << "%"
                   << " | Inst=" << cm.instructionsExecuted
                   << " | CS=" << cm.contextSwitches
                   << " | Busy=" << cm.busyCycles
                   << " | Useful=" << cm.usefulCycles
                   << " | Stall=" << cm.stallCycles
                   << " | Overhead=" << cm.overheadCycles
                   << " | Idle=" << cm.idleCycles << "\n";
        }

        logOut << "\n-- METRICAS POR PROCESSO --\n";
        for (const auto& p : r.pcbs) {
            logOut << "PID=" << p.pid
                   << " | Name=" << p.name
                   << " | State=" << processStateToString(p.state)
                   << " | Prio=" << p.priority
                   << " | EstBurst=" << p.estimatedBurst
                   << " | Inst=" << p.instructionsExecuted
                   << " | WT=" << p.waitingCycles
                   << " | TT=" << p.turnaroundTime()
                   << " | RT=" << p.responseTime()
                   << " | Run=" << p.runningCycles
                   << " | Stall=" << p.stallCycles
                   << " | CS=" << p.contextSwitches
                   << " | Hits=" << p.memHits
                   << " | Faults=" << p.memFaults
                   << " | Evict=" << p.memEvictions
                   << " | PC=0x" << std::hex << std::uppercase << p.context.PC
                   << std::dec << std::nouppercase;
            if (!p.errorMessage.empty()) {
                logOut << " | Error=" << p.errorMessage;
            }
            logOut << "\n";
        }
        logOut.flush();
        ensureStreamGood(logOut, logPath);
    }

    // 2. processes.csv
    {
        const fs::path pPath = fs::path(logDir) / "processes.csv";
        std::ofstream pOut(pPath);
        ensureStreamGood(pOut, pPath);
        pOut << "pid,name,state,priority,estimated_burst,instructions,arrival_cycle,first_run_cycle,"
                "finish_cycle,waiting_time,turnaround_time,response_time,running_cycles,stall_cycles,"
                "context_switches,mem_accesses,mem_hits,mem_faults,mem_evictions,dirty_writebacks\n";
        for (const auto& p : r.pcbs) {
            const int64_t firstRun = (p.firstRunCycle == std::numeric_limits<uint64_t>::max())
                                         ? -1
                                         : static_cast<int64_t>(p.firstRunCycle);
            pOut << p.pid << "," << csvEscape(p.name) << "," << processStateToString(p.state) << ","
                 << p.priority << "," << p.estimatedBurst << "," << p.instructionsExecuted << ","
                 << p.arrivalCycle << "," << firstRun << "," << p.finishCycle << ","
                 << p.waitingCycles << "," << p.turnaroundTime() << "," << p.responseTime() << ","
                 << p.runningCycles << "," << p.stallCycles << "," << p.contextSwitches << ","
                 << p.memAccesses << "," << p.memHits << "," << p.memFaults << ","
                 << p.memEvictions << "," << p.dirtyWriteBacks << "\n";
        }
        pOut.flush();
        ensureStreamGood(pOut, pPath);
    }

    // 3. cores.csv
    {
        const fs::path cPath = fs::path(logDir) / "cores.csv";
        std::ofstream cOut(cPath);
        ensureStreamGood(cOut, cPath);
        cOut << std::fixed << std::setprecision(4);
        cOut << "core_id,busy_cycles,useful_cycles,stall_cycles,overhead_cycles,idle_cycles,"
                "instructions,context_switches,utilization_pct,efficiency_pct\n";
        for (const auto& cm : r.coreMetrics) {
            cOut << cm.coreId << "," << cm.busyCycles << "," << cm.usefulCycles << ","
                 << cm.stallCycles << "," << cm.overheadCycles << "," << cm.idleCycles << ","
                 << cm.instructionsExecuted << "," << cm.contextSwitches << ","
                 << cm.utilizationPct << "," << cm.efficiencyPct << "\n";
        }
        cOut.flush();
        ensureStreamGood(cOut, cPath);
    }

    auto writeSummaryRow = [&](std::ostream& out, bool includeHeader) {
        if (includeHeader) {
            out << "label,cores,sched_policy,mode,quantum,cs_cost,mem_policy,user_frames,offset_bits,"
                   "bus_contention,total_jobs,completed_jobs,failed_jobs,makespan_cycles,"
                   "total_instructions,total_context_switches,bus_contention_cycles,"
                   "avg_waiting_time,avg_turnaround_time,avg_response_time,"
                   "avg_cpu_utilization_pct,avg_core_efficiency_pct,"
                   "throughput_jobs_per_1k_cycles,throughput_ipc,"
                   "mem_accesses,mem_hits,mem_faults,mem_hit_rate_pct,mem_fault_rate_pct,"
                   "mem_evictions,dirty_writebacks\n";
        }
        out << std::fixed << std::setprecision(6);
        out << csvEscape(r.config.experimentLabel) << ","
            << r.config.numCores << ","
            << Scheduler::policyToString(r.config.schedPolicy) << ","
            << Scheduler::modeToString(r.config.preemptionMode) << ","
            << r.config.quantum << ","
            << r.config.contextSwitchCost << ","
            << TanenbaumMemoryManager::policyToString(r.config.memoryConfig.policy) << ","
            << r.config.memoryConfig.userFrames << ","
            << static_cast<int>(r.config.memoryConfig.offsetBits) << ","
            << (r.config.modelBusContention ? 1 : 0) << ","
            << r.totalJobs << ","
            << r.completedJobs << ","
            << r.failedJobs << ","
            << r.totalMakespanCycles << ","
            << r.totalInstructions << ","
            << r.totalContextSwitches << ","
            << r.totalBusContentionCycles << ","
            << r.avgWaitingTime << ","
            << r.avgTurnaroundTime << ","
            << r.avgResponseTime << ","
            << r.avgCpuUtilizationPct << ","
            << r.avgCoreEfficiencyPct << ","
            << r.throughputJobsPer1kCycles << ","
            << r.throughputIPC << ","
            << r.memoryStats.totalAccesses << ","
            << r.memoryStats.hits << ","
            << r.memoryStats.faults << ","
            << r.memoryStats.hitRate() << ","
            << r.memoryStats.faultRate() << ","
            << r.memoryStats.evictions << ","
            << r.memoryStats.dirtyWriteBacks << "\n";
    };

    // 4. summary.csv local
    {
        const fs::path sPath = fs::path(logDir) / "summary.csv";
        std::ofstream sOut(sPath);
        ensureStreamGood(sOut, sPath);
        writeSummaryRow(sOut, true);
        sOut.flush();
        ensureStreamGood(sOut, sPath);
    }

    // 5. Append opcional em CSV mestre de experimentos
    if (!appendSummaryCsv.empty()) {
        fs::path csvPath(appendSummaryCsv);
        if (csvPath.has_parent_path()) {
            fs::create_directories(csvPath.parent_path());
        }
        const bool needHeader = !fs::exists(csvPath) || fs::file_size(csvPath) == 0;
        std::ofstream mOut(csvPath, std::ios::app);
        ensureStreamGood(mOut, csvPath);
        writeSummaryRow(mOut, needHeader);
        mOut.flush();
        ensureStreamGood(mOut, csvPath);
    }
}
