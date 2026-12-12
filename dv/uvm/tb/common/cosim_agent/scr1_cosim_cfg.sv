// ============================================================
// File    : scr1_cosim_cfg.sv
// Author  : M.YarosLove <yoruk91@gmail.com>
// Project : UVM verification environment for the SCR1 core
//           (Verilator-optimized, for the DiveFuzz and DRVFuzz fuzzers)
// ------------------------------------------------------------
// Cosim agent cfg (ibex core_ibex_cosim_cfg pattern).
// Backend plusargs: +SPIKE_HEX -> COSIM_SPIKE (wins), +REF_CSV ->
// COSIM_CSV, neither -> COSIM_NONE (agent inert).
// Fields are per-build constants but cfg-driven for the C++ engine
// init (ibex init_cosim). The cfg is also the single source of the
// compare constants: push_cpp_constants() hands all masks/windows/
// calibrations from scr1_cfg_pkg to C++ (nothing is duplicated there).
// ============================================================

  // Reference-model backend selection
  typedef enum bit [1:0] {
    COSIM_NONE  = 2'b00,  // no reference configured: agent inert
    COSIM_SPIKE = 2'b01,  // Spike in-process via DPI-C
    COSIM_CSV   = 2'b10   // offline CSV replay
  } scr1_cosim_mode_e;

  class scr1_cosim_cfg extends uvm_object;

    scr1_cosim_mode_e mode;
    // test vector (verilog hex) for the Spike memory model (+SPIKE_HEX)
    string            hex_path;
    // pre-recorded Spike commit log, tools/spike_log2csv.py (+REF_CSV)
    string            csv_path;
    // Spike ISA string of the golden model
    string            isa;
    xlen_word_t       start_pc;
    // golden-model reset calibration: SCR1 boots mtvec=MTVEC_RST_VAL,
    // mstatus.MPIE=1; plain Spike resets them to 0/0x1800
    csr_data_t        mtvec_reset;
    csr_data_t        mstatus_reset;

    `uvm_object_utils_begin(scr1_cosim_cfg)
      `uvm_field_enum(scr1_cosim_mode_e, mode, UVM_DEFAULT)
      `uvm_field_string(hex_path,      UVM_DEFAULT)
      `uvm_field_string(csv_path,      UVM_DEFAULT)
      `uvm_field_string(isa,           UVM_DEFAULT)
      `uvm_field_int(start_pc,         UVM_DEFAULT | UVM_HEX)
      `uvm_field_int(mtvec_reset,      UVM_DEFAULT | UVM_HEX)
      `uvm_field_int(mstatus_reset,    UVM_DEFAULT | UVM_HEX)
    `uvm_object_utils_end

    function new(string name = "scr1_cosim_cfg");
      super.new(name);
      mode          = COSIM_NONE;
      hex_path      = "";
      csv_path      = "";
      isa           = SPIKE_ISA;
      start_pc      = RST_VECTOR;
      mtvec_reset   = MTVEC_RST_VAL;
      mstatus_reset = MSTATUS_RST_VAL;
    endfunction : new

    function string mode_name();
      case (mode)
        COSIM_SPIKE: return "spike";
        COSIM_CSV:   return "csv";
        default:     return "none";
      endcase
    endfunction : mode_name

    // Push SV-owned constants (scr1_cfg_pkg single source) into the
    // C++ engine; called by the scoreboard before scr1_cosim_init
    function void push_cpp_constants();
      // filters: exit marker, IRQ-trap bit, MMIO regions, opcodes,
      // golden trap-detection CSRs, MRET word (golden suppresses its
      // CSR event - DUT mret bypasses the CSR bus)
      scr1_cosim_set_filter_consts(EXIT_PC, MCAUSE_IRQ_BIT,
          MMIO_SIM_BASE, MMIO_TIMER_BASE, MMIO_REGION_MASK,
          int'(OPCODE_LOAD), int'(OPCODE_SYSTEM),
          int'(CSR_MEPC), int'(CSR_MCAUSE), OPCODE_MRET);
      // rd-value timing filter: counter CSR addresses
      scr1_cosim_set_counter_csrs(int'(CSR_MCYCLE),
          int'(CSR_MINSTRET),
          int'(CSR_MCYCLEH), int'(CSR_MINSTRETH),
          int'(CSR_CYCLE), int'(CSR_TIME),
          int'(CSR_INSTRET),
          int'(CSR_CYCLEH), int'(CSR_TIMEH),
          int'(CSR_INSTRETH));
      // phase B exit include list: addr/mask pairs, canonical order
      // (masks neutralize documented legal WARL/model divergences)
      scr1_cosim_set_exit_csrs(int'(CSR_MSTATUS),  MSTATUS_CMP_MASK,
                               int'(CSR_MIE),      MIE_MASK,
                               int'(CSR_MTVEC),    MTVEC_CMP_MASK,
                               int'(CSR_MSCRATCH), CSR_MASK_FULL,
                               int'(CSR_MEPC),     MEPC_MASK,
                               int'(CSR_MCAUSE),   MCAUSE_MASK);
    endfunction : push_cpp_constants

  endclass : scr1_cosim_cfg
