#!/usr/bin/env python3
"""Spike commit log -> golden CSV for the UVM diff scoreboard (pattern 2A).

Usage:
  spike_log2csv.py --elf prog.elf --out prog.csv [--spike /path/to/spike]
  spike_log2csv.py --log existing_commits.log --out prog.csv

CSV v2 record per committed instruction (phase-A sideband optional):
  <pc_hex>,<instr_hex>,<wr 0|1>,<rd_dec>,<rd_data_hex>[,<csr_addr>,<csr_wdata>]
A leading '#' line is a comment; the first one is the capability header
"# scr1_csv_cosim v2 traps=0 exit_csr=0 src=spike_log2csv". This TEXT-log
path enables the per-commit CSR sideband (phase A) only: the Spike commit
log neither prints the trap-time mepc/mcause/mstatus writes nor a final CSR
dump, so it carries no trap records and no run-exit snapshot (phase B). For
FULL 2B parity use the in-process generator tools/spike_golden_dump.cc
(which the Makefile REF=1 flow invokes); this script remains the lightweight
converter for the cov_isa flow (riscv-dv consumes its --keep-log, not CSV).

Parsing rules (Spike --log-commits format):
  - commit lines:  core N: <priv> 0x<PC> (0x<INSTR>) [disasm] [x<R> 0x<VAL>]
                                                           [c<NNN>_<name> 0x<VAL>]
  - plain disasm lines (no priv field) are skipped;
  - GPR writeback  x<R> 0x<VAL>  -> wr=1, rd=R, val;
  - the CSR writeback whose decimal index == instr[31:20] becomes the
    sideband <csr_addr>,<csr_wdata> (side effects like mstatush and the
    MRET mstatus update are thus excluded - the DUT flags neither);
  - exception/trap lines are counted and skipped (trap alignment is not
    part of this text-log path; the UVM engine skips DUT trap commits too);
  - parsing stops after the commit of EXIT_PC=0xF8 (SCR1 tb convention).

Spike flags replicate docker/scr1-spike/compare_state.py (proven on SCR1
vectors): --no-dm --disable-dtb --pc=0x200 --isa=rv32imc_zicsr_zifencei
-m0x0:0x10000,0x480000:0x10000,0x490000:0x1000,0xf0000000:0x1000 -l
--log-commits.
"""
import argparse
import re
import subprocess
import sys

EXIT_PC = 0xF8

RE_COMMIT = re.compile(r"core\s+\d+:\s+(\d+)\s+0x([0-9a-f]+)\s+\(0x([0-9a-f]+)\)(.*)")
RE_GPR = re.compile(r"\bx\s*(\d+)\s+0x([0-9a-f]+)")
RE_CSR = re.compile(r"\bc(\d+)_(\w+)\s+0x([0-9a-f]+)")
RE_EXC = re.compile(r"core\s+\d+:\s+exception\s+(\S+)")

SPIKE_FLAGS = [
    "--disable-dtb", "--pc=0x200",
    "--isa=rv32imc_zicsr_zifencei",
    "-m0x0:0x10000,0x480000:0x10000,0x490000:0x1000,0xf0000000:0x1000",
    "-l", "--log-commits",
]


def spike_supports(spike, opt):
    """Newer Spike masters reserve [0x0,0x1000) for the debug module and
    need --no-dm; older ones do not know the option. Detect via --help."""
    try:
        h = subprocess.run([spike, "--help"], capture_output=True, text=True)
        return opt in (h.stdout + h.stderr)
    except OSError:
        return False


def convert(lines, out_path, max_commits=2_000_000):
    n_commits = n_exc = n_csr = 0
    stopped = False
    with open(out_path, "w") as f:
        # CSV v2, phase-A only: the text commit log carries explicit CSR
        # writebacks (sideband below) but NOT the trap-time mepc/mcause/
        # mstatus writes nor a final CSR dump, so this path enables no
        # trap records and no phase-B exit snapshot (traps=0 exit_csr=0).
        # For FULL 2B parity (traps + run-exit CSR cross-check) use the
        # in-process generator tools/spike_golden_dump.cc (Makefile REF=1).
        f.write("# scr1_csv_cosim v2 traps=0 exit_csr=0 src=spike_log2csv\n")
        f.write("# golden commits: pc,instr,wr,rd,rd_data[,csr_addr,csr_wdata] "
                "(Spike --log-commits)\n")
        for line in lines:
            m = RE_COMMIT.match(line)
            if not m:
                if RE_EXC.match(line):
                    n_exc += 1
                continue
            n_commits += 1
            if n_commits > max_commits:
                print(f"ERROR: {max_commits} commits without reaching "
                      f"EXIT_PC 0xF8 - runaway program? aborting", file=sys.stderr)
                sys.exit(4)
            pc = int(m.group(2), 16)
            instr = int(m.group(3), 16)
            rest = m.group(4)
            wr, rd, val = 0, 0, 0
            mg = RE_GPR.search(rest)
            if mg:
                wr, rd, val = 1, int(mg.group(1)), int(mg.group(2), 16)
            # CSR sideband (phase A): the writeback targeting THIS
            # instruction's CSR field (instr[31:20]). Spike may log side
            # effects (e.g. mstatush next to mstatus) on the same line;
            # matching the instruction's CSR address selects the right one
            # and excludes MRET (funct12 0x302 is not a CSR address).
            instr_csr = (instr >> 20) & 0xFFF
            sideband = ""
            for mc in RE_CSR.finditer(rest):
                if int(mc.group(1)) == instr_csr:
                    sideband = f",{instr_csr:03x},{int(mc.group(3), 16):08x}"
                    n_csr += 1
                    break
            f.write(f"{pc:08x},{instr:08x},{wr},{rd},{val:08x}{sideband}\n")
            if pc == EXIT_PC:
                stopped = True
                break
    return n_commits, n_exc, n_csr, stopped


def main():
    ap = argparse.ArgumentParser()
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--elf", help="program ELF to run under Spike")
    src.add_argument("--log", help="pre-recorded Spike commit log")
    ap.add_argument("--out", required=True, help="output CSV path")
    ap.add_argument("--spike", default="spike", help="Spike binary (default: spike)")
    ap.add_argument("--keep-log", default=None, help="also save the raw Spike log here")
    args = ap.parse_args()

    if args.log:
        with open(args.log, errors="ignore") as f:
            n, ne, nc, stopped = convert(f, args.out)
    else:
        flags = (["--no-dm"] if spike_supports(args.spike, "--no-dm") else []) + SPIKE_FLAGS
        cmd = [args.spike] + flags + [args.elf]
        print("RUN:", " ".join(cmd), flush=True)
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True)
        kf = open(args.keep_log, "w") if args.keep_log else None
        try:
            n, ne, nc, stopped = convert(p.stdout, args.out) if kf is None else \
                convert(tee(p.stdout, kf), args.out)
        finally:
            p.kill()
            p.wait()
            if kf:
                kf.close()

    print(f"commits={n} exceptions_skipped={ne} csr_sideband={nc} reached_0xF8={stopped}")
    print(f"CSV: {args.out}")
    if not stopped:
        print("WARN: exit PC 0xF8 not reached - golden stream may be incomplete",
              file=sys.stderr)
        sys.exit(3)


def tee(it, f):
    for x in it:
        f.write(x)
        yield x


if __name__ == "__main__":
    main()
