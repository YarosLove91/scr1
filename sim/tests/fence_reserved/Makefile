src_dir := $(dir $(lastword $(MAKEFILE_LIST)))

c_src := fence_reserved.c

# The trap trampoline (.text.trap_trampoline: `j trap_entry`) is designed
# for crt.S and needs crt + trampoline within JAL range (<1MB). The parent
# flow passes TCM=1 for CFG=MAX, where link_tcm.ld orphans the trampoline
# >1MB away from trap_entry (R_RISCV_JAL truncated) - force the RAM layout.
# `override` is required: TCM arrives as a command-line variable.
override TCM := 0

# Freestanding link: no libc/libgcc.
ADD_CFLAGS := -ffreestanding -fno-builtin
LDFLAGS := -nostartfiles -nostdlib -march=rv32$(ARCH)_zicsr_zifencei -mabi=$(ABI)

include $(inc_dir)/common.mk

default: log_requested_tgt $(bld_dir)/fence_reserved.elf $(bld_dir)/fence_reserved.hex $(bld_dir)/fence_reserved.dump

log_requested_tgt:
	echo fence_reserved.hex>> $(bld_dir)/test_info

clean:
	$(RM) $(c_objs) $(asm_objs) $(bld_dir)/fence_reserved.elf $(bld_dir)/fence_reserved.hex $(bld_dir)/fence_reserved.dump
