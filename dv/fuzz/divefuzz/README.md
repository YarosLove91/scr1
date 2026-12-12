# dv/fuzz/divefuzz — DiveFuzz integration kit

Per-seed executor and validation micro-seeds for running DiveFuzz
(CCS'25 differential fuzzer) — or any seed-based fuzzing driver —
against the SCR1 UVM lockstep environment.

## run_scr1_seed.sh

One seed per invocation; verdict = exit code:

| code | meaning | marker in stdout |
|---|---|---|
| 0 | PASS, no divergence | `SCR1_RESULT: PASS` |
| 1 | comparator mismatch or seed self-fail | `[DIFF] ...` remap + `UVM_ERROR`, `SEED_SELF_FAIL a0=...` |
| 2 | watchdog (20000 cycles in-sim, or 60 s wall) | `[scr1_driver.TIMEOUT]` / `WATCHDOG:` |
| 3 | environment error (no binary, bad ELF, ...) | `ENV:` |

* Input: seed `.elf` (objcopy'd internally) or ready verilog `.hex`.
* Comparator: in-process Spike lockstep (per-commit pc/instr/rd + CSR
  presence/address + precise-trap mepc/mcause + run-exit 6-CSR snapshot).
* `[DIFF] different at pc=..., insn=..., reg=..., right=<ref>, wrong=<dut>`
  lines mirror the difftest shape used by DiveFuzz triage across DUTs.

### Prerequisites

```sh
# one-time build of the cosim-enabled binary (~3 min):
make -C dv/uvm build SPIKE_COSIM=1 TIMEOUT_CYCLES=20000 \
     SPIKE_HOME=<spike prefix> CROSS_PREFIX=<xpack prefix>
# per-shell: toolchain for the ELF->hex step
export CROSS_PREFIX=<xpack prefix>   # .../riscv-none-elf-  (or OBJCOPY=...)
```

Env overrides: `UVM_ROOT` (default: derived from this script's location),
`CFG` (default MAX), `OBJCOPY`/`CROSS_PREFIX`, `GOLDEN_HEX` (debug only:
golden image differing from the DUT image — used by the negative controls).

### Campaign use

An external campaign driver calls `bash dv/fuzz/divefuzz/run_scr1_seed.sh
<seed.elf> <logdir>` (repo-root relative) in a parallel pool (e.g. xargs -P).
Measured: ~0.1 s per fuzz-class seed (970 commits), ~37 MB RSS per instance;
an 8-worker smoke finished in 0.62 s total — 16–32 workers are sustainable
on a 24-core host.

## microseeds/ — validation kit (build: `-march=rv32imc_zicsr -mabi=ilp32
-nostdlib -T mini.ld <src>.S -o <out>.elf`)

| seed | content | expected wrapper result |
|---|---|---|
| `pass.S` | `li a0,0; j 0xF8` | exit 0, PASS, csr_diff=6 (exit-CSR calibration fallback) |
| `selffail.S` | `li a0,1; j 0xF8` | exit 1, `SEED_SELF_FAIL a0=0x00000001`, comparator clean |
| `timeout.S` | `j .` at 0x200 | exit 2 (in-sim watchdog @20000 cycles) |
| `csr_mie_rdwr_probe.S` | 11 CSR probes + sentinel reveals + own mtvec handler | exit 0, PASS — regression for the commit-probe rd_wr latch (CSR ops through the extra `SCR1_CSR_INIT→RDY` cycle: any write to `mie`, mstatus.MIE updates) |
| `csr_matrix_probe.S` | same matrix WITHOUT handler, mie=0x88 + MIE=1 | exit 2 by design: timer IRQ (MTIP pending from reset: mtime free-runs, mtimecmp=0) → re-trap storm at reset mtvec 0x1C0 — canary for IRQ/watchdog paths, NOT a bug |

`mini.ld` bakes the seed byte contract: `nop@0xF4`, `j .@0xF8`,
entry `_start` at 0x200, RAM ORIGIN 0x0/64K.

## Seed contract (for seed generators)

rv32imc(_zicsr), M-mode, single segment in RAM 0x0–0xFFFF (NO `@00480000`
TCM segments — the TB has no TCM backdoor), data confined to 0x2000–0xFBFF,
entry at 0x200, `0xF4/0xF8` stub prefix, epilogue `li a0,0; j 0xF8`, own
64B-aligned mtvec handler, `mstatus.MIE=0` kept (the TB timer's MTIP is
pending from reset — enabling MIE with MTIE fires a real IRQ), CSR write
pool {mie, mscratch, mcause, mtval} — misa EXCLUDED (writable-misa in the
golden ISS disables M and diverges from SCR1's WARL-pinned misa),
no mcycleh/minstreth writes (#87), fence/fence.i with zero reserved fields
(#81), no TDU/HDU/IPIC CSR access.
