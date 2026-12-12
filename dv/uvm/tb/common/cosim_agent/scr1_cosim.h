// ============================================================
// File    : scr1_cosim.h
// Author  : M.YarosLove <yoruk91@gmail.com>
// Project : UVM verification environment for the SCR1 core
//           (Verilator-optimized, for the DiveFuzz and DRVFuzz fuzzers)
// ------------------------------------------------------------
// C++ differential co-simulation engine (ibex dv/cosim pattern:
// Cosim interface, step -> bool, error strings accumulated in the
// library, get_num_errors/get_error/clear_errors).
//
// Backends:
// - CsvCosim:   offline CSV replay. Historically "2A" in the README.
// - SpikeCosim: in-process libriscv golden model (SPIKE_COSIM builds).
//               Historically "2B".
// Both feed the same Scr1CosimBase comparison engine.
//
// Class layout:
// - Scr1Cosim:     abstract interface (ibex Cosim role)
// - Scr1CosimBase: whole comparison engine (per-commit phase A +
//                  run-exit phase B, counters, first-mismatch strings)
//                  over a pure-virtual golden-record source
//
// SINGLE SOURCE OF CONSTANTS = SV side: every mask/window/calibration
// (MMIO bases, region mask, opcode encodings, counter CSR addresses,
// exit CSR include list with masks, start_pc, isa, mtvec/mstatus reset
// calibration) is pushed into Scr1CosimParams through the DPI
// set_*/init calls issued by scr1_cosim_cfg / scr1_cosim_scoreboard.
// NO architectural value is duplicated in C++. The Spike model's
// memory-region geometry is backend-local (mirrors the proven
// docker/scr1-spike flags).
// ============================================================

#ifndef SCR1_COSIM_H_
#define SCR1_COSIM_H_

#include <cstdint>
#include <string>
#include <vector>

