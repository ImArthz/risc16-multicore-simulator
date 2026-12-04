#include "loader/batch_manager.hpp"
#include "src/kernel/multicore_kernel.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

uint64_t parseUintStrict(const std::string& str, const std::string& flag,
                         uint64_t minVal, uint64_t maxVal) {
    if (str.empty() || str[0] == '-' || str[0] == '+') {
        throw std::invalid_argument("Valor invalido para " + flag + ": " + str);
    }
    for (unsigned char ch : str) {
        if (!std::isdigit(ch)) {
            throw std::invalid_argument("Valor nao numerico para " + flag + ": " + str);
        }
    }
    std::size_t pos = 0;
    unsigned long long parsed = 0;
    try {
        parsed = std::stoull(str, &pos, 10);
    } catch (const std::exception&) {
        throw std::invalid_argument("Valor fora de faixa para " + flag + ": " + str);
    }
    if (pos != str.size() || parsed < minVal || parsed > maxVal) {
        throw std::invalid_argument("Valor fora dos limites [" + std::to_string(minVal) + ".." +
                                    std::to_string(maxVal) + "] para " + flag + ": " + str);
    }
    return static_cast<uint64_t>(parsed);
}

void printHelp(const char* prog) {
    std::cout << "Uso: " << prog << " [opcoes] [job1.txt job2.txt ...]\n\n"
              << "Modos de execucao:\n"
              << "  --baseline                   Executa o modo single-core legado (BatchManager)\n"
              << "  --cores <N>                  Numero de nucleos SMP (padrao: 4)\n"
              << "  --policy <pol>               fcfs | sjn | rr | priority (padrao: rr)\n"
              << "  --mode <modo>                non-preemptive | preemptive (padrao: preemptive)\n"
              << "  --quantum <Q>                Quantum em ciclos ativos (padrao: 20)\n"
              << "  --cs-cost <C>                Custo de troca de contexto em ciclos (padrao: 2)\n"
              << "  --aging <A>                  Intervalo de aging em ciclos READY para PRIORITY (0=off, padrao: 0)\n"
              << "  --mem-policy <mp>            fifo | lru (padrao: lru)\n"
              << "  --frames <F>                 Molduras fisicas de usuario na RAM unificada (padrao: 16)\n"
              << "  --offset-bits <K>            Bits de deslocamento interno (bloco = 2^K palavras, padrao: 4)\n"
              << "  --ram-latency <L>            Latencia de acesso RAM em ciclos (padrao: 1)\n"
              << "  --disk-latency <D>           Latencia de leitura/write-back em disco (padrao: 50)\n"
              << "  --bus-contention <0|1>       Modela contencao no barramento compartilhado (padrao: 1)\n"
              << "  --trace                      Exporta linha do tempo por nucleo em timeline.csv\n"
              << "  --self-check                 Verifica paridade bit-a-bit (R0..R7, PC, RAM) com o baseline\n"
              << "  --log-dir <dir>              Diretorio de saida dos logs/CSVs (padrao: logs/default)\n"
              << "  --append-csv <arquivo.csv>   Anexa linha de resumo no CSV mestre de experimentos\n"
              << "  --label <nome>               Rotulo do experimento nos logs/CSVs\n"
              << "  --quiet                      Suprime saida detalhada no terminal\n"
              << "  --help                       Exibe esta ajuda\n";
}

} // namespace

