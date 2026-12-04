#ifndef MEMORY_MANAGER_HPP
#define MEMORY_MANAGER_HPP

#include "memory_bus.hpp"
#include "../../loader/clock_types.hpp"

#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

/**
 * Políticas de substituição de molduras (Tanenbaum & Bos, Cap. 3).
 */
enum class ReplacementPolicy {
    FIFO, ///< First-In, First-Out (remove a moldura residente há mais tempo)
    LRU   ///< Least Recently Used (remove a moldura sem acesso há mais tempo)
};

/**
 * Segmentação lógica básica do espaço de endereçamento de um processo.
 */
enum class MemorySegment : uint8_t {
    CODE  = 0, ///< Bloco contendo exclusivamente instruções (.text: R-X)
    DATA  = 1, ///< Bloco contendo exclusivamente dados (.data: RW-)
    MIXED = 2  ///< Bloco de fronteira compartilhado por .text e .data (proteção por palavra)
};

/**
 * Resultado do fatiamento de bits (bit-slicing) de um endereço lógico.
 */
struct SlicedAddress {
    uint16_t blockId = 0; ///< Bits mais significativos: índice do bloco lógico
    uint16_t offset = 0;  ///< Bits menos significativos: deslocamento interno no bloco
};

/**
 * Configuração parametrizável do Gerenciador de Memória (Modelo Tanenbaum).
 */
struct MemoryConfig {
    uint8_t wordBits = 16;           ///< Largura fixa da palavra (16 bits, compatível com ISA RISC)
    uint8_t addressBits = 16;        ///< Largura do endereço lógico em bits [1..16]
    uint8_t offsetBits = 4;          ///< Bits de deslocamento interno (2^4 = 16 palavras/bloco)
    uint16_t userFrames = 16;        ///< Molduras físicas de usuário na RAM unificada
    uint16_t osReservedFrames = 1;   ///< Molduras reservadas ao SO (moldura 0 protegida)
    uint32_t maxLogicalWords = 256;  ///< Espaço lógico mínimo alocado por processo (0x00..0xFF)
    ReplacementPolicy policy = ReplacementPolicy::LRU;
    uint64_t ramLatencyCycles = 1;       ///< Latência de acesso à RAM (>= 1 ciclo)
    uint64_t diskReadLatencyCycles = 50; ///< Latência de leitura de bloco do disco (50 ciclos)
    uint64_t diskWriteLatencyCycles = 50;///< Latência de write-back de bloco sujo ao disco (50 ciclos)
};

/**
 * Entrada da Tabela de Blocos por processo (equivalente à PTE em Tanenbaum).
 */
struct BlockTableEntry {
    bool allocated = false;   ///< Bloco pertence ao espaço lógico válido do processo
    bool present = false;     ///< Bit P: bloco residente na RAM física unificada
    bool referenced = false;  ///< Bit R: bloco referenciado enquanto residente
    bool dirty = false;       ///< Bit M: bloco modificado (exige write-back na substituição)
    uint16_t frameIndex = 0;  ///< Índice da moldura física na RAM (quando present == true)
    MemorySegment segment = MemorySegment::DATA;
};

/**
 * Descritor de uma moldura física (frame) na RAM principal unificada.
 */
struct FrameDescriptor {
    uint16_t frameIndex = 0;
    bool reservedOS = false;
    bool occupied = false;
    int ownerPid = -1;
    uint16_t logicalBlock = 0;
    uint64_t loadedAtCycle = 0;    ///< Ciclo de carga na RAM (FIFO)
    uint64_t lastUsedCycle = 0;    ///< Ciclo do último acesso (LRU)
    uint64_t pinnedUntilCycle = 0; ///< Moldura fixada durante transferência de disco em curso
    uint64_t accessOrder = 0;      ///< Contador monotônico de desempate determinístico
};

/**
 * Estatísticas globais da MMU para relatórios e gráficos comparativos.
 */
struct MemoryStats {
    uint64_t totalAccesses = 0;
    uint64_t hits = 0;
    uint64_t faults = 0;
    uint64_t evictions = 0;
    uint64_t dirtyWriteBacks = 0;
    uint64_t ramCycles = 0;
    uint64_t diskCycles = 0;

    double hitRate() const {
        return totalAccesses == 0
                   ? 0.0
                   : (static_cast<double>(hits) / static_cast<double>(totalAccesses)) * 100.0;
    }

