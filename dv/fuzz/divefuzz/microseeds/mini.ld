OUTPUT_ARCH("riscv")
ENTRY(_start)
MEMORY { RAM (rwx) : ORIGIN = 0x0, LENGTH = 64K }
SECTIONS {
  .text.init 0 : {
    FILL(0)
    . = 0xF4; LONG(0x00000013)
    . = 0xF8; LONG(0x0000006F)
    . = 0x200; *(.text.init)
  } >RAM
  .text : { *(.text .text.*) } >RAM
}
