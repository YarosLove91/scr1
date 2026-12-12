#------------------------------------------------------------------------------
# Makefile for SCR1
#------------------------------------------------------------------------------

# PARAMETERS

# CFG = <MAX, BASE, MIN, CUSTOM>
# BUS = <AHB, AXI>

export CFG      ?= MAX
export BUS      ?= AHB

ifeq ($(CFG), MAX)
# Predefined configuration SCR1_CFG_RV32IMC_MAX
    override ARCH         := IMC
    override VECT_IRQ     := 1
    override IPIC         := 1
    override TCM          := 1
    override SIM_CFG_DEF  := SCR1_CFG_RV32IMC_MAX
else
    ifeq ($(CFG), BASE)
    # Predefined configuration SCR1_CFG_RV32IC_BASE
        override ARCH         := IC
        override VECT_IRQ     := 1
        override IPIC         := 1
        override TCM          := 1
        override SIM_CFG_DEF  := SCR1_CFG_RV32IC_BASE
    else
        ifeq ($(CFG), MIN)
        # Predefined configuration SCR1_CFG_RV32EC_MIN
            override ARCH         := EC
            override VECT_IRQ     := 0
            override IPIC         := 0
            override TCM          := 1
            override SIM_CFG_DEF  := SCR1_CFG_RV32EC_MIN
        else
        # CUSTOM configuration. Parameters can be overwritten
            # These options are for compiling tests only. Set the corresponding RTL parameters manually in the file scr1_arch_description.svh.
            # ARCH = <IMC, IC, IM, I, EMC, EM, EC, E>
            # VECT_IRQ = <0, 1>
            # IPIC = <0, 1>
            # TCM = <0, 1>
            ARCH      ?= IMC
            VECT_IRQ  ?= 0
            IPIC      ?= 0
            TCM       ?= 0
            SIM_CFG_DEF  = SCR1_CFG_$(CFG)
        endif
    endif
endif

# export all overrided variables
export ARCH
export VECT_IRQ
export IPIC
export TCM
export SIM_CFG_DEF

ARCH_lowercase = $(shell echo $(ARCH) | tr A-Z a-z)
BUS_lowercase  = $(shell echo $(BUS)  | tr A-Z a-z)

ifeq ($(ARCH_lowercase),)
    ARCH_tmp = imc
else
    ifneq (,$(findstring e,$(ARCH_lowercase)))
        ARCH_tmp   += e
        EXT_CFLAGS += -D__RVE_EXT
    else
        ARCH_tmp   += i
    endif
    ifneq (,$(findstring m,$(ARCH_lowercase)))
        ARCH_tmp   := $(ARCH_tmp)m
    endif
    ifneq (,$(findstring c,$(ARCH_lowercase)))
        ARCH_tmp   := $(ARCH_tmp)c
        EXT_CFLAGS += -D__RVC_EXT
    endif
    ifneq (,$(findstring b,$(ARCH_lowercase)))
        ARCH_tmp   := $(ARCH_tmp)b
    endif
endif

override ARCH=$(ARCH_tmp)

# Legacy knob: the batch tracelog concatenator (scr1_tracelog.sv, TRACE=1) has
# been removed; TRACE only remains in the build directory name for path
# compatibility. Use TRACE_LOGGER / TRACE_DISASM / STATE_DUMP instead.
TRACE ?= 0

# Use this parameter to enable the instruction trace / disassembler (Verilator)
TRACE_DISASM ?= 0

export SIM_TRACE_DEF :=

ifeq ($(TRACE_DISASM), 1)
    override SIM_TRACE_DEF += SCR1_TRACE_DISASM_EN
else
    override SIM_TRACE_DEF += SCR1_TRACE_DISASM_DIS
endif

# Trace output directory. The simulator is launched once per test, so every run
# writes exactly one trace and one VCD: build/trace/<test>.{log,vcd}
VCD_DIR ?= $(CURDIR)/build/trace
# $$name is the shell variable with the current test name (set in the run loops)
VCD_OPT = +VCD_FILE=$(VCD_DIR)/$${name}.vcd
$(shell mkdir -p $(VCD_DIR))

# Use this parameter to enable the program execution text trace logger
TRACE_LOGGER ?= 0
# Append the decoded mnemonic/operands next to the raw opcode
TRACE_LOGGER_DISASM ?= 0
# Append mcause/mepc/mtval/mtvec to trap lines
TRACE_LOGGER_TRAP_DETAIL ?= 1

