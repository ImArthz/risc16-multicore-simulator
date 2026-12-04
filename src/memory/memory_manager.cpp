#include "memory_manager.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

TanenbaumMemoryManager::TanenbaumMemoryManager(const MemoryConfig& cfg)
    : config(cfg) {
    if (config.wordBits != 16) {
        throw std::invalid_argument("MemoryConfig invalida: wordBits deve ser 16 (ISA RISC 16-bits).");
    }
    if (config.addressBits == 0 || config.addressBits > 16) {
        throw std::invalid_argument("MemoryConfig invalida: addressBits deve estar entre 1 e 16.");
    }
    if (config.offsetBits == 0 || config.offsetBits >= config.addressBits) {
        throw std::invalid_argument("MemoryConfig invalida: offsetBits deve estar entre 1 e addressBits - 1.");
    }
    if (config.ramLatencyCycles == 0) {
        throw std::invalid_argument("MemoryConfig invalida: ramLatencyCycles deve ser >= 1.");
    }

    const uint32_t totalFrames32 =
        static_cast<uint32_t>(config.osReservedFrames) + static_cast<uint32_t>(config.userFrames);
    if (config.userFrames == 0 || totalFrames32 > 65535u) {
        throw std::invalid_argument("MemoryConfig invalida: totalFrames fora do intervalo [1..65535].");
    }

    blockSizeWords = 1u << config.offsetBits;
    offsetMask = static_cast<uint16_t>(blockSizeWords - 1u);
    maxAddressableWords = 1u << config.addressBits;
    totalFrames = static_cast<uint16_t>(totalFrames32);

    reset();
}

void TanenbaumMemoryManager::reset() {
    physicalRAM.assign(static_cast<size_t>(totalFrames) * static_cast<size_t>(blockSizeWords), 0);
    frames.clear();
    frames.resize(totalFrames);

    for (uint16_t f = 0; f < totalFrames; ++f) {
        frames[f].frameIndex = f;
        frames[f].reservedOS = (f < config.osReservedFrames);
        frames[f].occupied = frames[f].reservedOS;
        frames[f].ownerPid = -1;
        frames[f].logicalBlock = 0;
        frames[f].loadedAtCycle = 0;
        frames[f].lastUsedCycle = 0;
        frames[f].pinnedUntilCycle = 0;
        frames[f].accessOrder = 0;
    }

    fifoQueue.clear();
    processSpaces.clear();
    stats = MemoryStats{};
    accessSequence = 0;
}

SlicedAddress TanenbaumMemoryManager::sliceAddress(uint16_t logicalAddr) const noexcept {
    SlicedAddress sliced;
    sliced.blockId = static_cast<uint16_t>(logicalAddr >> config.offsetBits);
    sliced.offset = static_cast<uint16_t>(logicalAddr & offsetMask);
    return sliced;
}

uint32_t TanenbaumMemoryManager::composePhysicalAddress(uint16_t frameIndex,
                                                        uint16_t offset) const noexcept {
    return (static_cast<uint32_t>(frameIndex) << config.offsetBits) |
           static_cast<uint32_t>(offset & offsetMask);
}

void TanenbaumMemoryManager::registerProcess(int pid, const JobData& job) {
    if (processSpaces.find(pid) != processSpaces.end()) {
        throw std::runtime_error("TanenbaumMemoryManager: PID ja registrado: " + std::to_string(pid));
    }

    if (job.instrucoes.size() > maxAddressableWords) {
        throw std::runtime_error("TanenbaumMemoryManager: segmento .text excede espaco logico no PID " +
                                 std::to_string(pid));
    }

    uint32_t maxAddr = std::min<uint32_t>(config.maxLogicalWords, maxAddressableWords);
    if (job.instrucoes.size() > maxAddr) {
        maxAddr = static_cast<uint32_t>(job.instrucoes.size());
    }
    for (const auto& var : job.variaveis) {
        const uint32_t needed = static_cast<uint32_t>(var.first) + 1u;
        if (needed > maxAddressableWords) {
            throw std::runtime_error("TanenbaumMemoryManager: variavel .data excede espaco logico no PID " +
                                     std::to_string(pid));
        }
        if (needed > maxAddr) {
            maxAddr = needed;
        }
    }

    // Alinha o limite lógico ao tamanho do bloco usando aritmética de 32 bits (evita wraparound em 0xFFFF)
    const uint32_t numBlocks = (maxAddr + blockSizeWords - 1u) / blockSizeWords;
    const uint32_t alignedWords = numBlocks * blockSizeWords;

    ProcessMemorySpace space;
    space.pid = pid;
    space.codeSizeWords = static_cast<uint32_t>(job.instrucoes.size());
    space.logicalLimitWords = alignedWords;
    space.blockTable.resize(numBlocks);
    space.backingStore.assign(alignedWords, 0);

    for (uint32_t b = 0; b < numBlocks; ++b) {
        space.blockTable[b].allocated = true;
        space.blockTable[b].present = false;
        space.blockTable[b].referenced = false;
        space.blockTable[b].dirty = false;
        space.blockTable[b].frameIndex = 0;

        const uint32_t blockStart = b * blockSizeWords;
        const uint32_t blockEnd = blockStart + blockSizeWords;
        if (blockEnd <= space.codeSizeWords) {
            space.blockTable[b].segment = MemorySegment::CODE;
        } else if (blockStart >= space.codeSizeWords) {
            space.blockTable[b].segment = MemorySegment::DATA;
        } else {
            space.blockTable[b].segment = MemorySegment::MIXED;
        }
    }

    for (size_t i = 0; i < job.instrucoes.size(); ++i) {
        space.backingStore[i] = job.instrucoes[i];
    }

    for (const auto& var : job.variaveis) {
        if (static_cast<uint32_t>(var.first) < space.codeSizeWords) {
            throw std::runtime_error("SEGFAULT na carga: variavel .data sobrepoe segmento .text no PID " +
                                     std::to_string(pid));
        }
        space.backingStore[var.first] = var.second;
    }

    processSpaces.emplace(pid, std::move(space));
}