namespace scr1_cosim {

// Backend selection, mirrors scr1_cosim_mode_e (scr1_cosim_cfg.sv)
enum Mode : int {
  kModeNone  = 0,
  kModeSpike = 1,  // COSIM_SPIKE
  kModeCsv   = 2,  // COSIM_CSV
};

// step()/run_end() outcome classification, mirrors the
// SCR1_COSIM_EV_* localparams of scr1_cosim_dpi.svh. Several bits
// may be set for one commit (e.g. a value-filter skip on an
// otherwise matched commit).
enum Event : uint32_t {
  kEvMatched        = 1u << 0,  // compared, no divergence
  kEvMismatch       = 1u << 1,  // phase A field mismatch (error queued)
  kEvRefEmpty       = 1u << 2,  // golden exhausted, DUT commit unpaired
  kEvCsrDiff        = 1u << 3,  // phase A CSR write-event mismatch
  kEvSkipTrapIrq    = 1u << 4,  // DUT IRQ trap: devices not modeled
  kEvSkipTrapNoSup  = 1u << 5,  // DUT trap, backend has no trap records
  kEvSkipExitSpin   = 1u << 6,  // post-exit spin commit at EXIT_PC
  kEvSkipValCounter = 1u << 7,  // rd-value filter: counter CSR read
  kEvSkipValMmio    = 1u << 8,  // rd-value filter: MMIO load
  // run_end events
  kEvExitUnsupported = 1u << 16,  // backend has no CSR read API (CSV)
  kEvExitDiff        = 1u << 17,  // >=1 exit CSR mismatch (errors queued)
};

// Error-queue entry classification, mirrors SCR1_COSIM_ERR_*
enum ErrorKind : int {
  kErrMismatch   = 0,  // partial: SV appends " | dut: <commit>"
  kErrCsrDiff    = 1,  // partial: SV appends " | dut: <commit>"
  kErrExitInfo   = 2,  // complete UVM_LOW info (unreadable exit CSR)
  kErrExitDiff   = 3,  // complete UVM_ERROR (exit CSR divergence)
};

// Counter indices of get_counter(), mirror SCR1_COSIM_CNT_*
enum CounterId : int {
  kCntDiffChecked       = 0,
  kCntDiffMatched       = 1,
  kCntDiffMismatches    = 2,
  kCntDiffSkipped       = 3,
  kCntDiffTraps         = 4,
  kCntRefLeft           = 5,
  kCntCsrDiffChecked    = 6,
  kCntCsrDiffMismatches = 7,
  kCntInsn              = 8,  // ibex get_insn_cnt analogue (= matched)
  kCntCsvLoaded         = 9,  // CSV replay: golden records loaded
  kCntCsvParseErrors    = 10, // CSV replay: unparseable lines
};

// Number of CSRs in the run-exit include list (phase B); SV pushes
// exactly this many addr/mask pairs and values.
constexpr int kExitCsrNum = 6;
// Number of counter-CSR addresses of the rd-value timing filter
constexpr int kCounterCsrNum = 10;
// Detailed parse-warning lines kept by the CSV loader (SV cap)
constexpr int kMaxParseWarnings = 5;

// Constants pushed from SV (scr1_cfg_pkg single source) before init
struct Scr1CosimParams {
  // filter/compare constants (scr1_cosim_set_filter_consts)
  uint32_t exit_pc          = 0;  // EXIT_PC: run-termination marker
  uint32_t mcause_irq_bit   = 0;  // MCAUSE_IRQ_BIT
  uint32_t mmio_sim_base    = 0;  // MMIO_SIM_BASE
  uint32_t mmio_timer_base  = 0;  // MMIO_TIMER_BASE
  uint32_t mmio_region_mask = 0;  // MMIO_REGION_MASK
  uint32_t opcode_load      = 0;  // OPCODE_LOAD
  uint32_t opcode_system    = 0;  // OPCODE_SYSTEM
  uint32_t csr_mepc         = 0;  // CSR_MEPC (golden trap detection)
  uint32_t csr_mcause       = 0;  // CSR_MCAUSE (golden trap detection)
  uint32_t mret_opcode      = 0;  // OPCODE_MRET (golden CSR-event filter)
  // counter CSR addresses (scr1_cosim_set_counter_csrs)
  uint32_t counter_csrs[kCounterCsrNum] = {};
  // run-exit include list: address/mask pairs, canonical order
  // mstatus, mie, mtvec, mscratch, mepc, mcause
  // (scr1_cosim_set_exit_csrs)
  uint32_t exit_csr_addr[kExitCsrNum] = {};
  uint32_t exit_csr_mask[kExitCsrNum] = {};
  // backend construction (scr1_cosim_init)
  int mode = kModeNone;
  std::string hex_path;
  std::string csv_path;
  std::string isa;
  uint32_t start_pc       = 0;
  uint32_t mtvec_reset    = 0;
  uint32_t mstatus_reset  = 0;
};

// One retiring instruction observed on the DUT commit bus (the
// subset of scr1_commit_s the comparison consumes)
struct DutCommit {
  bool     trap;
  uint32_t mcause;
  uint32_t pc;
  uint32_t instr;
  bool     rd_wr;
  uint32_t rd_addr;
  uint32_t rd_data;
  bool     mem_valid;
  uint32_t mem_addr;
  bool     csr_w_req;
  uint32_t csr_addr;
};

// One golden record produced by a backend (scr1_commit_s layout of
// the legacy SV ref models)
struct GoldenCommit {
  bool     trap      = false;
  uint32_t mcause    = 0;
  uint32_t pc        = 0;
  uint32_t instr     = 0;
  bool     rd_wr     = false;
  uint32_t rd_addr   = 0;
  uint32_t rd_data   = 0;
  bool     csr_w_req = false;
  uint32_t csr_addr  = 0;
  uint32_t csr_w_data = 0;  // write RESULT; not compared (DUT is OPERAND)
};

// Abstract co-simulation interface (ibex dv/cosim/cosim.h Cosim role)
class Scr1Cosim {
 public:
  virtual ~Scr1Cosim() {}

  // Compare one DUT commit against the golden stream (phase A).
  // Returns true when the commit matched without errors (ibex
  // riscv_cosim_step semantics); `events` receives the Event
  // classification, error strings accumulate in the library.
  virtual bool step(const DutCommit &dut, uint32_t &events) = 0;