ifeq ($(TRACE_LOGGER), 1)
    override SIM_TRACE_DEF += SCR1_TRACE_LOGGER_EN
    TRACE_LOG_DIR ?= $(CURDIR)/build/trace
    TRACE_LOG_OPT = +TRACE_LOG=$(TRACE_LOG_DIR)/$${name}.log
    $(shell mkdir -p $(TRACE_LOG_DIR))
    ifeq ($(TRACE_LOGGER_DISASM), 1)
        override SIM_TRACE_DEF += SCR1_TRACE_LOGGER_DISASM_EN
    endif
    ifeq ($(TRACE_LOGGER_TRAP_DETAIL), 1)
        override SIM_TRACE_DEF += SCR1_TRACE_LOGGER_TRAP_DETAIL_EN
    endif
else
    TRACE_LOG_OPT =
endif

# Dump the final architectural state (GPR/CSR) from the Verilator testbench
STATE_DUMP ?= 0
# Per-test state directory (files are <test>_state.txt)
STATE_DIR ?= $(CURDIR)/build/trace
# Fallback file name when no test_info is available
STATE_FILE ?= scr1_final_state.txt
# PC at which the snapshot is taken (default: SCR1_SIM_EXIT_ADDR); "none" disables
FINAL_PC ?= 0xF8
# Optional wrapper-side cycle limit; 0 disables
MAX_CYCLES ?= 0

ifeq ($(STATE_DUMP), 1)
    ifeq ($(filter /%,$(STATE_FILE)),)
        STATE_FILE_PATH := $(STATE_DIR)/$(STATE_FILE)
    else
        STATE_FILE_PATH := $(STATE_FILE)
    endif
    STATE_DUMP_OPT = +STATE_DIR=$(STATE_DIR) +STATE_FILE=$(STATE_FILE_PATH) +FINAL_PC=$(FINAL_PC)
    ifneq ($(MAX_CYCLES), 0)
        STATE_DUMP_OPT += +MAX_CYCLES=$(MAX_CYCLES)
    endif
    $(shell mkdir -p $(STATE_DIR))
else
    STATE_DUMP_OPT =
endif

export STATE_DUMP


# Use this parameter to pass additional options for simulation build command
SIM_BUILD_OPTS ?=

# Use this parameter to set the list of tests to run
# TARGETS = <riscv_isa, riscv_compliance, riscv_arch, coremark, dhrystone21, hello, isr_sample>
export TARGETS :=


export XLEN  ?= 32
export ABI   ?= ilp32
# Testbench memory delay patterns\
  (FFFFFFFF - no delay, 00000000 - random delay, 00000001 - max delay)
imem_pattern ?= FFFFFFFF
dmem_pattern ?= FFFFFFFF

VCS_OPTS       ?=
MODELSIM_OPTS  ?=
NCSIM_OPTS     ?=
VERILATOR_OPTS ?=

current_goal := $(MAKECMDGOALS:run_%=%)
ifeq ($(current_goal),)
    current_goal := verilator
endif

# Paths
export root_dir := $(shell pwd)
export tst_dir  := $(root_dir)/sim/tests
export inc_dir  := $(tst_dir)/common
export bld_dir  := $(root_dir)/build/$(current_goal)_$(BUS)_$(CFG)_$(ARCH)_IPIC_$(IPIC)_TCM_$(TCM)_VIRQ_$(VECT_IRQ)_TRACE_$(TRACE)_DISASM_$(TRACE_DISASM)_STATE_$(STATE_DUMP)

test_results := $(bld_dir)/test_results.txt
test_info    := $(bld_dir)/test_info
sim_results  := $(bld_dir)/sim_results.txt

todo_list    := $(bld_dir)/todo.txt
# Environment
export CROSS_PREFIX  ?= riscv64-unknown-elf-
export RISCV_GCC     ?= $(CROSS_PREFIX)gcc
export RISCV_OBJDUMP ?= $(CROSS_PREFIX)objdump -D
export RISCV_OBJCOPY ?= $(CROSS_PREFIX)objcopy -O verilog
export RISCV_READELF ?= $(CROSS_PREFIX)readelf -s
#--
ifneq (,$(findstring axi,$(BUS_lowercase)))
export rtl_top_files := axi_top.files
export rtl_tb_files  := axi_tb.files
export top_module    := scr1_top_tb_axi
else
export rtl_top_files := ahb_top.files
export rtl_tb_files  := ahb_tb.files
export top_module    := scr1_top_tb_ahb
endif