void TanenbaumMemoryManager::releaseProcessFrames(int pid) {
    auto it = processSpaces.find(pid);
    if (it == processSpaces.end()) {
        return;
    }
    ProcessMemorySpace& proc = it->second;

    for (auto& entry : proc.blockTable) {
        if (entry.present) {
            const uint16_t f = entry.frameIndex;
            if (entry.dirty) {
                const uint32_t basePhys = static_cast<uint32_t>(f) * blockSizeWords;
                const uint32_t baseLog = static_cast<uint32_t>(frames[f].logicalBlock) * blockSizeWords;
                for (uint32_t w = 0; w < blockSizeWords; ++w) {
                    proc.backingStore[baseLog + w] = physicalRAM[basePhys + w];
                }
            }
            frames[f].occupied = false;
            frames[f].ownerPid = -1;
            frames[f].logicalBlock = 0;
            frames[f].loadedAtCycle = 0;
            frames[f].lastUsedCycle = 0;
            frames[f].pinnedUntilCycle = 0;
            frames[f].accessOrder = 0;

            entry.present = false;
            entry.referenced = false;
            entry.dirty = false;
            entry.frameIndex = 0;

            auto qIt = std::find(fifoQueue.begin(), fifoQueue.end(), f);
            if (qIt != fifoQueue.end()) {
                fifoQueue.erase(qIt);
            }
        }
    }
}

uint16_t TanenbaumMemoryManager::selectVictimFrame(uint64_t currentCycle) {
    // 1. Procura moldura livre fora da área reservada ao SO
    for (uint16_t f = config.osReservedFrames; f < totalFrames; ++f) {
        if (!frames[f].occupied) {
            return f;
        }
    }

    // 2. RAM unificada cheia: evita molduras fixadas em trânsito de disco quando houver alternativa
    if (config.policy == ReplacementPolicy::FIFO) {
        if (fifoQueue.empty()) {
            throw std::runtime_error("TanenbaumMemoryManager: fila FIFO vazia com RAM cheia.");
        }
        for (auto it = fifoQueue.begin(); it != fifoQueue.end(); ++it) {
            if (frames[*it].pinnedUntilCycle <= currentCycle) {
                const uint16_t victim = *it;
                fifoQueue.erase(it);
                return victim;
            }
        }
        const uint16_t victim = fifoQueue.front();
        fifoQueue.pop_front();
        return victim;
    }

    // Política LRU: menor (lastUsedCycle, accessOrder), preferindo molduras não fixadas
    auto pickLru = [&](bool respectPin) -> int {
        int bestFrame = -1;
        uint64_t bestCycle = std::numeric_limits<uint64_t>::max();
        uint64_t bestOrder = std::numeric_limits<uint64_t>::max();

        for (uint16_t f = config.osReservedFrames; f < totalFrames; ++f) {
            if (respectPin && frames[f].pinnedUntilCycle > currentCycle) {
                continue;
            }
            if (frames[f].lastUsedCycle < bestCycle ||
                (frames[f].lastUsedCycle == bestCycle && frames[f].accessOrder < bestOrder)) {
                bestCycle = frames[f].lastUsedCycle;
                bestOrder = frames[f].accessOrder;
                bestFrame = static_cast<int>(f);
            }
        }
        return bestFrame;
    };

    int chosen = pickLru(true);
    if (chosen < 0) {
        chosen = pickLru(false);
    }

    const uint16_t victim = static_cast<uint16_t>(chosen);
    auto qIt = std::find(fifoQueue.begin(), fifoQueue.end(), victim);
    if (qIt != fifoQueue.end()) {
        fifoQueue.erase(qIt);
    }
    return victim;
}