  // Run-exit CSR cross-check (phase B): csr_vals carries the DUT
  // snapshot values in the canonical exit-list order. Returns false
  // when any exit CSR diverged.
  virtual bool run_end(int run_id, const uint32_t *csr_vals,
                       uint32_t &events) = 0;

  // Accumulated error strings of the last step/run_end calls (the
  // SV side drains and clears them per event, ibex get_error flow)
  virtual const std::vector<std::string> &get_errors() const = 0;
  virtual const std::vector<int> &get_error_kinds() const = 0;
  virtual void clear_errors() = 0;

  // Verdict counters (CounterId), synced into the g_diff_*/g_csr_diff_*
  // globals of scr1_tb_pkg by the scoreboard
  virtual uint32_t get_counter(CounterId id) const = 0;

  // SUMMARY model-name string, byte-identical to the legacy SV
  // ref models: "ref_spike_dpi(<hex>, steps=<N>)" / "ref_csv(<path>)"
  virtual std::string model_name() const = 0;

  // ibex get_insn_cnt analogue: instructions matched without failure
  virtual unsigned int get_insn_cnt() const = 0;

  // CSV-loader diagnostics (CSV backend only, empty/zero elsewhere)
  virtual const std::vector<std::string> &parse_warnings() const;
};

// Spike backend factory hook: scr1_cosim_spike.cc self-registers
// its factory at load time; builds without SPIKE_COSIM leave it
// null and mode=spike init fails with a diagnostic.
typedef Scr1Cosim *(*Scr1CosimFactory)(const Scr1CosimParams &params);
void register_spike_factory(Scr1CosimFactory factory);
Scr1Cosim *create_spike_cosim(const Scr1CosimParams &params);

// The parameter block filled by the DPI set_*/init calls (single
// instance: one hart, one cosim per simulation - singleton DPI like
// the legacy spike_cosim_dpi.cc; ibex uses chandle for multi-hart)
Scr1CosimParams &params();

// Last init error detail (stderr carries the specifics)
const std::string &last_error();
void set_last_error(const std::string &msg);

// ---- the comparison engine -------------------------------------
// Complete phase A + phase B logic over a pure-virtual golden
// source; ONE engine for both backends (no dual comparison paths).
class Scr1CosimBase : public Scr1Cosim {
 public:
  explicit Scr1CosimBase(const Scr1CosimParams &params);

  bool step(const DutCommit &dut, uint32_t &events) override;
  bool run_end(int run_id, const uint32_t *csr_vals,
               uint32_t &events) override;

  const std::vector<std::string> &get_errors() const override {
    return errors_;
  }
  const std::vector<int> &get_error_kinds() const override {
    return error_kinds_;
  }
  void clear_errors() override {
    errors_.clear();
    error_kinds_.clear();
  }
  uint32_t get_counter(CounterId id) const override;
  std::string model_name() const override = 0;
  unsigned int get_insn_cnt() const override { return diff_matched_; }

 protected:
  // backend golden source (legacy scr1_ref_model pull seam)
  virtual bool golden_next(GoldenCommit &g) = 0;
  virtual bool supports_traps() const = 0;
  virtual bool supports_csr_read() const = 0;
  virtual bool golden_get_csr(uint32_t addr, uint32_t &val) = 0;
  virtual uint32_t golden_remaining() const = 0;

  // filter helpers (ported from the SV scoreboard, constants via params)
  bool is_counter_csr_read(uint32_t instr) const;
  bool is_mmio_addr(uint32_t addr) const;
  bool is_mmio_load(const DutCommit &d) const;

  void push_error(int kind, const std::string &text);
  static std::string fmt(const char *format, ...);

  const Scr1CosimParams p_;

  // verdict counters (scr1_tb_pkg g_diff_*/g_csr_diff_* mirrors)
  uint32_t diff_checked_       = 0;
  uint32_t diff_matched_       = 0;
  uint32_t diff_mismatches_    = 0;
  uint32_t diff_skipped_       = 0;
  uint32_t diff_traps_         = 0;
  uint32_t csr_diff_checked_   = 0;
  uint32_t csr_diff_mismatches_ = 0;

  std::vector<std::string> errors_;
  std::vector<int> error_kinds_;
};

}  // namespace scr1_cosim

#endif  // SCR1_COSIM_H_
