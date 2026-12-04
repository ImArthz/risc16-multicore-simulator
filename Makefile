# ==============================================================================
# Makefile - Simulador Multicore RISC 16-bits & Modelo Tanenbaum
# Compatível com Linux (make) e Windows MinGW-w64 (mingw32-make)
# ==============================================================================

CXX       := g++
CXXFLAGS  := -std=c++17 -Wall -Wextra -Wpedantic -O2 -MMD -MP -I. -Isrc
LDFLAGS   :=

ifeq ($(OS),Windows_NT)
    EXE_EXT := .exe
    LDFLAGS += -static
    ifdef MSYSTEM
        MKDIR_P = mkdir -p $(1)
        RM_RF   = rm -rf $(1)
        RUN_BIN = ./$(1)
    else
        MKDIR_P = powershell -NoProfile -Command "New-Item -ItemType Directory -Force -Path '$(1)' | Out-Null"
        RM_RF   = powershell -NoProfile -Command "foreach ($$p in '$(1)'.Split(' ',[System.StringSplitOptions]::RemoveEmptyEntries)) { if (Test-Path -LiteralPath $$p) { Remove-Item -LiteralPath $$p -Recurse -Force -ErrorAction SilentlyContinue } }"
        RUN_BIN = $(subst /,\,$(1))
    endif
else
    EXE_EXT :=
    MKDIR_P = mkdir -p $(1)
    RM_RF   = rm -rf $(1)
    RUN_BIN = ./$(1)
endif

# Diretórios
SRC_DIR     := src
CPU_DIR     := $(SRC_DIR)/cpu
REG_DIR     := $(CPU_DIR)/registers
ULA_DIR     := $(CPU_DIR)/ula
CONTROL_DIR := $(CPU_DIR)/control
MEM_DIR     := $(SRC_DIR)/memory
KERNEL_DIR  := $(SRC_DIR)/kernel
LOADER_DIR  := loader
TESTS_DIR   := src/cpu/test
BUILD_DIR   := build

# Executável principal
TARGET    := simulador$(EXE_EXT)

# Fontes dos módulos (excluindo main.cpp)
COMMON_SRCS := \
    $(SRC_DIR)/so.cpp \
    $(SRC_DIR)/memory.cpp \
    $(MEM_DIR)/memory_manager.cpp \
    $(KERNEL_DIR)/scheduler.cpp \
    $(KERNEL_DIR)/multicore_kernel.cpp \
    $(CONTROL_DIR)/control_unit.cpp \
    $(CPU_DIR)/cpu.cpp \
    $(REG_DIR)/register_bank.cpp \
    $(REG_DIR)/register_table.cpp \
    $(ULA_DIR)/ula.cpp \
    $(LOADER_DIR)/batch_manager.cpp \
    $(LOADER_DIR)/clock_core.cpp \
    $(LOADER_DIR)/metrics.cpp \
    $(LOADER_DIR)/parser.cpp \
    $(LOADER_DIR)/ram_loader.cpp \
    $(LOADER_DIR)/reporter.cpp

COMMON_OBJS := $(patsubst %.cpp, $(BUILD_DIR)/%.o, $(COMMON_SRCS))
MAIN_OBJ    := $(BUILD_DIR)/main.o

# Binários de teste (6 legados + 2 multicore/Tanenbaum)
TEST_ULA_BIN       := $(BUILD_DIR)/test_ula$(EXE_EXT)
TEST_REG_BIN       := $(BUILD_DIR)/test_registers$(EXE_EXT)
TEST_CPU_BIN       := $(BUILD_DIR)/test_cpu$(EXE_EXT)
TEST_CONTROL_BIN   := $(BUILD_DIR)/test_control_unit$(EXE_EXT)
TEST_MEM_BIN       := $(BUILD_DIR)/test_memoria$(EXE_EXT)
TEST_CPU_MEM_BIN   := $(BUILD_DIR)/test_cpu_memoria$(EXE_EXT)
TEST_MMU_BIN       := $(BUILD_DIR)/test_mmu_tanenbaum$(EXE_EXT)
TEST_MULTICORE_BIN := $(BUILD_DIR)/test_multicore_kernel$(EXE_EXT)

TEST_SRCS := \
    $(TESTS_DIR)/test_ula.cpp \
    $(TESTS_DIR)/test_registers.cpp \
    $(TESTS_DIR)/test_cpu_integration.cpp \
    $(TESTS_DIR)/test_control_unit.cpp \
    tests/teste_memoria.cpp \
    tests/teste_cpu_memoria.cpp \
    tests/teste_mmu_tanenbaum.cpp \
    tests/teste_multicore_kernel.cpp

DEPS := $(patsubst %.cpp, $(BUILD_DIR)/%.d, main.cpp $(COMMON_SRCS) $(TEST_SRCS))

.PHONY: all run run_baseline test test_ula test_registers test_cpu test_control_unit test_memoria test_cpu_memoria test_mmu test_multicore clean help

all: $(TARGET)

$(TARGET): $(MAIN_OBJ) $(COMMON_OBJS)
	@echo [LINK] $@
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS)
	@echo [OK] Compilacao concluida: $(TARGET)

$(BUILD_DIR)/%.o: %.cpp
	@$(call MKDIR_P,$(dir $@))
	@echo [CXX] $<
	$(CXX) $(CXXFLAGS) -c $< -o $@

run: $(TARGET)
	@echo [RUN] $(TARGET) - modo multicore padrao...
	@$(call RUN_BIN,$(TARGET))

