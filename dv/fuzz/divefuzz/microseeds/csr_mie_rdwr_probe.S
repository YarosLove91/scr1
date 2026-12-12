  .section .text.init
  .globl _start
_start:
  la   t6, handler
  csrw mtvec, t6         # own 64B-aligned handler (no 0x1C0 trap loop)
  li   t0, 0
  csrw mie, t0           # mie = 0
  li   gp, 0xDEAD        # sentinel
  li   a2, -1
  csrrc gp, mie, a2      # A: gp <- old mie (0); DUT loses rd_wr here
  add  s9, gp, zero      # REVEAL gp: golden s9=0; if arch write lost -> 0xDEAD
  li   s7, 0xBEEF        # sentinel
  li   t3, 8
  csrrs s7, mstatus, t3  # J: s7 <- old mstatus (0x1880); MIE <- 1
  add  s10, s7, zero     # REVEAL s7: golden 0x1880
  li   t3, 8
  csrrc s8, mstatus, t3  # K: MIE <- 0; s8 <- 0x1888
  add  s11, s8, zero     # REVEAL s8: golden 0x1888
  li   a0, 0
  j    0xF8
  .align 6
handler:
  li   a0, 1
  j    0xF8