int main(int argc, char* argv[]) {
    bool runBaseline = false;
    SimulationConfig config;
    std::string appendCsv;
    std::vector<std::string> listaJobs;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto requireVal = [&](const std::string& flag) -> std::string {
            if (i + 1 >= argc) {
                throw std::invalid_argument("Faltou valor para o argumento: " + flag);
            }
            return argv[++i];
        };

        try {
            if (arg == "--help" || arg == "-h") {
                printHelp(argv[0]);
                return 0;
            } else if (arg == "--baseline") {
                runBaseline = true;
            } else if (arg == "--cores") {
                config.numCores = static_cast<uint32_t>(parseUintStrict(requireVal(arg), arg, 1, 1024));
            } else if (arg == "--policy") {
                std::string p = toLower(requireVal(arg));
                if (p == "fcfs") config.schedPolicy = SchedulingPolicy::FCFS;
                else if (p == "sjn" || p == "sjf") config.schedPolicy = SchedulingPolicy::SJN;
                else if (p == "rr") config.schedPolicy = SchedulingPolicy::RR;
                else if (p == "priority" || p == "prio") config.schedPolicy = SchedulingPolicy::PRIORITY;
                else throw std::invalid_argument("Politica invalida: " + p);
            } else if (arg == "--mode") {
                std::string m = toLower(requireVal(arg));
                if (m == "non-preemptive" || m == "np") config.preemptionMode = PreemptionMode::NON_PREEMPTIVE;
                else if (m == "preemptive" || m == "p") config.preemptionMode = PreemptionMode::PREEMPTIVE;
                else throw std::invalid_argument("Modo invalido: " + m);
            } else if (arg == "--quantum") {
                config.quantum = parseUintStrict(requireVal(arg), arg, 1, 1000000);
            } else if (arg == "--cs-cost") {
                config.contextSwitchCost = parseUintStrict(requireVal(arg), arg, 0, 10000);
            } else if (arg == "--aging") {
                config.agingInterval = parseUintStrict(requireVal(arg), arg, 0, 1000000);
            } else if (arg == "--trace") {
                config.enableTrace = true;
            } else if (arg == "--self-check") {
                config.runSelfCheck = true;
            } else if (arg == "--mem-policy") {
                std::string mp = toLower(requireVal(arg));
                if (mp == "fifo") config.memoryConfig.policy = ReplacementPolicy::FIFO;
                else if (mp == "lru") config.memoryConfig.policy = ReplacementPolicy::LRU;
                else throw std::invalid_argument("Politica de memoria invalida: " + mp);
            } else if (arg == "--frames") {
                config.memoryConfig.userFrames =
                    static_cast<uint16_t>(parseUintStrict(requireVal(arg), arg, 1, 65534));
            } else if (arg == "--offset-bits") {
                config.memoryConfig.offsetBits =
                    static_cast<uint8_t>(parseUintStrict(requireVal(arg), arg, 1, 15));
            } else if (arg == "--ram-latency") {
                config.memoryConfig.ramLatencyCycles = parseUintStrict(requireVal(arg), arg, 1, 10000);
            } else if (arg == "--disk-latency") {
                uint64_t lat = parseUintStrict(requireVal(arg), arg, 0, 100000);
                config.memoryConfig.diskReadLatencyCycles = lat;
                config.memoryConfig.diskWriteLatencyCycles = lat;
            } else if (arg == "--bus-contention") {
                config.modelBusContention = (parseUintStrict(requireVal(arg), arg, 0, 1) != 0);
            } else if (arg == "--log-dir") {
                config.logDir = requireVal(arg);
            } else if (arg == "--append-csv") {
                appendCsv = requireVal(arg);
            } else if (arg == "--label") {
                config.experimentLabel = requireVal(arg);
            } else if (arg == "--quiet") {
                config.quiet = true;
            } else if (!arg.empty() && arg[0] == '-') {
                throw std::invalid_argument("Opcao desconhecida: " + arg);
            } else {
                listaJobs.push_back(arg);
            }
        } catch (const std::exception& e) {
            std::cerr << "[Erro CLI] " << e.what() << "\n";
            return 1;
        }
    }

    if (listaJobs.empty()) {
        listaJobs = {
            "tests/job1_soma.txt",
            "tests/job2_vetor.txt",
            "tests/job3_loop.txt"
        };
    }

    if (runBaseline) {
        BatchManager::executarLote(listaJobs);
        return 0;
    }

    try {
        MulticoreKernel kernel(config);
        if (!kernel.loadBatchFromDisk(listaJobs)) {
            return 1;
        }
        SimulationReport report = kernel.run();
        if (!config.quiet) {
            MulticoreKernel::printSummary(report);
        }
        MulticoreKernel::exportLogs(report, config.logDir, appendCsv);
        if (report.selfCheckExecuted && !report.selfCheckPassed) {
            std::cerr << "[Erro Self-Check] " << report.selfCheckDetails << "\n";
            return 2;
        }
    } catch (const std::exception& e) {
        std::cerr << "[Erro Simulador] " << e.what() << "\n";
        return 1;
    }

    return 0;
}
