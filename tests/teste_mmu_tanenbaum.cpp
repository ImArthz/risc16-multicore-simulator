#include "../src/memory/memory_manager.hpp"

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

JobData makeDummyJob(int pid, uint16_t codeWords, uint16_t totalWords) {
    JobData j;
    j.id = pid;
    j.nomeArquivo = "dummy_" + std::to_string(pid);
    j.instrucoes.assign(codeWords, 0xF000);
    for (uint16_t a = codeWords; a < totalWords; ++a) {
        j.variaveis.push_back({a, static_cast<uint16_t>(a + 100)});
    }
    return j;
}

void testBitSlicingAndTranslation() {
    MemoryConfig cfg;
    cfg.offsetBits = 4; // 16 palavras/bloco
    cfg.userFrames = 4;
    cfg.osReservedFrames = 1;
    cfg.policy = ReplacementPolicy::FIFO;

    TanenbaumMemoryManager mmu(cfg);
    SlicedAddress s1 = mmu.sliceAddress(0x0025); // 37 = bloco 2, deslocamento 5
    CHECK(s1.blockId == 2);
    CHECK(s1.offset == 5);
    CHECK(mmu.composePhysicalAddress(3, 5) == ((3u << 4) | 5u));

    JobData j = makeDummyJob(1, 4, 64);
    mmu.registerProcess(1, j);

    MemoryAccessResult r1 = mmu.readWord(1, 0x0025, false, 1);
    CHECK(r1.fault && !r1.hit);
    CHECK(r1.logicalBlock == 2 && r1.offset == 5);
    CHECK(r1.physicalFrame == 1); // Frame 0 reservado ao SO
    CHECK(r1.value == static_cast<uint16_t>(0x25 + 100));
    CHECK(r1.latencyCycles == 51); // 1 RAM + 50 Disco

    MemoryAccessResult r2 = mmu.readWord(1, 0x0027, false, 100);
    CHECK(r2.hit && !r2.fault);
    CHECK(r2.physicalFrame == 1);
    CHECK(r2.latencyCycles == 1);
    CHECK(r2.value == static_cast<uint16_t>(0x27 + 100));

    std::cout << "[OK] testBitSlicingAndTranslation\n";
}

void testOffsetBits3AndHighAddresses() {
    MemoryConfig cfg;
    cfg.offsetBits = 3; // 8 palavras/bloco
    cfg.userFrames = 4;
    cfg.osReservedFrames = 1;
    cfg.policy = ReplacementPolicy::LRU;

    TanenbaumMemoryManager mmu(cfg);
    SlicedAddress s = mmu.sliceAddress(0xFFFF);
    CHECK(s.blockId == 0x1FFF);
    CHECK(s.offset == 0x0007);

    JobData j;
    j.id = 1;
    j.nomeArquivo = "high_addr";
    j.instrucoes = {0xF000};
    j.variaveis = {{0xFFF0, 0xCAFE}, {0xFFFF, 0xBABE}};
    mmu.registerProcess(1, j);

    MemoryAccessResult r1 = mmu.readWord(1, 0xFFF0, false, 1);
    CHECK(r1.fault && r1.value == 0xCAFE);
    MemoryAccessResult r2 = mmu.readWord(1, 0xFFFF, false, 100);
    CHECK(r2.fault && r2.value == 0xBABE);

    std::cout << "[OK] testOffsetBits3AndHighAddresses\n";
}

void testSegmentProtectionAndConfigValidation() {
    MemoryConfig badCfg;
    badCfg.userFrames = 65535;
    badCfg.osReservedFrames = 1; // soma 65536 > 65535
    bool threwCfg = false;
    try {
        TanenbaumMemoryManager badMmu(badCfg);
    } catch (const std::invalid_argument&) {
        threwCfg = true;
    }
    CHECK(threwCfg);

    MemoryConfig cfg;
    cfg.offsetBits = 4;
    cfg.userFrames = 4;
    TanenbaumMemoryManager mmu(cfg);

    JobData j = makeDummyJob(1, 8, 64);
    mmu.registerProcess(1, j);

    bool threwWriteText = false;
    try {
        mmu.writeWord(1, 2, 0x1234, 1);
    } catch (const std::runtime_error&) {
        threwWriteText = true;
    }
    CHECK(threwWriteText);

    bool threwExecData = false;
    try {
        mmu.readWord(1, 10, true, 2);
    } catch (const std::runtime_error&) {
        threwExecData = true;
    }
    CHECK(threwExecData);

    std::cout << "[OK] testSegmentProtectionAndConfigValidation\n";
}

