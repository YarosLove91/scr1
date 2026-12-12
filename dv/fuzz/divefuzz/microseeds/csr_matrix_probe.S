  .section .text.init
  .globl _start
_start:
  li   t0, 0
  csrw mie, t0            # mie = 0
  csrw mscratch, t0       # mscratch = 0
  li   a2, -1
  csrrc gp, mie, a2       # A: C mie, old=0, rs1val=-1   (seed0 repro)
  csrrc t1, mscratch, a2  # B: C mscratch, old=0, rs1val=-1
  li   a3, 0
  csrrs s5, mie, a3       # C: S mie, old=0, rs1val=0    (seed0 repro #150)
  csrrw t2, mie, a3       # D: W mie, old=0, wdata=0
  li   t3, 0x88
  csrw mie, t3            # mie = 0x88
  csrrc t4, mie, a2       # E: C mie, old=0x88, rs1val=-1
  li   t5, 0x55
  csrw mscratch, t5
  csrrc t6, mscratch, a2  # F: C mscratch, old=0x55
  li   t3, 0x88
  csrw mie, t3
  csrrci a4, mie, 31      # G: Ci mie, old=0x88, imm=31
  csrrsi a5, mie, 8       # H: Si mie, old=0x80, imm=8
  csrrs  s6, mie, zero    # I: pure read mie (rs1=x0)
  li   t3, 0x8
  csrrs s7, mstatus, t3   # J: S mstatus, MIE 0->1 (mie_up extra-cycle path)
  csrrc s8, mstatus, t3   # K: C mstatus, MIE 1->0 (mie_up extra-cycle path)
  li   a0, 0
  j    0xF8