void TanenbaumMemoryManager::loadBlockIntoFrame(ProcessMemorySpace& proc,
                                                uint16_t blockId,
                                                uint16_t frameIndex,
                                                uint64_t currentCycle,
                                                MemoryAccessResult& result) {
    if (frameIndex < config.osReservedFrames) {
        throw std::runtime_error("SEGFAULT: tentativa de alocar moldura reservada do SO.");
    }

    FrameDescriptor& frame = frames[frameIndex];
    if (frame.occupied) {
        result.eviction = true;
        stats.evictions++;

        auto ownerIt = processSpaces.find(frame.ownerPid);
        if (ownerIt != processSpaces.end()) {
            ProcessMemorySpace& victimProc = ownerIt->second;
            BlockTableEntry& victimEntry = victimProc.blockTable[frame.logicalBlock];

            if (victimEntry.dirty) {
                result.dirtyWriteBack = true;
                result.diskCycles += config.diskWriteLatencyCycles;
                stats.dirtyWriteBacks++;

                const uint32_t basePhys = static_cast<uint32_t>(frameIndex) * blockSizeWords;
                const uint32_t baseLog = static_cast<uint32_t>(frame.logicalBlock) * blockSizeWords;
                for (uint32_t w = 0; w < blockSizeWords; ++w) {
                    victimProc.backingStore[baseLog + w] = physicalRAM[basePhys + w];
                }
            }

            victimEntry.present = false;
            victimEntry.referenced = false;
            victimEntry.dirty = false;
            victimEntry.frameIndex = 0;
        }
    }

    result.diskCycles += config.diskReadLatencyCycles;
    const uint32_t dstBase = static_cast<uint32_t>(frameIndex) * blockSizeWords;
    const uint32_t srcBase = static_cast<uint32_t>(blockId) * blockSizeWords;
    for (uint32_t w = 0; w < blockSizeWords; ++w) {
        physicalRAM[dstBase + w] = proc.backingStore[srcBase + w];
    }

    const uint64_t completionCycle = currentCycle + result.diskCycles + config.ramLatencyCycles;
    frame.occupied = true;
    frame.ownerPid = proc.pid;
    frame.logicalBlock = blockId;
    frame.loadedAtCycle = currentCycle;
    frame.lastUsedCycle = completionCycle;
    frame.pinnedUntilCycle = completionCycle;
    frame.accessOrder = ++accessSequence;
    fifoQueue.push_back(frameIndex);

    BlockTableEntry& entry = proc.blockTable[blockId];
    entry.present = true;
    entry.referenced = true;
    entry.dirty = false;
    entry.frameIndex = frameIndex;
}

MemoryAccessResult TanenbaumMemoryManager::readWord(int pid, uint16_t logicalAddr,
                                                    bool isInstructionFetch,
                                                    uint64_t currentCycle) {
    auto it = processSpaces.find(pid);
    if (it == processSpaces.end()) {
        throw std::runtime_error("SEGFAULT: PID desconhecido na MMU: " + std::to_string(pid));
    }

    ProcessMemorySpace& proc = it->second;
    if (isInstructionFetch && static_cast<uint32_t>(logicalAddr) >= proc.codeSizeWords) {
        throw std::runtime_error("SEGFAULT: PC fora dos limites do segmento .text no PID " +
                                 std::to_string(pid));
    }
    if (static_cast<uint32_t>(logicalAddr) >= proc.logicalLimitWords) {
        throw std::runtime_error("SEGFAULT: leitura fora do espaco logico no PID " +
                                 std::to_string(pid));
    }

    const SlicedAddress sliced = sliceAddress(logicalAddr);
    BlockTableEntry& entry = proc.blockTable[sliced.blockId];
    if (!entry.allocated) {
        throw std::runtime_error("SEGFAULT: acesso a bloco nao alocado no PID " + std::to_string(pid));
    }

    MemoryAccessResult res;
    res.logicalBlock = sliced.blockId;
    res.offset = sliced.offset;
    res.ramCycles = config.ramLatencyCycles;
    res.diskCycles = 0;

    if (entry.present) {
        res.hit = true;
        res.fault = false;
        stats.hits++;
        frames[entry.frameIndex].lastUsedCycle = std::max(frames[entry.frameIndex].lastUsedCycle, currentCycle);
        frames[entry.frameIndex].accessOrder = ++accessSequence;
        entry.referenced = true;
    } else {
        res.hit = false;
        res.fault = true;
        stats.faults++;
        const uint16_t targetFrame = selectVictimFrame(currentCycle);
        loadBlockIntoFrame(proc, sliced.blockId, targetFrame, currentCycle, res);
    }

    res.physicalFrame = entry.frameIndex;
    res.physicalAddr = composePhysicalAddress(entry.frameIndex, sliced.offset);
    res.value = physicalRAM[res.physicalAddr];
    res.latencyCycles = res.ramCycles + res.diskCycles;

    stats.totalAccesses++;
    stats.ramCycles += res.ramCycles;
    stats.diskCycles += res.diskCycles;

    return res;
}