ifneq (,$(findstring e,$(ARCH_lowercase)))
# Tests can be compiled for RVE only if gcc version 8.0.0 or higher
    GCCVERSIONGT7 := $(shell expr `$(RISCV_GCC) -dumpfullversion | cut -f1 -d'.'` \> 7)
    ifeq "$(GCCVERSIONGT7)" "1"
        ABI := ilp32e
    endif
endif

#--
ifeq (,$(findstring e,$(ARCH_lowercase)))
    # Comment this target if you don't want to run the riscv_isa
    TARGETS += riscv_isa

    # Comment this target if you don't want to run the riscv_compliance
    TARGETS += riscv_compliance
endif

# Comment this target if you don't want to run the riscv_arch
TARGETS += riscv_arch

# Comment this target if you don't want to run the isr_sample
TARGETS += isr_sample

# Comment this target if you don't want to run the coremark
TARGETS += coremark

# Comment this target if you don't want to run the dhrystone
TARGETS += dhrystone21

# Comment this target if you don't want to run the hello test
TARGETS += hello

# When RVE extension is on, we want to exclude some tests, even if they are given from the command line
ifneq (,$(findstring e,$(ARCH_lowercase)))
    excluded := riscv_isa riscv_compliance
    excluded := $(filter $(excluded), $(TARGETS))
    $(foreach test,$(excluded),$(warning Warning! $(test) test is not intended to run on an RVE extension, skipping it))
    override TARGETS := $(filter-out $(excluded), $(TARGETS))
endif

ifeq (,$(strip $(TARGETS)))
    $(error Error! No tests included, aborting)
endif

# Targets
.PHONY: tests run_modelsim run_vcs run_ncsim run_verilator run_verilator_wf

default: clean_test_list run_verilator

clean_test_list:
	rm -f $(test_info) $(test_info).one $(test_results).one

echo_out: tests
	@echo "                          Test               | build | simulation " ;
	@echo "$$(cat $(test_results))"

tests: $(TARGETS)

$(test_info): clean_test_list clean_hex tests
	cd $(bld_dir)

isr_sample: | $(bld_dir)
	$(MAKE) -C $(tst_dir)/isr_sample ARCH=$(ARCH) IPIC=$(IPIC) VECT_IRQ=$(VECT_IRQ)

dhrystone21: | $(bld_dir)
	$(MAKE) -C $(tst_dir)/benchmarks/dhrystone21 EXT_CFLAGS="$(EXT_CFLAGS)" ARCH=$(ARCH)

coremark: | $(bld_dir)
	-$(MAKE) -C $(tst_dir)/benchmarks/coremark EXT_CFLAGS="$(EXT_CFLAGS)" ARCH=$(ARCH)

riscv_isa: | $(bld_dir)
	$(MAKE) -C $(tst_dir)/riscv_isa ARCH=$(ARCH)

riscv_compliance: | $(bld_dir)
	$(MAKE) -C $(tst_dir)/riscv_compliance ARCH=$(ARCH)

riscv_arch: | $(bld_dir)
	$(MAKE) -C $(tst_dir)/riscv_arch ARCH=$(ARCH)

hello: | $(bld_dir)
	-$(MAKE) -C $(tst_dir)/hello EXT_CFLAGS="$(EXT_CFLAGS)" ARCH=$(ARCH)

fern: | $(bld_dir)
	$(MAKE) -C $(tst_dir)/fern EXT_CFLAGS="$(EXT_CFLAGS)" ARCH=$(ARCH)

a5_1: | $(bld_dir)
	$(MAKE) -C $(tst_dir)/a5_1 EXT_CFLAGS="$(EXT_CFLAGS)" ARCH=$(ARCH)

conway: | $(bld_dir)
	$(MAKE) -C $(tst_dir)/conway EXT_CFLAGS="$(EXT_CFLAGS)" ARCH=$(ARCH)

longrun: | $(bld_dir)
	$(MAKE) -C $(tst_dir)/longrun EXT_CFLAGS="$(EXT_CFLAGS)" ARCH=$(ARCH)

