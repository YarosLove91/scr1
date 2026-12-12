#!/usr/bin/env python3
"""Sail (riscv/sail-riscv) -> golden CSV for the UVM cosim engine (2A replay).

Offline ISS path #2: runs the DUT image through sail_riscv_sim and
converts its instruction trace into the 2A CSV v2 format (grammar in
tb/common/cosim_agent/scr1_cosim_csv.h):

    # scr1_csv_cosim v2 traps=0 exit_csr=1 src=sail_log2csv
    <pc_hex>,<instr_hex>,<wr 0|1>,<rd_dec>,<rd_data_hex>[,<csr_addr>,<csr_wdata>]
    # exit_csr <addr_hex> <val_hex>      (run-exit snapshot, phase B)

The per-commit CSR sideband carries the write whose address matches the
instruction's CSR field instr[31:20]; the exit snapshot tracks the last
execution-attributable write of each exit CSR (see the convert() comment
for the attribution rules - sail's deferred reset-init batch is excluded
so unwritten CSRs fall back to the SCR1 reset calibration in CsvCosim).

Image preparation: sail's ELF loader is STRICTER than Spike's (it
rejects the overlapping PT_LOAD segments of the sim/tests linker
script: the .bss MemSiz range overlaps the payload segment), so the
adapter does not use the vector ELF. Instead it rebuilds the EXACT
DUT image: the verilog hex (objcopy -O verilog, the same file the
UVM driver $readmemh's) is parsed into a flat binary and wrapped
into a minimal one-segment ELF32 (RWE PT_LOAD at 0x0, entry =
--start-pc). The golden model therefore starts from the byte-identical
memory state of the DUT.

Sail run configuration: --config tools/sail_scr1_rv32.json mirrors
the SCR1 UVM memory map (RAM 0x0:64K, TCM 0x480000:64K, TIMER
0x490000:4K, SIM 0xF0000000:4K; CLINT/interrupt-generator disabled,
Zicntr off - no time source without CLINT). Trace flags:
--trace-instr --trace-gpr --trace-csr --trace-exception;
--stop-at-pc <exit_pc> halts BEFORE the EXIT_PC spin instruction is
executed (Spike's CSV includes that first 0xF8 commit, so a sail CSV
is one record shorter - the extra DUT spin commit is skipped by the
engine's exit-spin filter).

Trace parsing rules (sail 0.17 format):
  - commit lines:  [N] [M]: 0x<PC> (0x<INSTR>) <disasm>
  - GPR writeback: x<R> <- 0x<VAL>       (attached to the commit above)
  - CSR writeback: CSR <name> (0x<NNN>) <- 0x<VAL>  (sideband/snapshot)
  - trap lines:    "trapping ..." / "handling exc#..." - the COMMIT of
    the trapping instruction IS traced by sail (unlike Spike, which
    only retires non-trapping instructions): the adapter DROPS that
    record (caps traps=0) so the UVM engine skips DUT trap commits
    without consuming goldens; the trap-time CSR writes that follow
    (mepc/mcause/mstatus) still feed the exit snapshot.
  - parsing stops after a commit of EXIT_PC (defensive: --stop-at-pc
    normally prevents it) .

Usage:
  sail_log2csv.py --hex prog.hex --out prog.csv [--sail /path/to/sail_riscv_sim]
                  [--config tools/sail_scr1_rv32.json] [--start-pc 0x200]
                  [--exit-pc 0xF8] [--keep-log trace.txt]
  sail_log2csv.py --elf prog.elf --out prog.csv ...   (pre-wrapped ELF)
"""
import argparse
import re
import struct
import subprocess
import sys

RE_COMMIT = re.compile(r"^\[\d+\]\s+\[[MSHU]\]:\s+0x([0-9a-fA-F]+)\s+\(0x([0-9a-fA-F]+)\)")
RE_GPR = re.compile(r"^x(\d+)\s+<-\s+0x([0-9a-fA-F]+)")
RE_CSR = re.compile(r"^CSR\s+(\w+)\s+\(0x([0-9a-fA-F]+)\)\s+<-\s+0x([0-9a-fA-F]+)")
RE_TRAP = re.compile(r"^(trapping |handling )")

# SCR1 constants - documented MIRROR of scr1_cfg_pkg (the single source;
# drift is caught loudly by the battery, never silent): EXIT_CSR_ADDRS =
# CSR_MSTATUS/CSR_MIE/CSR_MTVEC/CSR_MSCRATCH/CSR_MEPC/CSR_MCAUSE in the
# canonical run-exit (phase-B) include order of
# scr1_cosim_cfg.push_cpp_constants; MRET_OPCODE = OPCODE_MRET, whose
# mstatus update bypasses the CSR write bus (so the golden record carries
# NO CSR sideband for it - matches SpikeCosim's is_mret suppression and
# the DUT commit probe).
EXIT_CSR_ADDRS = [0x300, 0x304, 0x305, 0x340, 0x341, 0x342]
CSR_MSTATUS = 0x300
MRET_OPCODE = 0x30200073


