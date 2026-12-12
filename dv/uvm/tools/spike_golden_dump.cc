// ============================================================
// File    : spike_golden_dump.cc
// Author  : M.YarosLove <yoruk91@gmail.com>
// Project : UVM verification environment for the SCR1 core
//           (Verilator-optimized, for the DiveFuzz and DRVFuzz fuzzers)
// ------------------------------------------------------------
// Offline golden-CSV generator for the CSV replay backend (CSV format
// v2, see tb/common/cosim_agent/scr1_cosim_csv.h). Reuses the in-process
// Spike backend (SpikeCosim, the SAME model the Spike lockstep runs) to
// produce a golden stream that replays bit-identically to the in-process
// backend:
// - retire records with GPR writeback and CSR-write sideband
// - golden trap records (trap alignment)
// - run-exit CSR snapshot, read from the live model so trap-time writes
//   (mepc/mcause/mstatus) that the Spike TEXT commit log omits are
//   captured exactly
// Consumes the verilog hex (the precise DUT image), not an ELF, so it
// needs no separate linker/patch step.
// SCR1-specific defaults are a documented MIRROR of scr1_cfg_pkg (the
// single source at run time; the battery catches drift loudly, never
// silently): start_pc=RST_VECTOR, exit_pc=EXIT_PC,
// mtvec_reset=MTVEC_RST_VAL, mstatus_reset=MSTATUS_RST_VAL,
// csr_mepc/csr_mcause=CSR_MEPC/CSR_MCAUSE, mret_opcode=OPCODE_MRET,
// exit-csr list = CSR_MSTATUS/CSR_MIE/CSR_MTVEC/CSR_MSCRATCH/CSR_MEPC/
// CSR_MCAUSE (push_cpp_constants order). Every one is overridable on the
// command line for reuse on other maps.
//
// Usage:
//   spike_golden_dump --hex prog.hex --out prog.csv
//       [--exit-pc 0xF8] [--start-pc 0x200] [--isa rv32imc_zicsr_zifencei]
//       [--mtvec-reset 0x1C0] [--mstatus-reset 0x1880]
//       [--csr-mepc 0x341] [--csr-mcause 0x342] [--mret-opcode 0x30200073]
//       [--exit-csrs 300,304,305,340,341,342] [--max-steps 2000000]
// ============================================================

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "scr1_cosim.h"
#include "scr1_cosim_spike.h"

namespace {

// SCR1 defaults (mirror scr1_cfg_pkg; overridable via CLI)
uint32_t hexval(const char *s, uint32_t dflt) {
  if (s == nullptr || *s == '\0') return dflt;
  return static_cast<uint32_t>(std::strtoul(s, nullptr, 0));
}

const char *argval(int argc, char **argv, const char *key, const char *dflt) {
  for (int i = 1; i + 1 < argc; ++i) {
    if (std::strcmp(argv[i], key) == 0) return argv[i + 1];
  }
  return dflt;
}

std::vector<uint32_t> parse_addrs(const char *s) {
  std::vector<uint32_t> v;
  if (s == nullptr) return v;
  const char *p = s;
  while (*p) {
    char *end = nullptr;
    const unsigned long a = std::strtoul(p, &end, 16);
    if (end == p) break;
    v.push_back(static_cast<uint32_t>(a));
    p = end;
    while (*p == ',' || *p == ' ') p++;
  }
  return v;
}

}  // namespace