    double faultRate() const {
        return totalAccesses == 0
                   ? 0.0
                   : (static_cast<double>(faults) / static_cast<double>(totalAccesses)) * 100.0;
    }
};

/**
 * TanenbaumMemoryManager - MMU e Memória Principal Unificada (Modelo Tanenbaum)
 *
 * Gerencia uma RAM principal compartilhada por n núcleos, organizada em molduras
 * físicas de 2^offsetBits palavras de 16 bits, com tradução por fatiamento de bits,
 * proteção por segmento (.text R-X e .data RW-), backing store em disco e
 * substituição FIFO ou LRU com write-back de blocos sujos.
 */
class TanenbaumMemoryManager : public IMemoryBus {
private:
    struct ProcessMemorySpace {
        int pid = -1;
        uint32_t codeSizeWords = 0;      ///< Limite do segmento .text: [0, codeSizeWords)
        uint32_t logicalLimitWords = 256;///< Limite total do espaço lógico do processo
        std::vector<BlockTableEntry> blockTable;
        std::vector<uint16_t> backingStore; ///< Imagem completa do processo em disco
    };

    MemoryConfig config;
    uint32_t blockSizeWords;
    uint16_t offsetMask;
    uint32_t maxAddressableWords;
    uint16_t totalFrames;
    uint64_t accessSequence = 0;

    std::vector<uint16_t> physicalRAM;       ///< RAM unificada: totalFrames * blockSizeWords palavras
    std::vector<FrameDescriptor> frames;     ///< Tabela global de molduras físicas
    std::deque<uint16_t> fifoQueue;          ///< Ordem de chegada das molduras ocupadas (FIFO)
    std::unordered_map<int, ProcessMemorySpace> processSpaces;
    MemoryStats stats;

    uint16_t selectVictimFrame(uint64_t currentCycle);
    void loadBlockIntoFrame(ProcessMemorySpace& proc, uint16_t blockId,
                            uint16_t frameIndex, uint64_t currentCycle,
                            MemoryAccessResult& result);

public:
    explicit TanenbaumMemoryManager(const MemoryConfig& cfg = MemoryConfig{});

    /** Reinicia completamente a RAM unificada, molduras, processos e estatísticas. */
    void reset();

    /** Fatiamento de bits explícito: (blockId, offset) a partir de endereço lógico. */
    SlicedAddress sliceAddress(uint16_t logicalAddr) const noexcept;

    /** Reconstrói o endereço físico na RAM unificada: (frameIndex << offsetBits) | offset. */
    uint32_t composePhysicalAddress(uint16_t frameIndex, uint16_t offset) const noexcept;

    /**
     * Registra um processo do lote no backing store (disco) antes do início da simulação.
     * Carrega instruções em [0, codeSize) (.text) e variáveis .data em seus endereços relativos.
     */
    void registerProcess(int pid, const JobData& job);

    /** Libera as molduras ocupadas por um processo encerrado, preservando dados sujos no backing store. */
    void releaseProcessFrames(int pid);

    /** Lê uma palavra de 16 bits traduzindo o endereço lógico via tabela de blocos. */
    MemoryAccessResult readWord(int pid, uint16_t logicalAddr,
                                bool isInstructionFetch,
                                uint64_t currentCycle) override;

    /** Escreve uma palavra de 16 bits validando permissão de segmento e marcando dirty bit. */
    MemoryAccessResult writeWord(int pid, uint16_t logicalAddr,
                                 uint16_t value,
                                 uint64_t currentCycle) override;

    /** Consulta uma palavra do espaço do processo (RAM se residente, senão backing store) sem alterar estatísticas. */
    uint16_t inspectWord(int pid, uint16_t logicalAddr) const;

    /** Retorna o limite total do espaço lógico do processo em palavras de 16 bits. */
    uint32_t getLogicalLimitWords(int pid) const;

    const MemoryConfig& getConfig() const noexcept { return config; }
    uint32_t getBlockSizeWords() const noexcept { return blockSizeWords; }
    uint16_t getTotalFrames() const noexcept { return totalFrames; }
    const MemoryStats& getStats() const noexcept { return stats; }
    const std::vector<FrameDescriptor>& getFrames() const noexcept { return frames; }

    static std::string policyToString(ReplacementPolicy p);
};

#endif // MEMORY_MANAGER_HPP
