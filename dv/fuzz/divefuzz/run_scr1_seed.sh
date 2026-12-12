#!/bin/bash
# ============================================================
# run_scr1_seed.sh - per-seed executor for the SCR1 UVM environment
# (DiveFuzz-style differential fuzzing: verdict = exit code)
#
# Usage: run_scr1_seed.sh <seed.elf|seed.hex> [logdir]
# Exit codes: 0=PASS  1=mismatch/SEED_SELF_FAIL  2=timeout  3=env error
#
# Env:
#   UVM_ROOT    dv/uvm tree (default: derived from this script's location)
#   OBJCOPY     riscv objcopy (default: ${CROSS_PREFIX}objcopy, else PATH
#               riscv-none-elf-objcopy)
#   CFG         uvm_out config dir (default MAX)
#   GOLDEN_HEX  DEBUG ONLY: golden image differing from the DUT image
#
# Binary prerequisite (build once per env change, ~3 min):
#   make -C <UVM_ROOT> build SPIKE_COSIM=1 TIMEOUT_CYCLES=20000 \
#        SPIKE_HOME=<spike prefix> CROSS_PREFIX=<xpack prefix>
# ============================================================
set -u
[ $# -ge 1 ] || { echo "usage: run_scr1_seed.sh <seed.elf|seed.hex> [logdir]" >&2; exit 3; }
SEED="$1"
LOGDIR="${2:-/tmp/scr1_seeds/$(basename "$SEED" | tr -c 'a-zA-Z0-9._-' '_')_$$}"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
UVM_ROOT="${UVM_ROOT:-$(cd "$HERE/../../uvm" 2>/dev/null && pwd)}"
CFG="${CFG:-MAX}"
if [ -n "${OBJCOPY:-}" ]; then :
elif [ -n "${CROSS_PREFIX:-}" ]; then OBJCOPY="${CROSS_PREFIX}objcopy"
else OBJCOPY="riscv-none-elf-objcopy"; fi
BIN="$UVM_ROOT/uvm_out/$CFG/Vscr1_tb_top"
mkdir -p "$LOGDIR" || exit 3
HEX="$LOGDIR/seed.hex"
case "$SEED" in
  *.hex) cp "$SEED" "$HEX" || exit 3 ;;
  *)     "$OBJCOPY" -O verilog "$SEED" "$HEX" || exit 3 ;;
esac
[ -x "$BIN" ] || { echo "ENV: no sim binary $BIN - see build prerequisite in $0 header" >&2; exit 3; }
timeout 60 "$BIN" +UVM_TESTNAME=scr1_csr_test +UVM_VERBOSITY=UVM_LOW \
    +SCR1_TEST_HEX="$HEX" +SPIKE_HEX="${GOLDEN_HEX:-$HEX}" +UVM_NO_RELNOTES \
    > "$LOGDIR/run.log" 2>&1
RC=$?
[ "$RC" -eq 124 ] && { echo "WATCHDOG: wall-time 60s"; exit 2; }
L="$LOGDIR/run.log"
grep -m1 "SCR1_RESULT:" "$L"
grep -q "SCR1_RESULT: PASS" "$L" && exit 0
grep -qE "\[scr1_driver\.TIMEOUT\]" "$L" && exit 2
# ---- difftest-style remap (brief §4; right=golden ref, wrong=DUT) ----
sed -nE 's/.*commit #[0-9]+ mismatch:.* rd_data\[dut=(0x[0-9a-f]+) ref=(0x[0-9a-f]+) x([0-9]+)\].*\| dut: pc=(0x[0-9a-f]+) instr=(0x[0-9a-f]+).*/[DIFF] different at pc=\4, insn=\5, reg=x\3, right=\2, wrong=\1/p' "$L" | head -3
sed -nE 's/.*commit #[0-9]+ mismatch:.* pc\[dut=(0x[0-9a-f]+) ref=(0x[0-9a-f]+)\].*\| dut: pc=(0x[0-9a-f]+) instr=(0x[0-9a-f]+).*/[DIFF] different at pc=\3, insn=\4, reg=pc, right=\2, wrong=\1/p' "$L" | head -3
sed -nE 's/.*commit #[0-9]+ mismatch:.* rd_wr\[dut=([01]) ref=([01])\].*\| dut: pc=(0x[0-9a-f]+) instr=(0x[0-9a-f]+).*/[DIFF] different at pc=\3, insn=\4, reg=rd_wr, right=\2, wrong=\1/p' "$L" | head -3
sed -nE 's/.*commit #[0-9]+ mismatch:.* rd\[dut=x([0-9]+) ref=x([0-9]+)\].*\| dut: pc=(0x[0-9a-f]+) instr=(0x[0-9a-f]+).*/[DIFF] different at pc=\3, insn=\4, reg=rd, right=x\2, wrong=x\1/p' "$L" | head -3
sed -nE 's/.*commit #[0-9]+ mismatch:.* mepc\[dut=(0x[0-9a-f]+) ref=(0x[0-9a-f]+)\].*\| dut: pc=(0x[0-9a-f]+).*/[DIFF] different at pc=\3, insn=0x0, reg=mepc, right=\2, wrong=\1/p' "$L" | head -3
sed -nE 's/.*commit #[0-9]+ mismatch:.* mcause\[dut=(0x[0-9a-f]+) ref=(0x[0-9a-f]+)\].*\| dut: pc=(0x[0-9a-f]+).*/[DIFF] different at pc=\3, insn=0x0, reg=mcause, right=\2, wrong=\1/p' "$L" | head -3
sed -nE 's/.*CSR write event mismatch: csr_w_req\[dut=([01]) ref=([01])\] csr_addr\[dut=(0x[0-9a-f]+) ref=(0x[0-9a-f]+)\].*\| dut: pc=(0x[0-9a-f]+).*/[DIFF] csr_wreq at pc=\5, right=\2, wrong=\1 (dut_addr=\3 ref_addr=\4)/p' "$L" | head -3
sed -nE 's/.*CSR write event mismatch: csr_addr\[dut=(0x[0-9a-f]+) ref=(0x[0-9a-f]+)\].*\| dut: pc=(0x[0-9a-f]+).*/[DIFF] csr \2 at pc=\3, right=\2, wrong=\1/p' "$L" | head -3
sed -nE 's/.*exit CSR (0x[0-9a-f]+) DUT (0x[0-9a-f]+) != ref (0x[0-9a-f]+).*/[DIFF] csr \1 at exit, right=\3, wrong=\2/p' "$L" | head -6
# ---- seed self-declared FAIL (a0 != 0 at exit PC) ----
grep -m1 -E "scr1_scoreboard\.MISMATCH\] run [0-9]+ FAIL: a0=" "$L" \
  | sed -nE 's/.*FAIL: (a0=0x[0-9a-f]+).*/SEED_SELF_FAIL \1/p'
grep -m3 -E "UVM_ERROR .*(MISMATCH|CSR_DIFF|CSR_EXIT_DIFF)" "$L"
grep -q "SCR1_RESULT:" "$L" && exit 1
exit 3
