// ============================================================
// File    : scr1_cosim_dpi.svh
// Author  : M.YarosLove <yoruk91@gmail.com>
// Project : UVM verification environment for the SCR1 core
//           (Verilator-optimized, for the DiveFuzz and DRVFuzz fuzzers)
// ------------------------------------------------------------
// DPI-C boundary of the C++ cosim engine (ibex cosim_dpi.svh role),
// co-located with scr1_cosim_dpi.cc. Included at scr1_cosim_agent_pkg
// scope UNCONDITIONALLY:
// - engine core and CSV replay backend are always compiled
// - Spike in-process backend self-registers in SPIKE_COSIM builds;
//   mode=spike init fails with a diagnostic otherwise
// SCR1_COSIM_EV_*/ERR_*/CNT_* values mirror the scr1_cosim.h enums
// (DPI protocol constants).
// ============================================================
`ifndef SCR1_COSIM_DPI_SVH
`define SCR1_COSIM_DPI_SVH

  // ---- constants flow (single source: scr1_cfg_pkg, pushed by
  // scr1_cosim_cfg.push_cpp_constants before init) ----
  import "DPI-C" function void scr1_cosim_set_filter_consts(
      int unsigned exit_pc, int unsigned mcause_irq_bit,
      int unsigned mmio_sim_base, int unsigned mmio_timer_base,
      int unsigned mmio_region_mask, int unsigned opcode_load,
      int unsigned opcode_system, int unsigned csr_mepc,
      int unsigned csr_mcause, int unsigned mret_opcode);
  import "DPI-C" function void scr1_cosim_set_counter_csrs(
      int unsigned c0, int unsigned c1, int unsigned c2, int unsigned c3,
      int unsigned c4, int unsigned c5, int unsigned c6, int unsigned c7,
      int unsigned c8, int unsigned c9);
  import "DPI-C" function void scr1_cosim_set_exit_csrs(
      int unsigned a0, int unsigned m0, int unsigned a1, int unsigned m1,
      int unsigned a2, int unsigned m2, int unsigned a3, int unsigned m3,
      int unsigned a4, int unsigned m4, int unsigned a5, int unsigned m5);

  // ---- lifecycle ----
  import "DPI-C" function int scr1_cosim_init(
      int mode, string hex_path, string csv_path, string isa,
      int unsigned start_pc, int unsigned mtvec_reset,
      int unsigned mstatus_reset);
  import "DPI-C" function void scr1_cosim_fini();

  // ---- phase A push: one DUT commit; returns the EV_* bitmask ----
  import "DPI-C" function int scr1_cosim_step(
      int unsigned trap, int unsigned mcause, int unsigned pc,
      int unsigned instr, int unsigned rd_wr, int unsigned rd_addr,
      int unsigned rd_data, int unsigned mem_valid, int unsigned mem_addr,
      int unsigned csr_w_req, int unsigned csr_addr);

  // ---- phase B push: run-exit CSR snapshot (canonical order:
  // mstatus, mie, mtvec, mscratch, mepc, mcause); returns EV_* ----
  import "DPI-C" function int scr1_cosim_run_end(
      int run_id, int unsigned mstatus, int unsigned mie, int unsigned mtvec,
      int unsigned mscratch, int unsigned mepc, int unsigned mcause);

  // ---- error strings (ibex get_error flow) ----
  import "DPI-C" function int scr1_cosim_get_num_errors();
  import "DPI-C" function string scr1_cosim_get_error(int index);
  import "DPI-C" function int scr1_cosim_get_error_kind(int index);
  import "DPI-C" function void scr1_cosim_clear_errors();

  // ---- counters / model name / CSV loader diagnostics ----
  import "DPI-C" function int unsigned scr1_cosim_get_counter(int idx);
  import "DPI-C" function string scr1_cosim_model_name();
  import "DPI-C" function int scr1_cosim_get_num_parse_warnings();
  import "DPI-C" function string scr1_cosim_get_parse_warning(int index);

  // step()/run_end() outcome bits (mirror scr1_cosim.h Event)
  localparam int SCR1_COSIM_EV_MATCHED         = 32'h0000_0001;
  localparam int SCR1_COSIM_EV_MISMATCH        = 32'h0000_0002;
  localparam int SCR1_COSIM_EV_REF_EMPTY       = 32'h0000_0004;
  localparam int SCR1_COSIM_EV_CSR_DIFF        = 32'h0000_0008;
  localparam int SCR1_COSIM_EV_SKIP_TRAP_IRQ   = 32'h0000_0010;
  localparam int SCR1_COSIM_EV_SKIP_TRAP_NOSUP = 32'h0000_0020;
  localparam int SCR1_COSIM_EV_SKIP_EXIT_SPIN  = 32'h0000_0040;
  localparam int SCR1_COSIM_EV_SKIP_VAL_CTR    = 32'h0000_0080;
  localparam int SCR1_COSIM_EV_SKIP_VAL_MMIO   = 32'h0000_0100;
  localparam int SCR1_COSIM_EV_EXIT_UNSUP      = 32'h0001_0000;
  localparam int SCR1_COSIM_EV_EXIT_DIFF       = 32'h0002_0000;

  // error-queue entry kinds (mirror scr1_cosim.h ErrorKind)
  localparam int SCR1_COSIM_ERR_MISMATCH  = 0;  // SV appends " | dut: ..."
  localparam int SCR1_COSIM_ERR_CSR_DIFF  = 1;  // SV appends " | dut: ..."
  localparam int SCR1_COSIM_ERR_EXIT_INFO = 2;  // complete UVM_LOW info
  localparam int SCR1_COSIM_ERR_EXIT_DIFF = 3;  // complete UVM_ERROR

  // counter indices of scr1_cosim_get_counter (mirror CounterId)
  localparam int SCR1_COSIM_CNT_DIFF_CHECKED   = 0;
  localparam int SCR1_COSIM_CNT_DIFF_MATCHED   = 1;
  localparam int SCR1_COSIM_CNT_DIFF_MISMATCH  = 2;
  localparam int SCR1_COSIM_CNT_DIFF_SKIPPED   = 3;
  localparam int SCR1_COSIM_CNT_DIFF_TRAPS     = 4;
  localparam int SCR1_COSIM_CNT_REF_LEFT       = 5;
  localparam int SCR1_COSIM_CNT_CSR_DIFF_CHK   = 6;
  localparam int SCR1_COSIM_CNT_CSR_DIFF_MM    = 7;
  localparam int SCR1_COSIM_CNT_INSN           = 8;
  localparam int SCR1_COSIM_CNT_CSV_LOADED     = 9;
  localparam int SCR1_COSIM_CNT_CSV_PARSE_ERR  = 10;

`endif // SCR1_COSIM_DPI_SVH
