#ifndef MEMORY_BUS_HPP
#define MEMORY_BUS_HPP

#include <cstdint>

/**
 * Resultado detalhado de um acesso ao barramento de memória unificado.
 * Permite contabilizar latência exata (RAM vs. Disco/Write-back), hits,
 * faltas de bloco (page/block faults), substituições e tradução física.
 */
struct MemoryAccessResult {
    uint16_t value = 0;
    uint64_t latencyCycles = 1;
    uint64_t ramCycles = 1;
    uint64_t diskCycles = 0;
    bool hit = true;
    bool fault = false;
    bool eviction = false;
    bool dirtyWriteBack = false;
    uint16_t logicalBlock = 0;
    uint16_t offset = 0;
    uint16_t physicalFrame = 0;
    uint32_t physicalAddr = 0;
};

/**
 * Interface abstrata de barramento de memória para desacoplar a CPU /
 * ControlUnit da implementação concreta de memória (RAM plana legada vs.
 * MMU Tanenbaum multicore unificada).
 */
class IMemoryBus {
public:
    virtual ~IMemoryBus() = default;

    /**
     * Lê uma palavra de 16 bits a partir do endereço lógico de um processo.
     * @param pid                Identificador do processo ativo no núcleo
     * @param logicalAddr        Endereço lógico relativo ao processo (inicia em 0x0000)
     * @param isInstructionFetch true se for busca de instrução (.text), false se for dado (LOAD)
     * @param currentCycle       Ciclo global atual do simulador (usado em FIFO/LRU)
     */
    virtual MemoryAccessResult readWord(int pid, uint16_t logicalAddr,
                                        bool isInstructionFetch,
                                        uint64_t currentCycle) = 0;

    /**
     * Escreve uma palavra de 16 bits no endereço lógico de um processo.
     * @param pid          Identificador do processo ativo no núcleo
     * @param logicalAddr  Endereço lógico relativo ao processo
     * @param value        Palavra de 16 bits a gravar
     * @param currentCycle Ciclo global atual do simulador
     */
    virtual MemoryAccessResult writeWord(int pid, uint16_t logicalAddr,
                                         uint16_t value,
                                         uint64_t currentCycle) = 0;
};

#endif // MEMORY_BUS_HPP
