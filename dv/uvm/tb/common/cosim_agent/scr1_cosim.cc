// ============================================================
// File    : scr1_cosim.cc
// Author  : M.YarosLove <yoruk91@gmail.com>
// Project : UVM verification environment for the SCR1 core
//           (Verilator-optimized, for the DiveFuzz and DRVFuzz fuzzers)
// ------------------------------------------------------------
// Comparison engine (shared by both backends). Direct port of the SV
// lockstep (per-commit phase A + run-exit phase B).
// - field-by-field first-mismatch localization
// - skip filters for timing/device-dependent sources
// - error-string formats byte-identical to the legacy SV messages (SV
//   appends " | dut: <convert2string>" to the partial kinds)
// Counter/error semantics documented at the code.
// ============================================================

#include "scr1_cosim.h"

#include <cstdarg>
#include <cstdio>

namespace scr1_cosim {

namespace {

Scr1CosimParams g_params;
Scr1CosimFactory g_spike_factory = nullptr;
std::string g_last_error;
const std::vector<std::string> kNoWarnings;

}  // namespace

Scr1CosimParams &params() { return g_params; }
const std::string &last_error() { return g_last_error; }
void set_last_error(const std::string &msg) { g_last_error = msg; }

void register_spike_factory(Scr1CosimFactory factory) {
  g_spike_factory = factory;
}

Scr1Cosim *create_spike_cosim(const Scr1CosimParams &params) {
  if (g_spike_factory == nullptr) return nullptr;
  return g_spike_factory(params);
}

const std::vector<std::string> &Scr1Cosim::parse_warnings() const {
  return kNoWarnings;
}

// ---- engine ------------------------------------------------------

Scr1CosimBase::Scr1CosimBase(const Scr1CosimParams &params) : p_(params) {}

std::string Scr1CosimBase::fmt(const char *format, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, format);
  std::vsnprintf(buf, sizeof(buf), format, ap);
  va_end(ap);
  return std::string(buf);
}

void Scr1CosimBase::push_error(int kind, const std::string &text) {
  errors_.push_back(text);
  error_kinds_.push_back(kind);
}

// counter CSR read filter: SYSTEM opcode + one of the timing-by-nature
// counter addresses pushed from scr1_cfg_pkg
bool Scr1CosimBase::is_counter_csr_read(uint32_t instr) const {
  const uint32_t opcode = instr & 0x7fu;
  const uint32_t csr = (instr >> 20) & 0xfffu;
  if (opcode != p_.opcode_system) return false;
  for (int i = 0; i < kCounterCsrNum; ++i) {
    if (p_.counter_csrs[i] == csr) return true;
  }
  return false;
}

// page-granular MMIO match via the SV-pushed region mask
bool Scr1CosimBase::is_mmio_addr(uint32_t addr) const {
  const uint32_t region = addr & p_.mmio_region_mask;
  return region == (p_.mmio_sim_base & p_.mmio_region_mask) ||
         region == (p_.mmio_timer_base & p_.mmio_region_mask);
}

bool Scr1CosimBase::is_mmio_load(const DutCommit &d) const {
  const uint32_t opcode = d.instr & 0x7fu;
  return opcode == p_.opcode_load && d.mem_valid && is_mmio_addr(d.mem_addr);
}

uint32_t Scr1CosimBase::get_counter(CounterId id) const {
  switch (id) {
    case kCntDiffChecked:       return diff_checked_;
    case kCntDiffMatched:       return diff_matched_;
    case kCntDiffMismatches:    return diff_mismatches_;
    case kCntDiffSkipped:       return diff_skipped_;
    case kCntDiffTraps:         return diff_traps_;
    case kCntRefLeft:           return golden_remaining();
    case kCntCsrDiffChecked:    return csr_diff_checked_;
    case kCntCsrDiffMismatches: return csr_diff_mismatches_;
    case kCntInsn:              return diff_matched_;
    default:                    return 0;
  }
}

