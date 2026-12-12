// ============================================================
// File    : scr1_cosim_dpi.cc
// Author  : M.YarosLove <yoruk91@gmail.com>
// Project : UVM verification environment for the SCR1 core
//           (Verilator-optimized, for the DiveFuzz and DRVFuzz fuzzers)
// ------------------------------------------------------------
// DPI-C surface of the C++ cosim engine (ibex cosim_dpi.cc role):
// - singleton instance (one hart)
// - constants pushed from SV before init
// - comparison results pulled as event bitmasks
// - ibex-style error-string flow (get_num_errors/get_error/clear_errors)
// Spike-free and always compiled - the Spike backend self-registers
// in scr1_cosim_spike.cc (SPIKE_COSIM builds only).
// ============================================================

#include <memory>
#include <string>

#include <svdpi.h>

#include "scr1_cosim.h"
#include "scr1_cosim_csv.h"

namespace {

std::unique_ptr<scr1_cosim::Scr1Cosim> g_cosim;
// stable storage for returned string pointers (valid until next call)
std::string g_str_cache;

}  // namespace

extern "C" {

// ---- constants flow (single source: scr1_cfg_pkg via scr1_cosim_cfg) ----

void scr1_cosim_set_filter_consts(unsigned exit_pc, unsigned mcause_irq_bit,
                                  unsigned mmio_sim_base,
                                  unsigned mmio_timer_base,
                                  unsigned mmio_region_mask,
                                  unsigned opcode_load,
                                  unsigned opcode_system, unsigned csr_mepc,
                                  unsigned csr_mcause, unsigned mret_opcode) {
  auto &p = scr1_cosim::params();
  p.exit_pc          = exit_pc;
  p.mcause_irq_bit   = mcause_irq_bit;
  p.mmio_sim_base    = mmio_sim_base;
  p.mmio_timer_base  = mmio_timer_base;
  p.mmio_region_mask = mmio_region_mask;
  p.opcode_load      = opcode_load;
  p.opcode_system    = opcode_system;
  p.csr_mepc         = csr_mepc;
  p.csr_mcause       = csr_mcause;
  p.mret_opcode      = mret_opcode;
}

void scr1_cosim_set_counter_csrs(unsigned c0, unsigned c1, unsigned c2,
                                 unsigned c3, unsigned c4, unsigned c5,
                                 unsigned c6, unsigned c7, unsigned c8,
                                 unsigned c9) {
  auto &p = scr1_cosim::params();
  p.counter_csrs[0] = c0;  p.counter_csrs[1] = c1;
  p.counter_csrs[2] = c2;  p.counter_csrs[3] = c3;
  p.counter_csrs[4] = c4;  p.counter_csrs[5] = c5;
  p.counter_csrs[6] = c6;  p.counter_csrs[7] = c7;
  p.counter_csrs[8] = c8;  p.counter_csrs[9] = c9;
}

void scr1_cosim_set_exit_csrs(unsigned a0, unsigned m0, unsigned a1,
                              unsigned m1, unsigned a2, unsigned m2,
                              unsigned a3, unsigned m3, unsigned a4,
                              unsigned m4, unsigned a5, unsigned m5) {
  auto &p = scr1_cosim::params();
  p.exit_csr_addr[0] = a0;  p.exit_csr_mask[0] = m0;
  p.exit_csr_addr[1] = a1;  p.exit_csr_mask[1] = m1;
  p.exit_csr_addr[2] = a2;  p.exit_csr_mask[2] = m2;
  p.exit_csr_addr[3] = a3;  p.exit_csr_mask[3] = m3;
  p.exit_csr_addr[4] = a4;  p.exit_csr_mask[4] = m4;
  p.exit_csr_addr[5] = a5;  p.exit_csr_mask[5] = m5;
}

// ---- lifecycle ---------------------------------------------------

// returns 0 on success; mode mirrors scr1_cosim_mode_e (1 spike, 2 csv)
int scr1_cosim_init(int mode, const char *hex_path, const char *csv_path,
                    const char *isa, unsigned start_pc, unsigned mtvec_reset,
                    unsigned mstatus_reset) {
  auto &p = scr1_cosim::params();
  p.mode           = mode;
  p.hex_path       = hex_path ? hex_path : "";
  p.csv_path       = csv_path ? csv_path : "";
  p.isa            = isa ? isa : "";
  p.start_pc       = start_pc;
  p.mtvec_reset    = mtvec_reset;
  p.mstatus_reset  = mstatus_reset;
  scr1_cosim::set_last_error("");

  g_cosim.reset();
  if (mode == scr1_cosim::kModeSpike) {
    g_cosim.reset(scr1_cosim::create_spike_cosim(p));
    if (!g_cosim) {
      if (scr1_cosim::last_error().empty()) {
        scr1_cosim::set_last_error(
            "spike backend not compiled into this build (SPIKE_COSIM=0)");
      }
      return -1;
    }
    return 0;
  }
  if (mode == scr1_cosim::kModeCsv) {
    std::unique_ptr<scr1_cosim::CsvCosim> csv(
        new scr1_cosim::CsvCosim(p, p.csv_path));
    if (!csv->ok()) {
      scr1_cosim::set_last_error("cannot open REF_CSV file " + p.csv_path);
      return -1;
    }
    g_cosim = std::move(csv);
    return 0;
  }
  scr1_cosim::set_last_error("scr1_cosim_init: unknown mode");
  return -1;
}

void scr1_cosim_fini() {
  g_cosim.reset();
}

// ---- phase A push (one DUT commit per call) -----------------------

// returns SCR1_COSIM_EV_* bitmask (0 = inert/no engine)
int scr1_cosim_step(unsigned trap, unsigned mcause, unsigned pc,
                    unsigned instr, unsigned rd_wr, unsigned rd_addr,
                    unsigned rd_data, unsigned mem_valid, unsigned mem_addr,
                    unsigned csr_w_req, unsigned csr_addr) {
  if (!g_cosim) return 0;
  scr1_cosim::DutCommit d;
  d.trap      = (trap != 0);
  d.mcause    = mcause;
  d.pc        = pc;
  d.instr     = instr;
  d.rd_wr     = (rd_wr != 0);
  d.rd_addr   = rd_addr;
  d.rd_data   = rd_data;
  d.mem_valid = (mem_valid != 0);
  d.mem_addr  = mem_addr;
  d.csr_w_req = (csr_w_req != 0);
  d.csr_addr  = csr_addr;
  uint32_t events = 0;
  g_cosim->step(d, events);
  return static_cast<int>(events);
}

// ---- phase B push (run-exit CSR snapshot, canonical order) --------

int scr1_cosim_run_end(int run_id, unsigned mstatus, unsigned mie,
                       unsigned mtvec, unsigned mscratch, unsigned mepc,
                       unsigned mcause) {
  if (!g_cosim) return 0;
  const uint32_t vals[scr1_cosim::kExitCsrNum] = {
      mstatus, mie, mtvec, mscratch, mepc, mcause};
  uint32_t events = 0;
  g_cosim->run_end(run_id, vals, events);
  return static_cast<int>(events);
}

// ---- error strings (ibex get_error flow) --------------------------

int scr1_cosim_get_num_errors() {
  if (!g_cosim) return 0;
  return static_cast<int>(g_cosim->get_errors().size());
}

const char *scr1_cosim_get_error(int index) {
  if (!g_cosim) return "";
  const auto &errs = g_cosim->get_errors();
  if (index < 0 || static_cast<size_t>(index) >= errs.size()) return "";
  g_str_cache = errs[index];
  return g_str_cache.c_str();
}

int scr1_cosim_get_error_kind(int index) {
  if (!g_cosim) return -1;
  const auto &kinds = g_cosim->get_error_kinds();
  if (index < 0 || static_cast<size_t>(index) >= kinds.size()) return -1;
  return kinds[index];
}

void scr1_cosim_clear_errors() {
  if (g_cosim) g_cosim->clear_errors();
}

// ---- counters / names ---------------------------------------------

unsigned scr1_cosim_get_counter(int idx) {
  if (!g_cosim) return 0;
  return g_cosim->get_counter(static_cast<scr1_cosim::CounterId>(idx));
}

const char *scr1_cosim_model_name() {
  if (!g_cosim) return "(no cosim)";
  g_str_cache = g_cosim->model_name();
  return g_str_cache.c_str();
}

int scr1_cosim_get_num_parse_warnings() {
  if (!g_cosim) return 0;
  const auto &w = g_cosim->parse_warnings();
  return static_cast<int>(w.size());
}

const char *scr1_cosim_get_parse_warning(int index) {
  if (!g_cosim) return "";
  const auto &w = g_cosim->parse_warnings();
  if (index < 0 || static_cast<size_t>(index) >= w.size()) return "";
  g_str_cache = w[index];
  return g_str_cache.c_str();
}

}  // extern "C"