RAM_BYTES = 0x10000  # SCR1 UVM RAM window mirrored by the config


def verilog_hex_to_bin(path):
    """$readmemh-exact parse of objcopy -O verilog output into a flat image."""
    img = bytearray(RAM_BYTES)
    addr = 0
    hi = 0
    with open(path) as f:
        for line in f:
            for tok in line.split():
                if tok.startswith("//"):
                    continue
                if tok.startswith("@"):
                    addr = int(tok[1:], 16)
                    continue
                if addr >= len(img):
                    img.extend(b"\x00" * (addr + 1 - len(img)))
                img[addr] = int(tok, 16) & 0xFF
                addr += 1
                hi = max(hi, addr)
    return bytes(img), hi


def wrap_elf32(data, start_pc):
    """Minimal ELF32 LE executable: one RWE PT_LOAD at 0x0 covering data."""
    ehdr = struct.pack("<4sBBBBB7xHHIIIIIHHHHHH",
                       b"\x7fELF", 1, 1, 1, 0, 0,
                       2, 243, 1, start_pc, 52, 0, 0, 52, 32, 1, 0, 0, 0)
    phdr = struct.pack("<IIIIIIII",
                       1, 52 + 32, 0, 0, len(data), len(data), 7, 0x1000)
    return ehdr + phdr + data


def convert(lines, out_path, exit_pc, max_commits=2_000_000):
    n_commits = n_trap_dropped = n_csr = 0
    stopped = False
    pending = None  # [pc, instr, wr, rd, val] of the current commit
    pending_csr = None  # (addr, val) of the FIRST CSR write of the commit
    exit_csr_last = {}  # addr -> last written value (run-exit snapshot)
    in_trap = False  # between a trap line and the next commit line

    def flush(f):
        nonlocal pending, pending_csr
        if pending is not None:
            pc, instr, wr, rd, val = pending
            # CSR sideband (phase A): presence+address are compared by the
            # engine; MRET's mstatus update bypasses the CSR write bus, so
            # its record carries NO sideband (matches SpikeCosim is_mret and
            # the DUT commit probe). The value is the RESULT (not compared).
            if pending_csr is not None and instr != MRET_OPCODE:
                caddr, cval = pending_csr
                f.write(f"{pc:08x},{instr:08x},{wr},{rd},{val:08x},"
                        f"{caddr:03x},{cval:08x}\n")
            else:
                f.write(f"{pc:08x},{instr:08x},{wr},{rd},{val:08x}\n")
            pending = None
            pending_csr = None

    with open(out_path, "w") as f:
        # CSV v2 capability header: sail drops the trapping instruction's
        # commit (no golden trap record) so traps=0 (DUT trap commits stay
        # skipped); the run-exit CSR snapshot below enables phase B.
        f.write("# scr1_csv_cosim v2 traps=0 exit_csr=1 src=sail_log2csv\n")
        f.write("# golden commits: pc,instr,wr,rd,rd_data[,csr_addr,csr_wdata] "
                "(sail_riscv_sim trace)\n")
        for line in lines:
            if RE_TRAP.match(line):
                # the trapping instruction does not retire on the DUT
                # side (trap record, skipped by the 2A engine) - drop it
                if pending is not None:
                    pending = None
                    pending_csr = None
                    n_trap_dropped += 1
                in_trap = True  # take_trap CSR writes follow before the next commit
                continue
            m = RE_COMMIT.match(line)
            if m:
                n_commits += 1
                if n_commits > max_commits:
                    print(f"ERROR: {max_commits} commits without reaching "
                          f"EXIT_PC {exit_pc:#x} - runaway program? aborting",
                          file=sys.stderr)
                    sys.exit(4)
                flush(f)
                in_trap = False
                pc = int(m.group(1), 16)
                pending = [pc, int(m.group(2), 16), 0, 0, 0]
                if pc == exit_pc:
                    flush(f)
                    stopped = True
                    break
                continue
            mg = RE_GPR.match(line)
            if mg and pending is not None:
                pending[2], pending[3], pending[4] = 1, int(mg.group(1)), int(mg.group(2), 16)
                continue
            mc = RE_CSR.match(line)
            if mc:
                caddr = int(mc.group(2), 16)
                cval = int(mc.group(3), 16)
                # Run-exit snapshot: track ONLY writes attributable to
                # program execution - (a) trap-time writes (in_trap: sail
                # logs mepc/mcause/mstatus there; the Spike text log never
                # prints them), (b) the pending instruction's own CSR
                # field instr[31:20], (c) MRET's mstatus update (funct12
                # 0x302 is not a CSR address). The deferred reset-init
                # batch sail flushes on the first CSR-write commit
                # (mstatus<-0x1800 = sail's UNCALIBRATED reset; SCR1
                # resets to 0x1880 with MPIE=1, inside the compare mask)
                # is deliberately NOT tracked: exit CSRs the program never
                # writes fall back to the SCR1 reset calibration in
                # CsvCosim::golden_get_csr - tracking the batch would
                # defeat that fallback and produce a spurious phase-B FAIL.
                if caddr in EXIT_CSR_ADDRS:
                    if in_trap:
                        exit_csr_last[caddr] = cval
                    elif pending is not None and (
                            caddr == ((pending[1] >> 20) & 0xFFF)
                            or (pending[1] == MRET_OPCODE
                                and caddr == CSR_MSTATUS)):
                        exit_csr_last[caddr] = cval
                # per-commit sideband (phase A): the write targeting THIS
                # instruction's CSR field (instr[31:20]). Sail flushes a
                # deferred reset-init batch (mstatus/mie/mip/...) and side
                # effects (mstatush) next to the real write, so "first CSR
                # line" would mis-attribute; matching the instruction's CSR
                # address selects the right one and naturally excludes MRET
                # (its funct12 0x302 is not a CSR address, so no match).
                if pending is not None and pending_csr is None:
                    if caddr == ((pending[1] >> 20) & 0xFFF):
                        pending_csr = (caddr, cval)
                        n_csr += 1
                continue
        flush(f)
        # --stop-at-pc halts BEFORE executing exit_pc: the sail stream
        # legitimately ends on the instruction that TARGETS exit_pc
        if not stopped and pending is None:
            stopped = True
        # phase-B run-exit CSR snapshot (canonical include-list order);
        # unwritten CSRs are omitted - CsvCosim falls back to the SCR1
        # reset calibration pushed from scr1_cfg_pkg.
        for caddr in EXIT_CSR_ADDRS:
            if caddr in exit_csr_last:
                f.write(f"# exit_csr {caddr:03x} {exit_csr_last[caddr]:08x}\n")
    return n_commits, n_trap_dropped, n_csr, stopped



