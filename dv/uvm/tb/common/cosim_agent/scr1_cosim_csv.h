// ============================================================
// File    : scr1_cosim_csv.h
// Author  : M.YarosLove <yoruk91@gmail.com>
// Project : UVM verification environment for the SCR1 core
//           (Verilator-optimized, for the DiveFuzz and DRVFuzz fuzzers)
// ------------------------------------------------------------
// 2A backend: offline replay of a golden commit log (CSV v2).
// Producers: spike_golden_dump.cc, spike_log2csv.py, sail_log2csv.py.
// Grammar:
//   # <header>                    scr1_csv_cosim v2 traps=<> exit_csr=<> src=<>
//   # exit_csr <addr> <val>       phase-B snapshot (0..6 lines)
//   <pc>,<instr>,<wr>,<rd>,<rd_data>              retire, no CSR write
//   <pc>,<instr>,<wr>,<rd>,<rd_data>,<csr>,<wdata> retire + CSR sideband
//   T,<pc>,<mcause>               trap, pc = mepc
//
// Capability header selects optional checks:
//   - traps=1:    golden carries trap records; DUT precise-exception
//                 traps are compared (phase A) instead of skipped.
//                 Set by the in-process Spike dumper; text-log/sail
//                 converters drop traps (traps=0), DUT traps skipped.
//   - exit_csr=1: file may carry an exit-CSR snapshot; phase B enabled.
//                 Missing addresses fall back to the SCR1-calibrated
//                 reset pushed from scr1_cfg_pkg (mtvec/mstatus, else 0),
//                 so a converter logging only WRITTEN exit CSRs still
//                 compares all kExitCsrNum.
// Comparison = shared Scr1CosimBase engine (no backend-local duplicate);
// this class only sources golden records.
// Parsing is STRICT: 32-bit arch fields, 12-bit CSR addr, 5-bit rd,
// wr in {0,1}; trailing fields reject the record; corrupt "# exit_csr"
// lines are parse errors - a damaged golden must surface as a parse
// error, never alias (via truncation) onto a valid-looking value.
// ============================================================

#ifndef SCR1_COSIM_CSV_H_
#define SCR1_COSIM_CSV_H_

#include <deque>
#include <map>
#include <string>
#include <vector>

#include "scr1_cosim.h"

namespace scr1_cosim {

class CsvCosim : public Scr1CosimBase {
 public:
  // Loads the whole CSV at construction (legacy build_phase load);
  // ok() reports a fatal open failure, parse problems are warnings.
  CsvCosim(const Scr1CosimParams &params, const std::string &path);

  bool ok() const { return ok_; }
  std::string model_name() const override;

  const std::vector<std::string> &parse_warnings() const override {
    return parse_warnings_;
  }

  // 2A loader diagnostics on top of the engine counters
  uint32_t get_counter(CounterId id) const override {
    if (id == kCntCsvLoaded) return loaded_;
    if (id == kCntCsvParseErrors) return parse_errors_;
    return Scr1CosimBase::get_counter(id);
  }

  protected:
  bool golden_next(GoldenCommit &g) override;
  // Capability header: traps/exit_csr default OFF for a headerless
  // (legacy 5-field) file.
  bool supports_traps() const override { return caps_traps_; }
  bool supports_csr_read() const override { return caps_exit_csr_; }
  // Run-exit CSR read: exit snapshot value, else SCR1-calibrated reset
  // (mtvec/mstatus from pushed params, else 0). False only when the
  // snapshot is disabled.
  bool golden_get_csr(uint32_t addr, uint32_t &val) override;
  uint32_t golden_remaining() const override {
    return static_cast<uint32_t>(q_.size());
  }

 private:
  void load(const std::string &path);
  // Parse one non-comment line; false on parse error (line counted
  // and kept for the warning).
  bool parse_record(const std::string &line, GoldenCommit &g);
  uint32_t calibrated_reset(uint32_t addr) const;

  std::deque<GoldenCommit> q_;
  std::map<uint32_t, uint32_t> exit_csr_;  // phase-B snapshot (addr -> value)
  std::string csv_path_;
  bool ok_ = false;
  bool caps_traps_ = false;
  bool caps_exit_csr_ = false;
  unsigned loaded_ = 0;
  unsigned parse_errors_ = 0;
  std::vector<std::string> parse_warnings_;
};

}  // namespace scr1_cosim

#endif  // SCR1_COSIM_CSV_H_