MemoryAccessResult TanenbaumMemoryManager::writeWord(int pid, uint16_t logicalAddr,
                                                     uint16_t value,
                                                     uint64_t currentCycle) {
    auto it = processSpaces.find(pid);
    if (it == processSpaces.end()) {
        throw std::runtime_error("SEGFAULT: PID desconhecido na MMU: " + std::to_string(pid));
    }

    ProcessMemorySpace& proc = it->second;
    if (static_cast<uint32_t>(logicalAddr) < proc.codeSizeWords) {
        throw std::runtime_error("SEGFAULT: tentativa de escrita no segmento somente leitura (.text) no PID " +
                                 std::to_string(pid));
    }
    if (static_cast<uint32_t>(logicalAddr) >= proc.logicalLimitWords) {
        throw std::runtime_error("SEGFAULT: escrita fora do espaco logico no PID " +
                                 std::to_string(pid));
    }

    const SlicedAddress sliced = sliceAddress(logicalAddr);
    BlockTableEntry& entry = proc.blockTable[sliced.blockId];
    if (!entry.allocated) {
        throw std::runtime_error("SEGFAULT: escrita em bloco nao alocado no PID " + std::to_string(pid));
    }

    MemoryAccessResult res;
    res.logicalBlock = sliced.blockId;
    res.offset = sliced.offset;
    res.ramCycles = config.ramLatencyCycles;
    res.diskCycles = 0;

    if (entry.present) {
        res.hit = true;
        res.fault = false;
        stats.hits++;
        frames[entry.frameIndex].lastUsedCycle = std::max(frames[entry.frameIndex].lastUsedCycle, currentCycle);
        frames[entry.frameIndex].accessOrder = ++accessSequence;
        entry.referenced = true;
    } else {
        res.hit = false;
        res.fault = true;
        stats.faults++;
        const uint16_t targetFrame = selectVictimFrame(currentCycle);
        loadBlockIntoFrame(proc, sliced.blockId, targetFrame, currentCycle, res);
    }

    res.physicalFrame = entry.frameIndex;
    res.physicalAddr = composePhysicalAddress(entry.frameIndex, sliced.offset);
    physicalRAM[res.physicalAddr] = value;
    entry.dirty = true;
    res.value = value;
    res.latencyCycles = res.ramCycles + res.diskCycles;

    stats.totalAccesses++;
    stats.ramCycles += res.ramCycles;
    stats.diskCycles += res.diskCycles;

    return res;
}

uint16_t TanenbaumMemoryManager::inspectWord(int pid, uint16_t logicalAddr) const {
    auto it = processSpaces.find(pid);
    if (it == processSpaces.end() || static_cast<uint32_t>(logicalAddr) >= it->second.logicalLimitWords) {
        throw std::out_of_range("TanenbaumMemoryManager::inspectWord - PID ou endereco invalido.");
    }
    const ProcessMemorySpace& proc = it->second;
    const SlicedAddress sliced = sliceAddress(logicalAddr);
    const BlockTableEntry& entry = proc.blockTable[sliced.blockId];
    if (entry.present) {
        return physicalRAM[composePhysicalAddress(entry.frameIndex, sliced.offset)];
    }
    return proc.backingStore[logicalAddr];
}

uint32_t TanenbaumMemoryManager::getLogicalLimitWords(int pid) const {
    auto it = processSpaces.find(pid);
    if (it == processSpaces.end()) {
        throw std::out_of_range("TanenbaumMemoryManager::getLogicalLimitWords - PID invalido.");
    }
    return it->second.logicalLimitWords;
}

std::string TanenbaumMemoryManager::policyToString(ReplacementPolicy p) {
    switch (p) {
    case ReplacementPolicy::FIFO:
        return "FIFO";
    case ReplacementPolicy::LRU:
        return "LRU";
    }
    return "UNKNOWN";
}
