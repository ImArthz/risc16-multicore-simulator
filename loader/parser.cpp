#include "parser.hpp"
#include "clock_core.hpp"
#include "metrics.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {

bool parseHexUint16Strict(const std::string& token, uint16_t& out) {
    if (token.empty()) {
        return false;
    }
    std::string body = token;
    if (body.size() >= 2 && body[0] == '0' && (body[1] == 'x' || body[1] == 'X')) {
        body = body.substr(2);
    }
    if (body.empty()) {
        return false;
    }
    for (unsigned char ch : body) {
        if (!std::isxdigit(ch)) {
            return false;
        }
    }
    std::size_t pos = 0;
    unsigned long val = 0;
    try {
        val = std::stoul(body, &pos, 16);
    } catch (const std::exception&) {
        return false;
    }
    if (pos != body.size() || val > 0xFFFFul) {
        return false;
    }
    out = static_cast<uint16_t>(val);
    return true;
}

} // namespace

bool JobParser::carregarArquivo(const std::string& caminho, JobData& outJob) {
    std::ifstream arquivo(caminho);
    if (!arquivo.is_open()) {
        std::cerr << "Erro: Nao foi possivel abrir o arquivo " << caminho << std::endl;
        return false;
    }

    outJob.nomeArquivo = caminho;
    outJob.instrucoes.clear();
    outJob.variaveis.clear();
    outJob.priority = 1;
    outJob.estimatedBurst = 0;

    std::string linha;
    bool inDataSection = false;
    std::vector<uint16_t> implicitDataValues;
    uint32_t maxExplicitDataAddr = 0;
    bool hasExplicitDataAddr = false;

    while (std::getline(arquivo, linha)) {
        const size_t posComentario = linha.find("//");
        if (posComentario != std::string::npos) {
            linha = linha.substr(0, posComentario);
        }

        linha.erase(linha.begin(), std::find_if(linha.begin(), linha.end(),
                                                [](unsigned char ch) { return !std::isspace(ch); }));
        linha.erase(std::find_if(linha.rbegin(), linha.rend(),
                                 [](unsigned char ch) { return !std::isspace(ch); }).base(),
                    linha.end());

        if (linha.empty()) {
            continue;
        }

        if (linha == ".data" || linha == ".DATA") {
            inDataSection = true;
            continue;
        }
        if (linha == ".text" || linha == ".TEXT") {
            inDataSection = false;
            continue;
        }

        std::stringstream ss(linha);
        std::string firstTok;
        ss >> firstTok;

        if (firstTok == ".priority" || firstTok == ".PRIORITY") {
            int prio = 0;
            std::string extra;
            if (!(ss >> prio) || (ss >> extra)) {
                std::cerr << "[JobParser] Diretiva .priority invalida em " << caminho << ": " << linha << std::endl;
                return false;
            }
            outJob.priority = prio;
            continue;
        }

        if (firstTok == ".burst" || firstTok == ".BURST") {
            long long burstVal = -1;
            std::string extra;
            if (!(ss >> burstVal) || burstVal < 0 || (ss >> extra)) {
                std::cerr << "[JobParser] Diretiva .burst invalida em " << caminho << ": " << linha << std::endl;
                return false;
            }
            outJob.estimatedBurst = static_cast<uint64_t>(burstVal);
            continue;
        }

        if (!inDataSection) {
            std::string extra;
            uint16_t inst = 0;
            if ((ss >> extra) || !parseHexUint16Strict(firstTok, inst)) {
                std::cerr << "[JobParser] Erro ao converter instrucao no arquivo " << caminho
                          << ": " << linha << std::endl;
                return false;
            }
            outJob.instrucoes.push_back(inst);
        } else {
            std::string secondTok;
            std::string extra;
            if (ss >> secondTok) {
                uint16_t addr = 0;
                uint16_t val = 0;
                if ((ss >> extra) || !parseHexUint16Strict(firstTok, addr) ||
                    !parseHexUint16Strict(secondTok, val)) {
                    std::cerr << "[JobParser] Erro ao converter variavel no arquivo " << caminho
                              << ": " << linha << std::endl;
                    return false;
                }
                outJob.variaveis.push_back({addr, val});
                if (!hasExplicitDataAddr || static_cast<uint32_t>(addr) > maxExplicitDataAddr) {
                    maxExplicitDataAddr = static_cast<uint32_t>(addr);
                    hasExplicitDataAddr = true;
                }
            } else {
                uint16_t val = 0;
                if (!parseHexUint16Strict(firstTok, val)) {
                    std::cerr << "[JobParser] Erro ao converter variavel no arquivo " << caminho
                              << ": " << linha << std::endl;
                    return false;
                }
                implicitDataValues.push_back(val);
            }
        }
    }

    // Resolve endereços implícitos de .data após o parsing completo para evitar colisão com .text
    uint32_t nextImplicitAddr = static_cast<uint32_t>(outJob.instrucoes.size());
    if (hasExplicitDataAddr && maxExplicitDataAddr + 1u > nextImplicitAddr) {
        nextImplicitAddr = maxExplicitDataAddr + 1u;
    }
    for (uint16_t val : implicitDataValues) {
        if (nextImplicitAddr > 0xFFFFu) {
            std::cerr << "[JobParser] Espaco de dados excedeu 16 bits em " << caminho << std::endl;
            return false;
        }
        outJob.variaveis.push_back({static_cast<uint16_t>(nextImplicitAddr), val});
        ++nextImplicitAddr;
    }

    arquivo.close();
    return true;
}

int JobParser::lerDisco(uint16_t dadoBuscado, const std::vector<uint16_t>& disco) {
    int setoresPercorridos = 0;

    for (uint16_t dado : disco) {
        setoresPercorridos++;
        if (dado == dadoBuscado) {
            break;
        }
    }

    ClockCore::tickDisco(setoresPercorridos);
    MetricsTracker::registrarAcessoDisco();

    return setoresPercorridos * 50;
}