run_baseline: $(TARGET)
	@echo [RUN] $(TARGET) --baseline - modo single-core legado...
	@$(call RUN_BIN,$(TARGET)) --baseline

$(TEST_ULA_BIN): $(BUILD_DIR)/$(TESTS_DIR)/test_ula.o $(BUILD_DIR)/$(ULA_DIR)/ula.o
	@$(call MKDIR_P,$(BUILD_DIR))
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS)

$(TEST_REG_BIN): $(BUILD_DIR)/$(TESTS_DIR)/test_registers.o $(BUILD_DIR)/$(REG_DIR)/register_bank.o $(BUILD_DIR)/$(REG_DIR)/register_table.o
	@$(call MKDIR_P,$(BUILD_DIR))
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS)

$(TEST_CPU_BIN): $(BUILD_DIR)/$(TESTS_DIR)/test_cpu_integration.o $(COMMON_OBJS)
	@$(call MKDIR_P,$(BUILD_DIR))
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS)

$(TEST_CONTROL_BIN): $(BUILD_DIR)/$(TESTS_DIR)/test_control_unit.o \
                     $(BUILD_DIR)/$(CONTROL_DIR)/control_unit.o \
                     $(BUILD_DIR)/$(SRC_DIR)/memory.o \
                     $(BUILD_DIR)/$(REG_DIR)/register_bank.o \
                     $(BUILD_DIR)/$(ULA_DIR)/ula.o
	@$(call MKDIR_P,$(BUILD_DIR))
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS)

$(TEST_MEM_BIN): $(BUILD_DIR)/tests/teste_memoria.o $(BUILD_DIR)/$(SRC_DIR)/memory.o
	@$(call MKDIR_P,$(BUILD_DIR))
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS)

$(TEST_CPU_MEM_BIN): $(BUILD_DIR)/tests/teste_cpu_memoria.o \
                     $(BUILD_DIR)/$(SRC_DIR)/memory.o \
                     $(BUILD_DIR)/$(CPU_DIR)/cpu.o \
                     $(BUILD_DIR)/$(CONTROL_DIR)/control_unit.o \
                     $(BUILD_DIR)/$(REG_DIR)/register_bank.o \
                     $(BUILD_DIR)/$(REG_DIR)/register_table.o \
                     $(BUILD_DIR)/$(ULA_DIR)/ula.o
	@$(call MKDIR_P,$(BUILD_DIR))
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS)

$(TEST_MMU_BIN): $(BUILD_DIR)/tests/teste_mmu_tanenbaum.o $(BUILD_DIR)/$(MEM_DIR)/memory_manager.o
	@$(call MKDIR_P,$(BUILD_DIR))
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS)

$(TEST_MULTICORE_BIN): $(BUILD_DIR)/tests/teste_multicore_kernel.o $(COMMON_OBJS)
	@$(call MKDIR_P,$(BUILD_DIR))
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS)

test_ula: $(TEST_ULA_BIN)
	@echo --- Executando Testes da ULA ---
	@$(call RUN_BIN,$(TEST_ULA_BIN))

test_registers: $(TEST_REG_BIN)
	@echo --- Executando Testes dos Registradores ---
	@$(call RUN_BIN,$(TEST_REG_BIN))

test_cpu: $(TEST_CPU_BIN)
	@echo --- Executando Teste de Integracao da CPU ---
	@$(call RUN_BIN,$(TEST_CPU_BIN))

test_control_unit: $(TEST_CONTROL_BIN)
	@echo --- Executando Testes da Unidade de Controle ---
	@$(call RUN_BIN,$(TEST_CONTROL_BIN))

test_memoria: $(TEST_MEM_BIN)
	@echo --- Executando Testes de Memoria Legada ---
	@$(call RUN_BIN,$(TEST_MEM_BIN))

test_cpu_memoria: $(TEST_CPU_MEM_BIN)
	@echo --- Executando Testes CPU + Memoria Legada ---
	@$(call RUN_BIN,$(TEST_CPU_MEM_BIN))

test_mmu: $(TEST_MMU_BIN)
	@echo --- Executando Testes da MMU Tanenbaum: Bit-Slicing, FIFO, LRU, Belady ---
	@$(call RUN_BIN,$(TEST_MMU_BIN))

test_multicore: $(TEST_MULTICORE_BIN)
	@echo --- Executando Testes do Kernel Multicore, Escalonadores e Determinismo ---
	@$(call RUN_BIN,$(TEST_MULTICORE_BIN))

test: test_registers test_ula test_control_unit test_cpu test_memoria test_cpu_memoria test_mmu test_multicore
	@echo ==========================================
	@echo   TODOS OS 8 TESTES PASSARAM COM SUCESSO
	@echo ==========================================

clean:
	@echo [CLEAN] Removendo arquivos de build...
	@$(call RM_RF,$(BUILD_DIR) $(TARGET) output.dat log logs)
	@echo [CLEAN] Concluido.

help:
	@echo Comandos disponiveis no Makefile:
	@echo   make                - Compila o simulador multicore
	@echo   make run            - Compila e executa o simulador multicore
	@echo   make run_baseline   - Executa o simulador single-core legado
	@echo   make test           - Compila e executa todas as 8 suites de teste
	@echo   make test_mmu       - Testa bit-slicing, protecao, FIFO, LRU e Belady
	@echo   make test_multicore - Testa escalonadores, preempcao, metricas e determinismo
	@echo   make clean          - Limpa build e artefatos temporarios

-include $(DEPS)
