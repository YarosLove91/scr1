// ============================================================
// File    : scr1_cosim_agent_pkg.sv
// Author  : M.YarosLove <yoruk91@gmail.com>
// Project : UVM verification environment for the SCR1 core
//           (Verilator-optimized, for the DiveFuzz and DRVFuzz fuzzers)
// ------------------------------------------------------------
// Cosim agent package (ibex ibex_cosim_agent_pkg pattern): DPI
// boundary, cfg, passive agent, colocated with the C++ engine
// sources (scr1_cosim*.{h,cc}, ibex dv/cosim role split).
// Compile chain: scr1_tb_pkg -> scr1_seq_pkg -> scr1_cosim_agent_pkg
// -> scr1_env_pkg.sv
// ============================================================
`ifndef SCR1_COSIM_AGENT_PKG_SV
`define SCR1_COSIM_AGENT_PKG_SV

package scr1_cosim_agent_pkg;

    import uvm_pkg::*;
    import scr1_cfg_pkg::*;
    import scr1_tb_pkg::*;
    import scr1_seq_pkg::*;

    `include "uvm_macros.svh"

    // multi-stream TLM entries
    `uvm_analysis_imp_decl(_commit)
    `uvm_analysis_imp_decl(_run)

    // DPI-C boundary of the C++ comparison engine + protocol constants.
    // Unconditional: the engine core and CSV replay backend always compile;
    // the Spike in-process backend self-registers in SPIKE_COSIM builds.
    `include "scr1_cosim_dpi.svh"
    `include "scr1_cosim_cfg.sv"
    `include "scr1_cosim_monitor.sv"
    `include "scr1_cosim_scoreboard.sv"
    `include "scr1_cosim_agent.sv"

endpackage : scr1_cosim_agent_pkg

`endif // SCR1_COSIM_AGENT_PKG_SV