bool Scr1CosimBase::step(const DutCommit &d, uint32_t &events) {
  events = 0;

  // DUT-only traps: IRQ devices (timer/IPIC/soft) are not modeled by
  // the refs; the CSV replay backend produces no trap records at all
  const bool irq_trap = (d.mcause & p_.mcause_irq_bit) != 0;
  if (d.trap && (irq_trap || !supports_traps())) {
    diff_skipped_++;
    events |= irq_trap ? kEvSkipTrapIrq : kEvSkipTrapNoSup;
    return true;
  }

  GoldenCommit r;
  if (!golden_next(r)) {
    // golden stream ends at the first EXIT_PC commit; post-exit spin
    // (j .) commits until the driver retires the run are benign
    if (d.pc == p_.exit_pc) {
      diff_skipped_++;
      events |= kEvSkipExitSpin;
      return true;
    }
    diff_mismatches_++;
    events |= kEvRefEmpty;
    return false;
  }

  std::string bad;
  if (d.trap) {
    // trap alignment: compare mepc+mcause only; the DUT instr is the
    // FFFFFFFF marker (golden carries the faulting opcode)
    diff_traps_++;
    if (!r.trap) {
      bad += fmt(" trap[dut=EXC(mcause=0x%08x) ref=NORMAL - golden did not trap]",
                 d.mcause);
      if (d.pc != r.pc) {
        bad += fmt(" pc[dut=0x%08x ref=0x%08x]", d.pc, r.pc);
      }
    } else {
      if (d.pc != r.pc) {
        bad += fmt(" mepc[dut=0x%08x ref=0x%08x]", d.pc, r.pc);
      }
      if (d.mcause != r.mcause) {
        bad += fmt(" mcause[dut=0x%08x ref=0x%08x]", d.mcause, r.mcause);
      }
    }
  } else {
    if (r.trap) {
      bad += fmt(" trap[dut=NORMAL ref=EXC(mcause=0x%08x) - DUT missed the trap]",
                 r.mcause);
    }
    if (d.pc != r.pc) {
      bad += fmt(" pc[dut=0x%08x ref=0x%08x]", d.pc, r.pc);
    }
    if (d.instr != r.instr) {
      bad += fmt(" instr[dut=0x%08x ref=0x%08x]", d.instr, r.instr);
    }
    if (d.rd_wr != r.rd_wr) {
      bad += fmt(" rd_wr[dut=%u ref=%u]", d.rd_wr ? 1u : 0u, r.rd_wr ? 1u : 0u);
    } else if (d.rd_wr) {
      if (d.rd_addr != r.rd_addr) {
        bad += fmt(" rd[dut=x%u ref=x%u]", d.rd_addr, r.rd_addr);
      }
      // value filters (timing/device dependent sources)
      if (is_counter_csr_read(d.instr)) {
        diff_skipped_++;
        events |= kEvSkipValCounter;
      } else if (is_mmio_load(d)) {
        diff_skipped_++;
        events |= kEvSkipValMmio;
      } else if (d.rd_data != r.rd_data) {
        bad += fmt(" rd_data[dut=0x%08x ref=0x%08x x%u]", d.rd_data, r.rd_data,
                   d.rd_addr);
      }
    }
    // ---- CSR write event: presence + address only. Values
    // diverge by design: DUT csr_w_data is the bus OPERAND (pipe_csr
    // applies WRITE/SET/CLEAR), golden is the RESULT - value checking
    // belongs to the CSR RAL mirror and the run-exit cross-check. Trap
    // steps carry no golden event; the MRET mstatus update bypasses the
    // CSR bus. ----
    if (!r.trap && (d.csr_w_req || r.csr_w_req)) {
      csr_diff_checked_++;
      if (d.csr_w_req != r.csr_w_req) {
        csr_diff_mismatches_++;
        events |= kEvCsrDiff;
        push_error(kErrCsrDiff, fmt(
            "CSR write event mismatch: csr_w_req[dut=%u ref=%u] "
            "csr_addr[dut=0x%03x ref=0x%03x]",
            d.csr_w_req ? 1u : 0u, r.csr_w_req ? 1u : 0u, d.csr_addr, r.csr_addr));
      } else if (d.csr_addr != r.csr_addr) {
        csr_diff_mismatches_++;
        events |= kEvCsrDiff;
        push_error(kErrCsrDiff, fmt(
            "CSR write event mismatch: csr_addr[dut=0x%03x ref=0x%03x]",
            d.csr_addr, r.csr_addr));
      }
    }
  }

  diff_checked_++;
  if (bad.empty()) {
    diff_matched_++;
    events |= kEvMatched;
    return true;
  }
  diff_mismatches_++;
  events |= kEvMismatch;
  push_error(kErrMismatch,
             fmt("commit #%u mismatch:%s", diff_checked_, bad.c_str()));
  return false;
}

bool Scr1CosimBase::run_end(int run_id, const uint32_t *csr_vals,
                            uint32_t &events) {
  events = 0;
  if (!supports_csr_read()) {
    events |= kEvExitUnsupported;
    return true;
  }
  // INCLUDE list; SV-pushed masks neutralize known-legal WARL/model
  // divergences (scr1_cosim_scoreboard, scr1_cosim_cfg.push_cpp_constants)
  bool ok = true;
  for (int i = 0; i < kExitCsrNum; ++i) {
    const uint32_t addr = p_.exit_csr_addr[i];
    const uint32_t mask = p_.exit_csr_mask[i];
    const uint32_t dut_v = csr_vals[i];
    uint32_t ref_v = 0;
    if (!golden_get_csr(addr, ref_v)) {
      push_error(kErrExitInfo, fmt(
          "run %d: CSR 0x%03x not readable in %s - skipped", run_id, addr,
          model_name().c_str()));
      continue;
    }
    csr_diff_checked_++;
    if ((dut_v & mask) != (ref_v & mask)) {
      csr_diff_mismatches_++;
      events |= kEvExitDiff;
      ok = false;
      push_error(kErrExitDiff, fmt(
          "run %d: exit CSR 0x%03x DUT 0x%08x != ref 0x%08x "
          "(mask 0x%08x, ref %s)",
          run_id, addr, dut_v, ref_v, mask, model_name().c_str()));
    }
  }
  return ok;
}

}  // namespace scr1_cosim
