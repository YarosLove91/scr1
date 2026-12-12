src_dir := $(dir $(lastword $(MAKEFILE_LIST)))

c_src := csr_hiwrite.c

# Freestanding link: no libc/libgcc.
ADD_CFLAGS := -ffreestanding -fno-builtin
LDFLAGS := -nostartfiles -nostdlib -march=rv32$(ARCH)_zicsr_zifencei -mabi=$(ABI)

include $(inc_dir)/common.mk

default: log_requested_tgt $(bld_dir)/csr_hiwrite.elf $(bld_dir)/csr_hiwrite.hex $(bld_dir)/csr_hiwrite.dump

log_requested_tgt:
	echo csr_hiwrite.hex>> $(bld_dir)/test_info

clean:
	$(RM) $(c_objs) $(asm_objs) $(bld_dir)/csr_hiwrite.elf $(bld_dir)/csr_hiwrite.hex $(bld_dir)/csr_hiwrite.dump
