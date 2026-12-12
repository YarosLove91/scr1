// ============================================================
// File    : scr1_cosim_spike.cc
// Author  : M.YarosLove <yoruk91@gmail.com>
// Project : UVM verification environment for the SCR1 core
//           (Verilator-optimized, for the DiveFuzz and DRVFuzz fuzzers)
// ------------------------------------------------------------
// Spike in-process backend. Golden record mapping:
// - trap-entry steps (mcause AND mepc written by take_trap) -> golden
//   TRAP record, pc = mepc
// - non-trap non-MRET steps -> CSR-write sideband carries the write
//   RESULT (engine compares presence + address only; DUT csr_w_data
//   is the bus OPERAND, so values are checked at run exit instead)
// enable_log_commits() prints every commit to the processor log, so
// the printer is parked on /dev/null (nullptr log_file segfaults);
// the record maps consumed here are filled regardless.
// ============================================================

#include "scr1_cosim_spike.h"

#include <cerrno>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>

namespace scr1_cosim {

// ---- simif over flat byte regions --------------------------------

char *SpikeSimif::addr_to_mem(reg_t paddr) {
  for (auto &r : regions) {
    if (r->contains(paddr)) {
      return reinterpret_cast<char *>(r->mem.data() + (paddr - r->base));
    }
  }
  return nullptr;
}

bool SpikeSimif::mmio_load(reg_t paddr, size_t len, uint8_t *bytes) {
  char *p = addr_to_mem(paddr);
  if (!p) return false;
  std::memcpy(bytes, p, len);
  return true;
}

bool SpikeSimif::mmio_store(reg_t paddr, size_t len, const uint8_t *bytes) {
  char *p = addr_to_mem(paddr);
  if (!p) return false;
  std::memcpy(p, bytes, len);
  return true;
}

// ---- backend ------------------------------------------------------

SpikeCosim::SpikeCosim(const Scr1CosimParams &params)
    : Scr1CosimBase(params), sim_(new SpikeSimif()) {
  sim_->regions.emplace_back(new SpikeRegion(0x00000000ull, 0x10000));
  sim_->regions.emplace_back(new SpikeRegion(0x00480000ull, 0x10000));
  sim_->regions.emplace_back(new SpikeRegion(0x00490000ull, 0x1000));
  sim_->regions.emplace_back(new SpikeRegion(0xF0000000ull, 0x1000));

  if (!load_verilog_hex(params.hex_path)) {
    std::fprintf(stderr, "spike_cosim: cannot load hex '%s'\n",
                 params.hex_path.c_str());
    set_last_error("cannot load hex '" + params.hex_path + "'");
    return;
  }

  commit_log_sink_ = std::fopen("/dev/null", "w");

  proc_.reset(new processor_t(params.isa.c_str(), "M", &sim_->cfg, sim_.get(),
                              0, /*halt_on_reset=*/false,
                              /*log_file=*/commit_log_sink_, std::cerr));
  sim_->harts[0] = proc_.get();
  proc_->enable_log_commits();
  proc_->reset();
  proc_->get_state()->pc = params.start_pc;
  // mtvec/mstatus reset values are IMPLEMENTATION-DEFINED: SCR1 boots
  // with MTVEC_RST_VAL and mstatus.MPIE=1, plain Spike resets them to
  // 0/0x1800 - SV pushes the SCR1 calibration (scr1_cfg_pkg
  // MTVEC_RST_VAL/MSTATUS_RST_VAL) so programs that never write these
  // CSRs still compare equal at the run exit.
  if (params.mtvec_reset != 0) {
    proc_->put_csr(CSR_MTVEC, params.mtvec_reset);
  }
  if (params.mstatus_reset != 0) {
    proc_->put_csr(CSR_MSTATUS, params.mstatus_reset);
  }
  ok_ = true;
}

std::string SpikeCosim::model_name() const {
  return Scr1CosimBase::fmt("ref_spike_dpi(%s, steps=%u)",
                            p_.hex_path.c_str(), steps_done_);
}

// verilog hex (objcopy -O verilog, byte tokens + @addr markers),
// parsed exactly like $readmemh into the byte regions
bool SpikeCosim::load_verilog_hex(const std::string &path) {
  std::ifstream f(path);
  if (!f) return false;
  std::string line;
  uint64_t addr = 0;
  while (std::getline(f, line)) {
    std::istringstream is(line);
    std::string tok;
    while (is >> tok) {
      if (tok[0] == '@' || tok[0] == '/') {
        if (tok[0] == '@') addr = std::strtoull(tok.c_str() + 1, nullptr, 16);
        continue;
      }
      char *p = sim_->addr_to_mem(addr);
      if (p) *p = static_cast<uint8_t>(std::strtoul(tok.c_str(), nullptr, 16));
      addr++;
    }
  }
  return true;
}

uint32_t SpikeCosim::fetch_instr(uint64_t pc) const {
  uint8_t b0 = 0, b1 = 0, b2 = 0, b3 = 0;
  char *p = sim_->addr_to_mem(pc);
  if (p) b0 = p[0], b1 = p[1];
  char *p2 = sim_->addr_to_mem(pc + 2);
  if (p2) b2 = p2[0], b3 = p2[1];
  uint16_t lo = static_cast<uint16_t>(b0) | (static_cast<uint16_t>(b1) << 8);
  if ((lo & 0x3) != 0x3) return lo;  // RVC
  uint16_t hi = static_cast<uint16_t>(b2) | (static_cast<uint16_t>(b3) << 8);
  return static_cast<uint32_t>(lo) | (static_cast<uint32_t>(hi) << 16);
}

// One golden commit per call (engine pull, lockstep). Trap detection
// and CSR-sideband conventions: see the file header. Multiple CSR
// writes in one non-trap step must not occur (one instruction - one
// CSR write); they are warned about and the first logged one is used.
bool SpikeCosim::golden_next(GoldenCommit &g) {
  if (!proc_) return false;
  state_t *st = proc_->get_state();

  const uint64_t step_pc = st->pc & 0xffffffffull;
  const uint32_t instr_word = fetch_instr(step_pc);

  st->log_reg_write.clear();
  st->log_mem_read.clear();
  st->log_mem_write.clear();

  proc_->step(1);

  int gpr_wr = 0;
  unsigned gpr_idx = 0;
  uint64_t gpr_val = 0;
  int have_mcause = 0, have_mepc = 0;
  uint64_t mcause_val = 0, mepc_val = 0;
  int csr_wr_cnt = 0;
  unsigned csr_wr_addr = 0;
  uint64_t csr_wr_val = 0;
  for (const auto &e : st->log_reg_write) {
    const unsigned type = static_cast<unsigned>(e.first & 0xf);
    const unsigned idx = static_cast<unsigned>(e.first >> 4);
    if (type == 0) {
      if (idx != 0) {  // GPR, x0 writes are not logged by us
        gpr_wr = 1;
        gpr_idx = idx;
        gpr_val = e.second.v[0];
      }
    } else if (type == 4) {
      if (idx == p_.csr_mcause) {
        have_mcause = 1;
        mcause_val = e.second.v[0];
      } else if (idx == p_.csr_mepc) {
        have_mepc = 1;
        mepc_val = e.second.v[0];
      }
      if (csr_wr_cnt == 0) {
        csr_wr_addr = idx;
        csr_wr_val = e.second.v[0];
      }
      csr_wr_cnt++;
    }
  }

  const bool is_trap = (have_mcause && have_mepc);
  const bool is_mret = (instr_word == p_.mret_opcode);  // mret (never RVC)

  // mcause WARL legalizer: SCR1 implements mcause as {Interrupt, EC[3:0]}
  // (MCAUSE_MASK, pushed from scr1_cfg_pkg via the exit-list masks) while
  // Spike stores a wider EC field. Both are spec-legal (WARL), but a later
  // mcause READ would return divergent rd_data (DUT truncated, Spike wide)
  // - a false-positive mismatch class hit by DiveFuzz A-6 seeds.
  // Legalizing the stored Spike value right after any write makes
  // subsequent golden reads match SCR1's WARL choice. Documented legalizer,
  // NOT a check suppression: the rd_data comparison stays fully active
  // (house rule "legal WARL deltas go into masks/legalizers").
  if (have_mcause) {
    uint32_t mcause_mask = 0;
    for (int i = 0; i < kExitCsrNum; ++i) {
      if (p_.exit_csr_addr[i] == p_.csr_mcause) {
        mcause_mask = p_.exit_csr_mask[i];
        break;
      }
    }
    if (mcause_mask != 0 &&
        (mcause_val & ~static_cast<uint64_t>(mcause_mask)) != 0) {
      proc_->put_csr(static_cast<int>(p_.csr_mcause),
                     static_cast<reg_t>(mcause_val & mcause_mask));
    }
  }

  if (is_trap) {
    // golden trap record: pc = mepc (faulting instruction address)
    g.trap       = true;
    g.mcause     = static_cast<uint32_t>(mcause_val & 0xffffffffull);
    g.pc         = static_cast<uint32_t>(mepc_val & 0xffffffffull);
    g.instr      = instr_word;
  } else {
    g.trap       = false;
    g.pc         = static_cast<uint32_t>(step_pc);
    g.instr      = instr_word;
    g.rd_wr      = (gpr_wr != 0);
    g.rd_addr    = gpr_idx;
    g.rd_data    = static_cast<uint32_t>(gpr_val & 0xffffffffull);
    g.csr_w_req  = (!is_mret && csr_wr_cnt > 0);
    g.csr_addr   = csr_wr_addr;
    g.csr_w_data = static_cast<uint32_t>(csr_wr_val & 0xffffffffull);
  }
  if (!is_trap && !is_mret && csr_wr_cnt > 1) {
    std::fprintf(stderr,
                 "spike_cosim: warning: %d CSR writes logged in one non-trap "
                 "step at pc=0x%08x - only the first (0x%03x) is emitted\n",
                 csr_wr_cnt, static_cast<unsigned>(step_pc), csr_wr_addr);
  }
  steps_done_++;
  return true;
}

bool SpikeCosim::golden_get_csr(uint32_t addr, uint32_t &val) {
  if (!proc_) return false;
  try {
    val = static_cast<uint32_t>(proc_->get_csr(addr) & 0xffffffffull);
    return true;
  } catch (...) {
    return false;
  }
}

namespace {

// self-registration: the common DPI layer resolves the Spike backend
// through this hook (absent in non-SPIKE_COSIM builds)
Scr1Cosim *spike_factory(const Scr1CosimParams &params) {
  std::unique_ptr<SpikeCosim> cosim(new SpikeCosim(params));
  if (!cosim->ok()) return nullptr;
  return cosim.release();
}

struct SpikeFactoryRegistrar {
  SpikeFactoryRegistrar() { register_spike_factory(&spike_factory); }
};

SpikeFactoryRegistrar g_spike_registrar;

}  // namespace

}  // namespace scr1_cosim