def main():
    ap = argparse.ArgumentParser()
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--hex", help="verilog hex of the vector (the exact DUT image)")
    src.add_argument("--elf", help="pre-wrapped ELF32 image")
    ap.add_argument("--out", required=True, help="output CSV path")
    ap.add_argument("--sail", default="sail_riscv_sim",
                    help="sail_riscv_sim binary (default: PATH)")
    ap.add_argument("--config", required=True,
                    help="sail config JSON (tools/sail_scr1_rv32.json)")
    ap.add_argument("--start-pc", default="0x200", help="entry PC (RST_VECTOR)")
    ap.add_argument("--exit-pc", default="0xF8", help="termination marker PC")
    ap.add_argument("--inst-limit", type=int, default=2_000_000)
    ap.add_argument("--keep-log", default=None, help="also save the raw sail trace here")
    args = ap.parse_args()

    start_pc = int(args.start_pc, 0)
    exit_pc = int(args.exit_pc, 0)

    if args.hex:
        img, hi = verilog_hex_to_bin(args.hex)
        elf_bytes = wrap_elf32(img, start_pc)
        elf_path = args.out + ".sail_image.elf"
        with open(elf_path, "wb") as f:
            f.write(elf_bytes)
        print(f"IMAGE: {args.hex} -> {elf_path} ({hi} bytes used of {len(img)})")
    else:
        elf_path = args.elf

    trace_path = args.keep_log or (args.out + ".sail_trace.log")
    cmd = [args.sail,
           "--config", args.config,
           "--trace-instr", "--trace-gpr", "--trace-csr", "--trace-exception",
           "--trace-output", trace_path,
           "--stop-at-pc", hex(exit_pc),
           "--inst-limit", str(args.inst_limit),
           elf_path]
    print("RUN:", " ".join(cmd), flush=True)
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        print(p.stdout, file=sys.stderr)
        print(p.stderr, file=sys.stderr)
        sys.exit(p.returncode)

    with open(trace_path, errors="ignore") as f:
        n, n_trap, n_csr, stopped = convert(f, args.out, exit_pc)

    print(f"commits={n} trap_commits_dropped={n_trap} csr_sideband={n_csr} "
          f"reached_{exit_pc:#x}={stopped}")
    print(f"CSV: {args.out}")
    if not stopped:
        print(f"WARN: exit PC {exit_pc:#x} not reached - golden stream may be incomplete",
              file=sys.stderr)
        sys.exit(3)


if __name__ == "__main__":
    main()