int main(int argc, char **argv) {
  using namespace scr1_cosim;

  const char *hex = argval(argc, argv, "--hex", nullptr);
  const char *out = argval(argc, argv, "--out", nullptr);
  if (hex == nullptr || out == nullptr) {
    std::fprintf(stderr, "spike_golden_dump: --hex and --out are required\n");
    return 2;
  }

  Scr1CosimParams p;
  p.hex_path      = hex;
  p.isa           = argval(argc, argv, "--isa", "rv32imc_zicsr_zifencei");
  p.start_pc      = hexval(argval(argc, argv, "--start-pc", nullptr), 0x200);
  p.exit_pc       = hexval(argval(argc, argv, "--exit-pc", nullptr), 0xF8);
  p.mtvec_reset   = hexval(argval(argc, argv, "--mtvec-reset", nullptr), 0x1C0);
  p.mstatus_reset = hexval(argval(argc, argv, "--mstatus-reset", nullptr), 0x1880);
  p.csr_mepc      = hexval(argval(argc, argv, "--csr-mepc", nullptr), 0x341);
  p.csr_mcause    = hexval(argval(argc, argv, "--csr-mcause", nullptr), 0x342);
  p.mret_opcode   = hexval(argval(argc, argv, "--mret-opcode", nullptr), 0x30200073);
  p.mcause_irq_bit = 0x80000000u;
  const unsigned long max_steps =
      std::strtoul(argval(argc, argv, "--max-steps", "2000000"), nullptr, 0);

  std::vector<uint32_t> exit_addrs =
      parse_addrs(argval(argc, argv, "--exit-csrs", nullptr));
  if (exit_addrs.empty()) {
    // canonical SCR1 exit include list: mstatus, mie, mtvec, mscratch,
    // mepc, mcause (scr1_cosim_cfg.push_cpp_constants order)
    const uint32_t kDefault[6] = {0x300, 0x304, 0x305, 0x340, 0x341, 0x342};
    exit_addrs.assign(kDefault, kDefault + 6);
  }
  for (size_t i = 0; i < exit_addrs.size() && i < kExitCsrNum; ++i) {
    p.exit_csr_addr[i] = exit_addrs[i];
    p.exit_csr_mask[i] = 0xffffffffu;  // masks are unused by the dumper
  }

  SpikeCosim spike(p);
  if (!spike.ok()) {
    std::fprintf(stderr, "spike_golden_dump: cannot load hex '%s'\n", hex);
    return 1;
  }

  std::ofstream f(out);
  if (!f) {
    std::fprintf(stderr, "spike_golden_dump: cannot open out '%s'\n", out);
    return 1;
  }
  f << "# scr1_csv_cosim v2 traps=1 exit_csr=1 src=spike_golden_dump\n";
  f << "# golden commits: pc,instr,wr,rd,rd_data[,csr_addr,csr_wdata] | "
       "T,pc,mcause (in-process Spike, SpikeCosim golden_next)\n";

  unsigned long n_records = 0, n_traps = 0, n_csr = 0;
  bool stopped = false;
  GoldenCommit g;
  while (n_records < max_steps) {
    if (!spike.dump_step(g)) break;  // model exhausted (should not happen)
    if (g.trap) {
      char buf[64];
      std::snprintf(buf, sizeof(buf), "T,%08x,%08x", g.pc, g.mcause);
      f << buf << "\n";
      n_traps++;
    } else {
      char buf[128];
      if (g.csr_w_req) {
        std::snprintf(buf, sizeof(buf), "%08x,%08x,%d,%u,%08x,%03x,%08x",
                      g.pc, g.instr, g.rd_wr ? 1 : 0, g.rd_addr, g.rd_data,
                      g.csr_addr, g.csr_w_data);
        n_csr++;
      } else {
        std::snprintf(buf, sizeof(buf), "%08x,%08x,%d,%u,%08x",
                      g.pc, g.instr, g.rd_wr ? 1 : 0, g.rd_addr, g.rd_data);
      }
      f << buf << "\n";
    }
    n_records++;
    if (!g.trap && g.pc == p.exit_pc) {
      stopped = true;
      break;
    }
  }

  // run-exit snapshot: read the live model CSR state (captures the
  // trap-time mepc/mcause/mstatus the text commit log never prints)
  for (size_t i = 0; i < exit_addrs.size() && i < kExitCsrNum; ++i) {
    uint32_t val = 0;
    if (spike.dump_get_csr(exit_addrs[i], val)) {
      char buf[64];
      std::snprintf(buf, sizeof(buf), "# exit_csr %03x %08x", exit_addrs[i], val);
      f << buf << "\n";
    }
  }
  f.flush();
  if (!f.good()) {
    // silent truncation would be consumed by the build as a valid golden
    // (REF_CSV up-to-date) and only fail much later at replay - fail loud
    f.close();
    std::remove(out);
    std::fprintf(stderr,
                 "spike_golden_dump: write error on '%s' - output removed\n",
                 out);
    return 4;
  }

  std::printf("records=%lu traps=%lu csr_sideband=%lu reached_exit_pc=%d\n",
              n_records, n_traps, n_csr, stopped ? 1 : 0);
  std::printf("CSV: %s\n", out);
  if (!stopped) {
    std::fprintf(stderr,
                 "spike_golden_dump: exit PC 0x%x not reached within %lu steps "
                 "- golden stream may be incomplete\n",
                 p.exit_pc, max_steps);
    return 3;
  }
  return 0;
}
