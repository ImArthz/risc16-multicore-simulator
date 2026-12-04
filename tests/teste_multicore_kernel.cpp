#include "../src/kernel/multicore_kernel.hpp"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <vector>

#define CHECK(cond)                                                                          \
    do {                                                                                     \
        if (!(cond)) {                                                                       \
            std::cerr << "[FALHA] " << __FILE__ << ":" << __LINE__ << " -> " #cond << "\n";  \
            std::exit(1);                                                                    \
        }                                                                                    \
    } while (false)

namespace {

JobData makeCountdownJob(int id, const std::string& name, uint16_t count,
                         int priority, uint64_t estBurst) {
    JobData j;
    j.id = id;
    j.nomeArquivo = name;
    j.priority = priority;
    j.estimatedBurst = estBurst;
    j.instrucoes = {
        0x100A, // 0x00: LOAD R0, [0x0A] (0)
        0x110B, // 0x01: LOAD R1, [0x0B] (1)
        0x130C, // 0x02: LOAD R3, [0x0C] (count)
        0x7308, // 0x03: BEQ R3, R0, 0x08
        0x4331, // 0x04: SUB R3, R3, R1
        0x330C, // 0x05: STORE R3, [0x0C]
        0x8003, // 0x06: JUMP 0x003
        0x330C, // 0x07: STORE R3, [0x0C]
        0xF000  // 0x08: HALT
    };
    j.variaveis = {
        {0x0A, 0},
        {0x0B, 1},
        {0x0C, count}
    };
    return j;
}

void testClosedBatchProhibitsDynamicArrivals() {
    SimulationConfig cfg;
    cfg.numCores = 2;
    cfg.quiet = true;
    MulticoreKernel kernel(cfg);

    std::vector<JobData> batch = {
        makeCountdownJob(1, "j1", 2, 1, 15),
        makeCountdownJob(2, "j2", 2, 1, 15)
    };
    kernel.loadBatchFromJobs(batch);

    bool threw = false;
    try {
        kernel.admitProcessRuntime(makeCountdownJob(3, "intruder", 1, 5, 10));
    } catch (const std::logic_error&) {
        threw = true;
    }
    CHECK(threw);
    std::cout << "[OK] testClosedBatchProhibitsDynamicArrivals\n";
}

void testBaselineJobsParity() {
    SimulationConfig cfg;
    cfg.numCores = 1;
    cfg.schedPolicy = SchedulingPolicy::FCFS;
    cfg.preemptionMode = PreemptionMode::NON_PREEMPTIVE;
    cfg.memoryConfig.userFrames = 16;
    cfg.memoryConfig.policy = ReplacementPolicy::LRU;
    cfg.quiet = true;

    MulticoreKernel kernel(cfg);
    CHECK(kernel.loadBatchFromDisk({
        "tests/job1_soma.txt",
        "tests/job2_vetor.txt",
        "tests/job3_loop.txt"
    }));
    SimulationReport rep = kernel.run();
    CHECK(rep.completedJobs == 3 && rep.failedJobs == 0);

    CHECK(rep.pcbs[0].context.R[2] == 12);
    CHECK(kernel.getMMU().inspectWord(1, 0x0C) == 12);
    CHECK(rep.pcbs[1].context.R[2] == 12);
    CHECK(rep.pcbs[1].context.R[3] == 0);
    CHECK(kernel.getMMU().inspectWord(2, 0x0F) == 12);
    CHECK(rep.pcbs[2].context.R[3] == 0);
    CHECK(kernel.getMMU().inspectWord(3, 0x0C) == 0);

    for (const auto& p : rep.pcbs) {
        CHECK(p.waitingCycles + p.runningCycles + p.stallCycles == p.turnaroundTime());
    }
    CHECK(rep.coreMetrics[0].busyCycles + rep.coreMetrics[0].idleCycles == rep.totalMakespanCycles);

    std::cout << "[OK] testBaselineJobsParity\n";
}

void testAllEightPolicyModeCombinationsAndQuantumGranularity() {
    std::vector<JobData> batch = {
        makeCountdownJob(1, "long_low",   12, 1, 60),
        makeCountdownJob(2, "short_mid",   2, 2, 15),
        makeCountdownJob(3, "med_high",    6, 5, 35),
        makeCountdownJob(4, "short_high",  3, 5, 20)
    };

    const std::vector<SchedulingPolicy> policies = {
        SchedulingPolicy::FCFS,
        SchedulingPolicy::SJN,
        SchedulingPolicy::RR,
        SchedulingPolicy::PRIORITY
    };
    const std::vector<PreemptionMode> modes = {
        PreemptionMode::NON_PREEMPTIVE,
        PreemptionMode::PREEMPTIVE
    };

    SimulationReport reports[4][2];
    for (std::size_t pi = 0; pi < policies.size(); ++pi) {
        for (std::size_t mi = 0; mi < modes.size(); ++mi) {
            SimulationConfig cfg;
            cfg.numCores = 1;
            cfg.schedPolicy = policies[pi];
            cfg.preemptionMode = modes[mi];
            cfg.quantum = 10;
            cfg.contextSwitchCost = 2;
            cfg.quiet = true;

            MulticoreKernel k(cfg);
            k.loadBatchFromJobs(batch);
            reports[pi][mi] = k.run();

            const SimulationReport& rep = reports[pi][mi];
            CHECK(rep.completedJobs == 4 && rep.failedJobs == 0);
            for (const auto& p : rep.pcbs) {
                CHECK(p.context.R[3] == 0);
                CHECK(p.waitingCycles + p.runningCycles + p.stallCycles == p.turnaroundTime());
            }
            for (const auto& cm : rep.coreMetrics) {
                CHECK(cm.busyCycles + cm.idleCycles == rep.totalMakespanCycles);
            }
        }
    }

    // Em 1 nucleo NP: SJN minimiza WT frente a FCFS; RR-NP == FCFS-NP
    CHECK(reports[1][0].avgWaitingTime < reports[0][0].avgWaitingTime);
    CHECK(reports[2][0].avgWaitingTime == reports[0][0].avgWaitingTime);
    // FCFS-P equivale a RR-P
    CHECK(reports[0][1].totalContextSwitches == reports[2][1].totalContextSwitches);
    // RR-P gera preempcoes reais; SJN-P em lote fechado tem 0 preempcoes
    CHECK(reports[2][1].totalContextSwitches > 0);
    CHECK(reports[1][1].totalContextSwitches == 0);

    // Verifica que quantum pequeno (Q=5) gera mais trocas de contexto que quantum maior (Q=20)
    // mesmo com disco=50 ciclos (prova que quantumUsed exclui stalls de disco)
    SimulationConfig q5Cfg;
    q5Cfg.numCores = 1;
    q5Cfg.schedPolicy = SchedulingPolicy::RR;
    q5Cfg.preemptionMode = PreemptionMode::PREEMPTIVE;
    q5Cfg.quantum = 5;
    q5Cfg.quiet = true;
    MulticoreKernel kq5(q5Cfg);
    kq5.loadBatchFromJobs(batch);
    SimulationReport rq5 = kq5.run();
    CHECK(rq5.totalContextSwitches > reports[2][1].totalContextSwitches);

    std::cout << "[OK] testAllEightPolicyModeCombinationsAndQuantumGranularity (Q5 CS="
              << rq5.totalContextSwitches << " > Q10 CS=" << reports[2][1].totalContextSwitches << ")\n";
}

void testErrorTelemetryAndThrashingSafety() {
    // 1. Job valido + job com opcode invalido (0xA000) apos FETCH
    JobData okJob = makeCountdownJob(1, "valid_job", 2, 1, 15);
    JobData badJob;
    badJob.id = 2;
    badJob.nomeArquivo = "bad_opcode";
    badJob.instrucoes = {0xA000};

    SimulationConfig cfg;
    cfg.numCores = 2;
    cfg.memoryConfig.userFrames = 1; // Caso extremo: userFrames < numCores (thrashing/pinned fallback)
    cfg.memoryConfig.policy = ReplacementPolicy::LRU;
    cfg.quiet = true;

    MulticoreKernel kernel(cfg);
    kernel.loadBatchFromJobs({okJob, badJob});
    SimulationReport rep = kernel.run();

    CHECK(rep.completedJobs == 1 && rep.failedJobs == 1);
    CHECK(rep.pcbs[0].state == ProcessState::TERMINATED);
    CHECK(rep.pcbs[1].state == ProcessState::ERROR);

    uint64_t sumAccesses = 0;
    uint64_t sumHits = 0;
    uint64_t sumFaults = 0;
    for (const auto& p : rep.pcbs) {
        sumAccesses += p.memAccesses;
        sumHits += p.memHits;
        sumFaults += p.memFaults;
    }
    CHECK(sumAccesses == rep.memoryStats.totalAccesses);
    CHECK(sumHits == rep.memoryStats.hits);
    CHECK(sumFaults == rep.memoryStats.faults);

    std::cout << "[OK] testErrorTelemetryAndThrashingSafety\n";
}

void testMulticoreSpeedupAndDeterminism() {
    std::vector<JobData> batch;
    for (int i = 1; i <= 6; ++i) {
        batch.push_back(makeCountdownJob(i, "job_" + std::to_string(i), 10, i % 3 + 1, 50));
    }

    SimulationConfig cfg1;
    cfg1.numCores = 1;
    cfg1.schedPolicy = SchedulingPolicy::RR;
    cfg1.preemptionMode = PreemptionMode::PREEMPTIVE;
    cfg1.quantum = 20;
    cfg1.quiet = true;

    MulticoreKernel k1(cfg1);
    k1.loadBatchFromJobs(batch);
    SimulationReport r1 = k1.run();

    SimulationConfig cfg4 = cfg1;
    cfg4.numCores = 4;

    MulticoreKernel k4a(cfg4);
    k4a.loadBatchFromJobs(batch);
    SimulationReport r4a = k4a.run();

    MulticoreKernel k4b(cfg4);
    k4b.loadBatchFromJobs(batch);
    SimulationReport r4b = k4b.run();

    CHECK(r4a.totalMakespanCycles < r1.totalMakespanCycles);
    CHECK(r4a.throughputIPC > r1.throughputIPC);

    // Determinismo bit-a-bit entre duas execucoes identicas
    CHECK(r4a.totalMakespanCycles == r4b.totalMakespanCycles);
    CHECK(r4a.totalContextSwitches == r4b.totalContextSwitches);
    CHECK(r4a.memoryStats.faults == r4b.memoryStats.faults);
    CHECK(std::abs(r4a.avgWaitingTime - r4b.avgWaitingTime) < 1e-9);
    CHECK(std::abs(r4a.avgTurnaroundTime - r4b.avgTurnaroundTime) < 1e-9);

    for (const auto& cm : r4a.coreMetrics) {
        CHECK(cm.busyCycles + cm.idleCycles == r4a.totalMakespanCycles);
    }

    std::cout << "[OK] testMulticoreSpeedupAndDeterminism (1c=" << r1.totalMakespanCycles
              << " cyc -> 4c=" << r4a.totalMakespanCycles << " cyc, speedup="
              << (static_cast<double>(r1.totalMakespanCycles) / r4a.totalMakespanCycles) << "x)\n";
}

void testPriorityAgingReducesLowPriorityStarvation() {
    std::vector<JobData> batch = {
        makeCountdownJob(1, "heavy_hi_1", 25, 8, 120),
        makeCountdownJob(2, "heavy_hi_2", 25, 8, 120),
        makeCountdownJob(3, "short_low",   2, 1,  15)
    };

    SimulationConfig noAging;
    noAging.numCores = 1;
    noAging.schedPolicy = SchedulingPolicy::PRIORITY;
    noAging.preemptionMode = PreemptionMode::PREEMPTIVE;
    noAging.quantum = 10;
    noAging.agingInterval = 0;
    noAging.quiet = true;

    MulticoreKernel kNo(noAging);
    kNo.loadBatchFromJobs(batch);
    SimulationReport rNo = kNo.run();

    SimulationConfig withAging = noAging;
    withAging.agingInterval = 30;

    MulticoreKernel kAg(withAging);
    kAg.loadBatchFromJobs(batch);
    SimulationReport rAg = kAg.run();

    CHECK(rNo.completedJobs == 3 && rAg.completedJobs == 3);
    CHECK(rAg.pcbs[2].responseTime() < rNo.pcbs[2].responseTime());
    CHECK(rAg.jainFairnessIndex > rNo.jainFairnessIndex);
    for (const auto& p : rAg.pcbs) {
        CHECK(p.waitingCycles + p.runningCycles + p.stallCycles == p.turnaroundTime());
    }

    std::cout << "[OK] testPriorityAgingReducesLowPriorityStarvation (RT low: "
              << rNo.pcbs[2].responseTime() << " -> " << rAg.pcbs[2].responseTime()
              << ", Jain: " << rNo.jainFairnessIndex << " -> " << rAg.jainFairnessIndex << ")\n";
}

void testTimelineTraceConservation() {
    std::vector<JobData> batch;
    for (int i = 1; i <= 6; ++i) {
        batch.push_back(makeCountdownJob(i, "trace_" + std::to_string(i), 8, i, 40));
    }

    SimulationConfig cfg;
    cfg.numCores = 4;
    cfg.schedPolicy = SchedulingPolicy::RR;
    cfg.preemptionMode = PreemptionMode::PREEMPTIVE;
    cfg.quantum = 12;
    cfg.contextSwitchCost = 2;
    cfg.enableTrace = true;
    cfg.quiet = true;

    MulticoreKernel k(cfg);
    k.loadBatchFromJobs(batch);
    SimulationReport rep = k.run();
    CHECK(rep.completedJobs == 6 && !rep.timeline.empty());

    for (uint32_t c = 0; c < cfg.numCores; ++c) {
        uint64_t expectedStart = 0;
        uint64_t runSum = 0, stallSum = 0, csSum = 0, idleSum = 0;
        for (const auto& seg : rep.timeline) {
            if (seg.coreId != c) {
                continue;
            }
            CHECK(seg.startCycle == expectedStart);
            CHECK(seg.endCycle > seg.startCycle);
            const uint64_t dur = seg.endCycle - seg.startCycle;
            if (seg.state == "RUN") {
                CHECK(seg.pid > 0);
                runSum += dur;
            } else if (seg.state == "STALL") {
                CHECK(seg.pid > 0);
                stallSum += dur;
            } else if (seg.state == "CS") {
                csSum += dur;
            } else if (seg.state == "IDLE") {
                idleSum += dur;
            } else {
                CHECK(false);
            }
            expectedStart = seg.endCycle;
        }
        CHECK(expectedStart == rep.totalMakespanCycles);
        CHECK(runSum == rep.coreMetrics[c].usefulCycles);
        CHECK(stallSum == rep.coreMetrics[c].stallCycles);
        CHECK(csSum == rep.coreMetrics[c].overheadCycles);
        CHECK(idleSum == rep.coreMetrics[c].idleCycles);
    }

    std::cout << "[OK] testTimelineTraceConservation (4 cores x " << rep.totalMakespanCycles
              << " ciclos verificados)\n";
}

void testMulticoreSelfCheckParityUnderThrashing() {
    const std::vector<std::string> jobPaths = {
        "tests/benchmark/b02_mem_hotcold_mid.txt",
        "tests/benchmark/b04_mem_dirty_high.txt",
        "tests/benchmark/b06_heavy_mem_low.txt",
        "tests/benchmark/b09_mem_locality_crit.txt"
    };
    const uint32_t coreCounts[3] = {1, 2, 4};
    const SchedulingPolicy policies[4] = {
        SchedulingPolicy::FCFS,
        SchedulingPolicy::SJN,
        SchedulingPolicy::RR,
        SchedulingPolicy::PRIORITY
    };
    const PreemptionMode modes[2] = {
        PreemptionMode::NON_PREEMPTIVE,
        PreemptionMode::PREEMPTIVE
    };

    int scenariosPassed = 0;
    for (uint32_t nc : coreCounts) {
        for (SchedulingPolicy pol : policies) {
            for (PreemptionMode mode : modes) {
                SimulationConfig cfg;
                cfg.numCores = nc;
                cfg.schedPolicy = pol;
                cfg.preemptionMode = mode;
                cfg.quantum = 15;
                cfg.contextSwitchCost = 2;
                cfg.agingInterval = (pol == SchedulingPolicy::PRIORITY && mode == PreemptionMode::PREEMPTIVE) ? 40 : 0;
                cfg.memoryConfig.userFrames = 6; // Escassez severa de RAM com dirty write-back + preempcao
                cfg.memoryConfig.policy = ReplacementPolicy::LRU;
                cfg.runSelfCheck = true;
                cfg.quiet = true;

                MulticoreKernel k(cfg);
                CHECK(k.loadBatchFromDisk(jobPaths));
                SimulationReport rep = k.run();
                CHECK(rep.completedJobs == 4 && rep.failedJobs == 0);
                CHECK(rep.selfCheckExecuted && rep.selfCheckPassed);
                CHECK(rep.memoryStats.dirtyWriteBacks > 0);
                scenariosPassed++;
            }
        }
    }

    CHECK(scenariosPassed == 24);
    std::cout << "[OK] testMulticoreSelfCheckParityUnderThrashing (" << scenariosPassed
              << "/24 cenarios bit-a-bit identicos ao legado)\n";
}

} // namespace

int main() {
    testClosedBatchProhibitsDynamicArrivals();
    testBaselineJobsParity();
    testAllEightPolicyModeCombinationsAndQuantumGranularity();
    testErrorTelemetryAndThrashingSafety();
    testMulticoreSpeedupAndDeterminism();
    testPriorityAgingReducesLowPriorityStarvation();
    testTimelineTraceConservation();
    testMulticoreSelfCheckParityUnderThrashing();
    std::cout << "Todos os testes do MulticoreKernel passaram.\n";
    return 0;
}
