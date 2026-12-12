// ============================================================
// File    : scr1_cosim_scoreboard.sv
// Author  : M.YarosLove <yoruk91@gmail.com>
// Project : UVM verification environment for the SCR1 core
//           (Verilator-optimized, for the DiveFuzz and DRVFuzz fuzzers)
// ------------------------------------------------------------
// Cosim scoreboard inside the cosim agent (ibex
// ibex_cosim_scoreboard pattern, PUSH model):
// - comparison lives in the C++ engine (scr1_cosim_dpi.cc: step ->
//   event bitmask + ibex get_error flow)
// - this class pushes DUT commits / run-exit snapshots into the engine
//   and turns the results into UVM messages with the proven IDs and
//   formats (bodies and SCR1_RESULT/SUMMARY lines byte-identical to
//   the legacy SV engine)
// - verdict counters g_diff_*/g_csr_diff_* live in scr1_tb_pkg,
//   synced from C++ after every push
// ============================================================

  class scr1_cosim_scoreboard extends uvm_scoreboard;
    `uvm_component_utils(scr1_cosim_scoreboard)

    // agent configuration (published by scr1_env via uvm_config_db)
    scr1_cosim_cfg cfg;

    // C++ engine initialized (0 = COSIM_NONE or init refused: inert)
    protected bit active;

    // TLM entries (`uvm_analysis_imp_decl in scr1_cosim_agent_pkg):
    // commit_imp - phase A (own monitor); run_imp - phase B (env run_export)
    uvm_analysis_imp_commit #(scr1_commit_tr, scr1_cosim_scoreboard)   commit_imp;
    uvm_analysis_imp_run    #(scr1_transaction, scr1_cosim_scoreboard) run_imp;

    function new(string name = "scr1_cosim_scoreboard", uvm_component parent = null);
      super.new(name, parent);
      commit_imp = new("commit_imp", this);
      run_imp    = new("run_imp", this);
      active     = 1'b0;
    endfunction : new

    virtual function void write_run(scr1_transaction tr);
      on_run_end(tr);
    endfunction : write_run

    virtual function void build_phase(uvm_phase phase);
      int rc;
      super.build_phase(phase);
      if (!uvm_config_db#(scr1_cosim_cfg)::get(this, "", "cosim_cfg", cfg)) begin
        `uvm_fatal({get_type_name(), ".NOCFG"},
            {"cosim configuration not found in uvm_config_db - ",
             "scr1_env must publish it before building the agent"})
      end
      `uvm_info({get_type_name(), ".CFG"},
          $sformatf({"cosim cfg: mode=%s hex=%s csv=%s isa=%s ",
                     "start_pc=0x%0h mtvec_reset=0x%0h mstatus_reset=0x%0h"},
                    cfg.mode_name(), cfg.hex_path, cfg.csv_path, cfg.isa,
                    cfg.start_pc, cfg.mtvec_reset, cfg.mstatus_reset), UVM_LOW)
      // backend selection: the agent owns its golden model (ibex pattern)
      case (cfg.mode)
        COSIM_SPIKE: begin
          if (cfg.hex_path == "") begin
            `uvm_fatal({get_type_name(), ".NOHEX"},
                {"COSIM_SPIKE selected but the agent cfg carries no hex_path ",
                 "(+SPIKE_HEX=<path> plusarg missing?)"})
          end
        end
        COSIM_CSV: begin
          if (cfg.csv_path == "") begin
            `uvm_fatal({get_type_name(), ".NOCSV"},
                {"COSIM_CSV selected but the agent cfg carries no csv_path ",
                 "(+REF_CSV=<path> plusarg missing?)"})
          end
        end
        default: begin
          // COSIM_NONE: inert, differential checks disabled
          return;
        end
      endcase
      // constants flow: scr1_cfg_pkg (single source) -> C++ engine
      cfg.push_cpp_constants();
      rc = scr1_cosim_init(int'(cfg.mode), cfg.hex_path, cfg.csv_path,
                           cfg.isa, cfg.start_pc, cfg.mtvec_reset,
                           cfg.mstatus_reset);
      if (rc != 0) begin
        if (cfg.mode == COSIM_CSV) begin
          `uvm_fatal({get_type_name(), ".OPEN"},
              $sformatf("cannot open REF_CSV file %s", cfg.csv_path))
        end
        `uvm_fatal({get_type_name(), ".INIT"},
            $sformatf("cosim engine init failed for mode=%s (%s)",
                      cfg.mode_name(), cfg.hex_path))
      end
      active = 1'b1;
      case (cfg.mode)
        COSIM_SPIKE: begin
          `uvm_info({get_type_name(), ".REF"},
              $sformatf("reference model: in-process Spike DPI, vector %s",
                        cfg.hex_path), UVM_LOW)
          `uvm_info({get_type_name(), ".INIT"},
              $sformatf({"in-process Spike ready: %s isa=%s pc=0x%0h mtvec=0x%0h ",
                         "mstatus=0x%0h (SCR1-calibrated reset state)"},
                        cfg.hex_path, cfg.isa, cfg.start_pc, cfg.mtvec_reset,
                        cfg.mstatus_reset), UVM_LOW)
        end
        COSIM_CSV: begin
          `uvm_info({get_type_name(), ".REF"},
              $sformatf("reference model: CSV replay %s", cfg.csv_path), UVM_LOW)
          report_csv_load();
        end
        default: ;
      endcase
    endfunction : build_phase

    // CSV loader diagnostics: parse warnings first, then LOADED
    // (legacy scr1_ref_csv build_phase order)
    protected function void report_csv_load();
      int n;
      n = scr1_cosim_get_num_parse_warnings();
      for (int i = 0; i < n; i++) begin
        `uvm_warning({get_type_name(), ".PARSE"},
            $sformatf("cannot parse CSV line: %s",
                      scr1_cosim_get_parse_warning(i)))
      end
      `uvm_info({get_type_name(), ".REF_LOADED"},
          $sformatf("%0d golden commits from %s (parse errors: %0d)",
              scr1_cosim_get_counter(SCR1_COSIM_CNT_CSV_LOADED), cfg.csv_path,
              scr1_cosim_get_counter(SCR1_COSIM_CNT_CSV_PARSE_ERR)), UVM_LOW)
    endfunction : report_csv_load

    // ---- verdict counter sync (C++ engine -> scr1_tb_pkg globals) ----
    protected function void sync_counters();
      g_diff_checked        = scr1_cosim_get_counter(SCR1_COSIM_CNT_DIFF_CHECKED);
      g_diff_matched        = scr1_cosim_get_counter(SCR1_COSIM_CNT_DIFF_MATCHED);
      g_diff_mismatches     = scr1_cosim_get_counter(SCR1_COSIM_CNT_DIFF_MISMATCH);
      g_diff_skipped        = scr1_cosim_get_counter(SCR1_COSIM_CNT_DIFF_SKIPPED);
      g_diff_traps          = scr1_cosim_get_counter(SCR1_COSIM_CNT_DIFF_TRAPS);
      g_csr_diff_checked    = scr1_cosim_get_counter(SCR1_COSIM_CNT_CSR_DIFF_CHK);
      g_csr_diff_mismatches = scr1_cosim_get_counter(SCR1_COSIM_CNT_CSR_DIFF_MM);
    endfunction : sync_counters

    // ---- main comparison (phase A, per DUT commit) -----------------------
    // push model: the C++ engine compares and classifies; this side
    // re-emits the legacy messages from the event bitmask + error queue
    virtual function void write_commit(scr1_commit_tr tr);
      int ev;
      if (!active) return;  // compare disabled (no engine configured)
      ev = scr1_cosim_step(int'(tr.c.trap), tr.c.mcause, tr.c.pc,
                           tr.c.instr, int'(tr.c.rd_wr),
                           int'(tr.c.rd_addr), tr.c.rd_data,
                           int'(tr.c.mem_valid), tr.c.mem_addr,
                           int'(tr.c.csr_w_req),
                           int'(tr.c.csr_addr));
      sync_counters();

      // DUT-only traps: IRQ devices (timer/IPIC/soft) are not modeled by
      // the refs; CSV replay produces no trap records at all
      if (ev & SCR1_COSIM_EV_SKIP_TRAP_IRQ) begin
        `uvm_info({get_type_name(), ".SKIP_TRAP"},
            $sformatf("trap commit skipped (%s): pc=0x%08h mcause=0x%08h",
                      "IRQ, devices not modeled", tr.c.pc, tr.c.mcause),
            UVM_HIGH)
        return;
      end
      if (ev & SCR1_COSIM_EV_SKIP_TRAP_NOSUP) begin
        `uvm_info({get_type_name(), ".SKIP_TRAP"},
            $sformatf("trap commit skipped (%s): pc=0x%08h mcause=0x%08h",
                      "ref model without trap records", tr.c.pc, tr.c.mcause),
            UVM_HIGH)
        return;
      end
      // golden stream ends at the first EXIT_PC commit; post-exit spin
      // (j .) commits until the driver retires the run are benign
      if (ev & SCR1_COSIM_EV_SKIP_EXIT_SPIN) begin
        `uvm_info({get_type_name(), ".EXIT_SPIN"},
            "post-exit spin commit at 0xF8 skipped (golden stream complete)",
            UVM_HIGH)
        return;
      end
      if (ev & SCR1_COSIM_EV_REF_EMPTY) begin
        `uvm_error({get_type_name(), ".REF_EMPTY"},
            $sformatf("reference exhausted, DUT commit has no golden pair: %s",
                      tr.convert2string()))
        return;
      end
      // rd value filters (timing/device dependent sources)
      if (ev & SCR1_COSIM_EV_SKIP_VAL_CTR) begin
        `uvm_info({get_type_name(), ".SKIP_VAL"},
            $sformatf("rd value filter (%s): %s", "counter CSR",
                      tr.convert2string()), UVM_HIGH)
      end
      if (ev & SCR1_COSIM_EV_SKIP_VAL_MMIO) begin
        `uvm_info({get_type_name(), ".SKIP_VAL"},
            $sformatf("rd value filter (%s): %s", "MMIO load",
                      tr.convert2string()), UVM_HIGH)
      end
      if (ev & SCR1_COSIM_EV_MATCHED) begin
        `uvm_info({get_type_name(), ".MATCHED"}, tr.convert2string(), UVM_HIGH)
      end
      report_step_errors(tr);
    endfunction : write_commit

    // ---- error-queue drain (ibex get_cosim_error_str flow): queue holds
    // this commit's CSR_DIFF/MISMATCH strings in emission order; detailed
    // log capped at SCB_MAX_LOG like the legacy engine ----
    protected function void report_step_errors(scr1_commit_tr tr);
      int    n;
      int    kind;
      string s;
      n = scr1_cosim_get_num_errors();
      for (int i = 0; i < n; i++) begin
        kind = scr1_cosim_get_error_kind(i);
        s    = scr1_cosim_get_error(i);
        case (kind)
          SCR1_COSIM_ERR_CSR_DIFF: begin
            if (g_csr_diff_mismatches <= SCB_MAX_LOG) begin
              `uvm_error({get_type_name(), ".CSR_DIFF"},
                  $sformatf("%s | dut: %s", s, tr.convert2string()))
            end else if (g_csr_diff_mismatches == SCB_MAX_LOG + 1) begin
              `uvm_error({get_type_name(), ".CSR_DIFF_LIMIT"},
                  $sformatf({"detailed CSR diff log capped at %0d messages, ",
                             "further mismatches counted only"}, SCB_MAX_LOG))
            end
          end
          SCR1_COSIM_ERR_MISMATCH: begin
            if (g_diff_mismatches <= SCB_MAX_LOG) begin
              `uvm_error({get_type_name(), ".MISMATCH"},
                  $sformatf("%s | dut: %s", s, tr.convert2string()))
            end else if (g_diff_mismatches == SCB_MAX_LOG + 1) begin
              `uvm_error({get_type_name(), ".LOG_LIMIT"},
                  $sformatf({"detailed mismatch log capped at %0d messages, ",
                             "further mismatches counted only"}, SCB_MAX_LOG))
            end
          end
          default: ;  // step() queues no other kinds
        endcase
      end
      if (n > 0) scr1_cosim_clear_errors();
    endfunction : report_step_errors

    // ---- RUN-EXIT CSR CROSS-CHECK (phase B, Spike backend only) ----------
    // Inert without live-CSR golden state (CSV replay): engine reports
    // EXIT_UNSUPPORTED and the skip note stays byte-identical.
    // INCLUDE list and masks of legal WARL/model divergences are pushed
    // from scr1_cfg_pkg via scr1_cosim_cfg.push_cpp_constants
    // (justification comments live there).
    virtual function void on_run_end(scr1_transaction tr);
      int ev;
      if (!active) return;
      ev = scr1_cosim_run_end(tr.id, tr.csr.mstatus, tr.csr.mie, tr.csr.mtvec,
                              tr.csr.mscratch, tr.csr.mepc, tr.csr.mcause);
      sync_counters();
      if (ev & SCR1_COSIM_EV_EXIT_UNSUP) begin
        `uvm_info({get_type_name(), ".CSR_EXIT_DIFF"},
            $sformatf({"run %0d: ref model %s has no CSR read API - ",
                       "exit cross-check skipped"},
                      tr.id, scr1_cosim_model_name()), UVM_HIGH)
      end
      report_run_end_errors();
    endfunction : on_run_end

    // exit-phase queue: complete message strings from the engine
    protected function void report_run_end_errors();
      int    n;
      int    kind;
      string s;
      n = scr1_cosim_get_num_errors();
      for (int i = 0; i < n; i++) begin
        kind = scr1_cosim_get_error_kind(i);
        s    = scr1_cosim_get_error(i);
        case (kind)
          SCR1_COSIM_ERR_EXIT_INFO: begin
            `uvm_info({get_type_name(), ".CSR_EXIT_DIFF"}, s, UVM_LOW)
          end
          SCR1_COSIM_ERR_EXIT_DIFF: begin
            `uvm_error({get_type_name(), ".CSR_EXIT_DIFF"}, s)
          end
          default: ;  // run_end() queues no other kinds
        endcase
      end
      if (n > 0) scr1_cosim_clear_errors();
    endfunction : report_run_end_errors

    virtual function void report_phase(uvm_phase phase);
      super.report_phase(phase);
      if (!active) return;
      sync_counters();
      `uvm_info({get_type_name(), ".SUMMARY"},
          $sformatf({"%s: commits checked %0d | matched %0d | mismatches %0d",
                     " | traps compared %0d | skipped %0d | ref left %0d",
                     " | csr diff checked %0d | csr diff mismatches %0d"},
              scr1_cosim_model_name(), g_diff_checked, g_diff_matched,
              g_diff_mismatches, g_diff_traps, g_diff_skipped,
              scr1_cosim_get_counter(SCR1_COSIM_CNT_REF_LEFT),
              g_csr_diff_checked, g_csr_diff_mismatches),
          UVM_LOW)
    endfunction : report_phase

    // engine cleanup (legacy scr1_ref_spike.final_phase role); syncs
    // the globals once more so any post-report reader stays correct
    virtual function void final_phase(uvm_phase phase);
      if (active) begin
        sync_counters();
        scr1_cosim_fini();
        active = 1'b0;
      end
      super.final_phase(phase);
    endfunction : final_phase

  endclass : scr1_cosim_scoreboard