clean_hex: | $(bld_dir)
	$(RM) $(bld_dir)/*.hex

$(bld_dir):
	mkdir -p $(bld_dir)

# One simulator run per test: each launch gets a single-line test list and
# produces exactly one trace log / one VCD / one state file (<test>.*).
# Shared reports (test_results.txt, sim_results.txt) are accumulated per make run.
define run_test_list
	while IFS= read -r hex || [ -n "$$hex" ]; do \
		[ -z "$$hex" ] && continue; \
		name=`basename "$$hex" .hex`; \
		printf '%s\n' "$$hex" > $(test_info).one; \
		printf "" > $(test_results).one; \
		$(1) \
		+test_info=$(test_info).one \
		+test_results=$(test_results).one \
		$(TRACE_LOG_OPT) \
		$(2) \
		+imem_pattern=$(imem_pattern) \
		+dmem_pattern=$(dmem_pattern) \
		$(3) | tee -a $(sim_results); \
		cat $(test_results).one >> $(test_results); \
	done < $(test_info); \
	rm -f $(test_info).one $(test_results).one
endef

run_vcs: $(test_info)
	$(MAKE) -C $(root_dir)/sim build_vcs SIM_CFG_DEF="$(SIM_CFG_DEF)" SIM_TRACE_DEF="$(SIM_TRACE_DEF)" SIM_BUILD_OPTS="$(SIM_BUILD_OPTS)";
	printf "" > $(test_results);
	cd $(bld_dir); \
	echo $(top_module) | tee $(sim_results); \
	$(call run_test_list,$(bld_dir)/simv -V,, $(VCS_OPTS)); \
	printf "                          Test               | build | simulation \n" ; \
	printf "$$(cat $(test_results)) \n"
run_modelsim: $(test_info)
	$(MAKE) -C $(root_dir)/sim build_modelsim SIM_CFG_DEF="$(SIM_CFG_DEF)" SIM_TRACE_DEF="$(SIM_TRACE_DEF)" SIM_BUILD_OPTS="$(SIM_BUILD_OPTS)"; \
	printf "" > $(test_results); \
	cd $(bld_dir); \
	echo $(top_module) | tee $(sim_results); \
	$(call run_test_list,vsim -c -do "run -all" +nowarn3691,,$(MODELSIM_OPTS) work.$(top_module)); \
	printf "Simulation performed on $$(vsim -version) \n" ;\
	printf "                          Test               | build | simulation \n" ; \
	printf "$$(cat $(test_results)) \n"

run_ncsim: $(test_info)
	$(MAKE) -C $(root_dir)/sim build_ncsim SIM_CFG_DEF="$(SIM_CFG_DEF)" SIM_TRACE_DEF="$(SIM_TRACE_DEF)" SIM_BUILD_OPTS="$(SIM_BUILD_OPTS)";
	printf "" > $(test_results);
	cd $(bld_dir); \
	echo $(top_module) | tee $(sim_results); \
	$(call run_test_list,irun -R -64bit,, $(NCSIM_OPTS)); \
	printf "Simulation performed on $$(irun -version) \n" ;\
	printf "                          Test               | build | simulation \n" ; \
	printf "$$(cat $(test_results)) \n"

run_verilator: $(test_info)
	$(MAKE) -C $(root_dir)/sim build_verilator SIM_CFG_DEF="$(SIM_CFG_DEF)" SIM_TRACE_DEF="$(SIM_TRACE_DEF)" SIM_BUILD_OPTS="$(SIM_BUILD_OPTS)";
	printf "" > $(test_results);
	cd $(bld_dir); \
	echo $(top_module) | tee $(sim_results); \
	$(call run_test_list,$(bld_dir)/verilator/V$(top_module),$(STATE_DUMP_OPT),$(VERILATOR_OPTS)); \
	printf "Simulation performed on $$(verilator -version) \n" ;\
	printf "                          Test               | build | simulation \n" ; \
	printf "$$(cat $(test_results)) \n"

run_verilator_wf: $(test_info)
	$(MAKE) -C $(root_dir)/sim build_verilator_wf SIM_CFG_DEF="$(SIM_CFG_DEF)" SIM_TRACE_DEF="$(SIM_TRACE_DEF)" SIM_BUILD_OPTS="$(SIM_BUILD_OPTS)";
	printf "" > $(test_results);
	cd $(bld_dir); \
	mkdir -p $(root_dir)/build/trace; \
	echo $(top_module) | tee $(sim_results); \
	$(call run_test_list,$(bld_dir)/verilator/V$(top_module),$(STATE_DUMP_OPT) $(VCD_OPT),$(VERILATOR_OPTS)); \
	printf "Simulation performed on $$(verilator -version) \n" ;\
	printf "                          Test               | build | simulation \n" ; \
	printf "$$(cat $(test_results)) \n"
clean:
	$(RM) -R $(root_dir)/build/*
#	$(MAKE) -C $(tst_dir)/benchmarks/dhrystone21 clean
#	$(MAKE) -C $(tst_dir)/riscv_isa clean
#	$(MAKE) -C $(tst_dir)/riscv_compliance clean
#	$(MAKE) -C $(tst_dir)/riscv_arch clean
#	$(RM) $(test_info)