void testDirtyWriteBackCrossProcessAndRelease() {
    MemoryConfig cfg;
    cfg.offsetBits = 4;
    cfg.userFrames = 1; // Apenas 1 moldura de usuario para forcar substituicao cruzada
    cfg.policy = ReplacementPolicy::FIFO;
    TanenbaumMemoryManager mmu(cfg);

    JobData j1 = makeDummyJob(1, 4, 64);
    JobData j2 = makeDummyJob(2, 4, 64);
    mmu.registerProcess(1, j1);
    mmu.registerProcess(2, j2);

    // P1 escreve no bloco 1 (suja a unica moldura disponivel)
    MemoryAccessResult w1 = mmu.writeWord(1, 0x10, 0xBEEF, 1);
    CHECK(w1.fault && !w1.eviction);

    // P2 acessa bloco 2 -> expulsa bloco sujo de P1 -> write-back (+50) + read (+50) + RAM (+1) = 101
    MemoryAccessResult r2 = mmu.readWord(2, 0x20, false, 100);
    CHECK(r2.fault && r2.eviction && r2.dirtyWriteBack);
    CHECK(r2.latencyCycles == 101);
    CHECK(mmu.inspectWord(1, 0x10) == 0xBEEF);

    // P2 modifica seu bloco e encerra: releaseProcessFrames deve persistir no backing store e liberar moldura
    MemoryAccessResult w2 = mmu.writeWord(2, 0x21, 0x1234, 250);
    CHECK(w2.hit);
    mmu.releaseProcessFrames(2);
    CHECK(!mmu.getFrames()[1].occupied);
    CHECK(mmu.inspectWord(2, 0x21) == 0x1234);

    // P1 recarrega bloco 1 sem eviction pois moldura foi liberada
    MemoryAccessResult r3 = mmu.readWord(1, 0x10, false, 300);
    CHECK(r3.fault && !r3.eviction && r3.value == 0xBEEF);

    std::cout << "[OK] testDirtyWriteBackCrossProcessAndRelease\n";
}

uint64_t runReferenceTrace(const std::vector<uint16_t>& blockSeq,
                           ReplacementPolicy policy,
                           uint16_t frames) {
    MemoryConfig cfg;
    cfg.offsetBits = 4;
    cfg.userFrames = frames;
    cfg.policy = policy;
    cfg.maxLogicalWords = 256;

    TanenbaumMemoryManager mmu(cfg);
    JobData j = makeDummyJob(1, 1, 256);
    mmu.registerProcess(1, j);

    uint64_t t = 1;
    for (uint16_t blk : blockSeq) {
        uint16_t addr = static_cast<uint16_t>(((blk + 1u) << 4) + 1u);
        mmu.readWord(1, addr, false, t);
        t += 100; // Espaca o tempo para evitar que pinnedUntilCycle altere o trace teorico
    }
    return mmu.getStats().faults;
}

void testBeladyAnomalyFifoVsLruInclusion() {
    // Sequencia classica (Tanenbaum, Aula 11): <0,1,2,3,0,1,4,0,1,2,3,4>
    // FIFO: 3 molduras = 9 faltas, 4 molduras = 10 faltas (Anomalia de Belady)
    // LRU : 3 molduras = 10 faltas, 4 molduras = 8 faltas (Propriedade de Inclusao)
    const std::vector<uint16_t> seq = {0, 1, 2, 3, 0, 1, 4, 0, 1, 2, 3, 4};

    const uint64_t fifo3 = runReferenceTrace(seq, ReplacementPolicy::FIFO, 3);
    const uint64_t fifo4 = runReferenceTrace(seq, ReplacementPolicy::FIFO, 4);
    const uint64_t lru3  = runReferenceTrace(seq, ReplacementPolicy::LRU, 3);
    const uint64_t lru4  = runReferenceTrace(seq, ReplacementPolicy::LRU, 4);

    CHECK(fifo3 == 9);
    CHECK(fifo4 == 10);
    CHECK(fifo4 > fifo3);

    CHECK(lru3 == 10);
    CHECK(lru4 == 8);
    CHECK(lru4 <= lru3);

    std::cout << "[OK] testBeladyAnomalyFifoVsLruInclusion (FIFO: 3f=" << fifo3
              << " -> 4f=" << fifo4 << " | LRU: 3f=" << lru3 << " -> 4f=" << lru4 << ")\n";
}

} // namespace

int main() {
    testBitSlicingAndTranslation();
    testOffsetBits3AndHighAddresses();
    testSegmentProtectionAndConfigValidation();
    testDirtyWriteBackCrossProcessAndRelease();
    testBeladyAnomalyFifoVsLruInclusion();
    std::cout << "Todos os testes da MMU Tanenbaum passaram.\n";
    return 0;
}
