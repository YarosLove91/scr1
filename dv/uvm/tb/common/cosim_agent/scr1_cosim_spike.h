// ============================================================
// File    : scr1_cosim_spike.h
// Author  : M.YarosLove <yoruk91@gmail.com>
// Project : UVM verification environment for the SCR1 core
//           (Verilator-optimized, for the DiveFuzz and DRVFuzz fuzzers)
// ------------------------------------------------------------
// Spike in-process backend: libriscv golden model behind the C++
// Cosim interface (ibex dv/cosim SpikeCosim role). Compiled ONLY in
// SPIKE_COSIM builds (Makefile DPI_SRCS); self-registers its factory
// so the common DPI layer stays Spike-free.
// Memory model (verilog hex, $readmemh-exact):
// - RAM    0x00000000 : 0x10000
// - TCM    0x00480000 : 0x10000
// - TIMER  0x00490000 : 0x1000   (plain RAM: device not modeled)
// - SIM    0xF0000000 : 0x1000   (console/IRQ regs as plain RAM)
// Golden record conventions:
// - trap-entry: a step writing BOTH mcause and mepc (take_trap) ->
//   golden TRAP record, pc = mepc
// - CSR-write sideband: non-trap non-MRET steps only (log_reg_write
//   type 4)
// Reset calibration (mtvec/mstatus): see the .cc implementation.
// ============================================================

#ifndef SCR1_COSIM_SPIKE_H_
#define SCR1_COSIM_SPIKE_H_

#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "riscv/cfg.h"
#include "riscv/processor.h"
#include "riscv/simif.h"
#include "scr1_cosim.h"

namespace scr1_cosim {

struct SpikeRegion {
  uint64_t base;
  std::vector<uint8_t> mem;
  SpikeRegion(uint64_t b, size_t sz) : base(b), mem(sz, 0) {}
  bool contains(uint64_t a) const {
    return a >= base && a < base + mem.size();
  }
};

class SpikeSimif : public simif_t {
 public:
  std::vector<std::unique_ptr<SpikeRegion>> regions;
  cfg_t cfg;
  std::map<size_t, processor_t *> harts;

  char *addr_to_mem(reg_t paddr) override;
  bool mmio_load(reg_t paddr, size_t len, uint8_t *bytes) override;
  bool mmio_store(reg_t paddr, size_t len, const uint8_t *bytes) override;
  void proc_reset(unsigned) override {}
  const cfg_t &get_cfg() const override { return cfg; }
  const std::map<size_t, processor_t *> &get_harts() const override {
    return harts;
  }
  const char *get_symbol(uint64_t) override { return nullptr; }
};

class SpikeCosim : public Scr1CosimBase {
 public:
  // Constructs the simif/processor and loads the hex; ok() is false
  // when the vector could not be loaded (init reports the failure)
  explicit SpikeCosim(const Scr1CosimParams &params);
  ~SpikeCosim() override {
    if (commit_log_sink_ != nullptr) std::fclose(commit_log_sink_);
  }

  bool ok() const { return ok_; }
  std::string model_name() const override;

  // Offline golden-dump seam (tools/spike_golden_dump.cc): expose the
  // protected golden source so a standalone driver can replay the model
  // WITHOUT the DUT and serialize the CSV v2 stream + exit snapshot.
  // Reuses the exact in-process record/trap/CSR-sideband logic, so a
  // dumper-made CSV replays bit-identically to the in-process backend.
  bool dump_step(GoldenCommit &g) { return golden_next(g); }
  bool dump_get_csr(uint32_t addr, uint32_t &val) {
    return golden_get_csr(addr, val);
  }

 protected:
  bool golden_next(GoldenCommit &g) override;
  bool supports_traps() const override { return true; }
  bool supports_csr_read() const override { return true; }
  // live Spike CSR peek; processor_t::get_csr THROWS on unknown or
  // illegal addresses (e.g. SCR1-custom ones) - guarded
  bool golden_get_csr(uint32_t addr, uint32_t &val) override;
  uint32_t golden_remaining() const override { return 0; }

 private:
  bool load_verilog_hex(const std::string &path);
  uint32_t fetch_instr(uint64_t pc) const;

  std::unique_ptr<SpikeSimif> sim_;
  std::unique_ptr<processor_t> proc_;
  FILE *commit_log_sink_ = nullptr;  // commit-log print sink (/dev/null)
  bool ok_ = false;
  unsigned steps_done_ = 0;
};

}  // namespace scr1_cosim

#endif  // SCR1_COSIM_SPIKE_H_
