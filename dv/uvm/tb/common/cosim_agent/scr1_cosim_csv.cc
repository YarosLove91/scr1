// ============================================================
// File    : scr1_cosim_csv.cc
// Author  : M.YarosLove <yoruk91@gmail.com>
// Project : UVM verification environment for the SCR1 core
//           (Verilator-optimized, for the DiveFuzz and DRVFuzz fuzzers)
// ------------------------------------------------------------
// CSV replay backend (grammar: scr1_cosim_csv.h).
// - Parser: strict strtoul, $sscanf-like (hex/dec, ','-separated,
//   trailing whitespace tolerated)
// - Retire record: <pc>,<instr>,<wr>,<rd>,<rd_data>[,<csr_addr>,<csr_wdata>]
// - Trap record:   T,<pc>,<mcause>
// - Comment lines: capability header or phase-B exit-CSR snapshot
// - Unparseable lines -> parse error (first few kept for the SV uvm_warning)
// ============================================================

#include "scr1_cosim_csv.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace scr1_cosim {

namespace {

// Range guards: every architectural field of a golden record is 32-bit
// (RV32), CSR addr is 12-bit. Out-of-range = corrupt golden file and
// MUST fail the parse - silent uint64->uint32 truncation could alias a
// corrupt field onto a valid one (false PASS).
constexpr uint64_t kFieldMax   = 0xFFFFFFFFull;
constexpr uint64_t kCsrAddrMax = 0xFFFull;
constexpr uint64_t kRdAddrMax  = 0x1Full;

// Strict field parse: base 10/16, consumes up to the next ',';
// returns false on empty/garbage content or a wrong terminator
// (trailing whitespace tolerated, matching legacy $sscanf). On
// success `more` reports whether another ','-separated field follows.
bool parse_field(const std::string &line, size_t &pos, int base,
                 uint64_t &out, bool &more) {
  const char *start = line.c_str() + pos;
  char *end = nullptr;
  out = std::strtoull(start, &end, base);
  if (end == start) return false;
  const size_t consumed = static_cast<size_t>(end - start);
  pos += consumed;
  if (pos < line.size() && line[pos] == ',') {
    pos++;
    more = true;
    return true;
  }
  while (pos < line.size() && std::isspace(static_cast<unsigned char>(line[pos]))) {
    pos++;
  }
  more = false;
  return pos == line.size();
}

// "# exit_csr <addr_hex> <val_hex>" -> true with addr/val filled
bool parse_exit_csr(const std::string &line, uint32_t &addr, uint32_t &val) {
  const char *p = line.c_str();
  // skip '#' and the literal token, then two hex numbers
  if (*p != '#') return false;
  while (*p && std::isspace(static_cast<unsigned char>(*p))) p++;
  if (*p == '#') p++;
  while (*p && std::isspace(static_cast<unsigned char>(*p))) p++;
  if (std::strncmp(p, "exit_csr", 8) != 0) return false;
  p += 8;
  char *end = nullptr;
  const unsigned long long a = std::strtoull(p, &end, 16);
  if (end == p) return false;
  p = end;
  const unsigned long long v = std::strtoull(p, &end, 16);
  if (end == p) return false;
  if (a > kCsrAddrMax || v > kFieldMax) return false;  // corrupt snapshot line
  addr = static_cast<uint32_t>(a);
  val  = static_cast<uint32_t>(v);
  return true;
}

}  // namespace

CsvCosim::CsvCosim(const Scr1CosimParams &params, const std::string &path)
    : Scr1CosimBase(params), csv_path_(path) {
  load(path);
}

std::string CsvCosim::model_name() const {
  return Scr1CosimBase::fmt("ref_csv(%s)", csv_path_.c_str());
}

// SCR1-calibrated reset value for an exit CSR that the converter did
// not log (never written by the program). mtvec/mstatus have
// IMPLEMENTATION-DEFINED reset values calibrated on the SV side
// (scr1_cfg_pkg MTVEC_RST_VAL/MSTATUS_RST_VAL, pushed into params);
// the canonical exit-list order is mstatus, mie, mtvec, mscratch,
// mepc, mcause (scr1_cosim_cfg.push_cpp_constants), so index 0 is
// mstatus and index 2 is mtvec. Everything else resets to 0.
uint32_t CsvCosim::calibrated_reset(uint32_t addr) const {
  if (addr == p_.exit_csr_addr[0]) return p_.mstatus_reset;  // mstatus
  if (addr == p_.exit_csr_addr[2]) return p_.mtvec_reset;    // mtvec
  return 0;
}

bool CsvCosim::golden_get_csr(uint32_t addr, uint32_t &val) {
  if (!caps_exit_csr_) return false;
  const auto it = exit_csr_.find(addr);
  if (it != exit_csr_.end()) {
    val = it->second;
    return true;
  }
  val = calibrated_reset(addr);
  return true;
}

void CsvCosim::load(const std::string &path) {
  std::ifstream f(path);
  if (!f) {
    ok_ = false;
    std::fprintf(stderr, "scr1_cosim: cannot open REF_CSV file %s\n",
                 path.c_str());
    return;
  }
  ok_ = true;
  std::string line;
  while (std::getline(f, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    if (line[0] == '#') {
      // capability header: "# scr1_csv_cosim v2 traps=<0|1> exit_csr=<0|1>"
      if (line.find("scr1_csv_cosim") != std::string::npos) {
        if (line.find("traps=1") != std::string::npos) caps_traps_ = true;
        if (line.find("exit_csr=1") != std::string::npos) caps_exit_csr_ = true;
        continue;
      }
      uint32_t addr = 0, val = 0;
      if (parse_exit_csr(line, addr, val)) {
        exit_csr_[addr] = val;
        caps_exit_csr_ = true;  // a snapshot implies phase-B support
      } else if (line.compare(0, 10, "# exit_csr") == 0) {
        // a corrupt snapshot line must not silently degrade into the
        // calibrated-reset fallback (it could mask the corruption as a
        // PASS) - count it like any other parse error
        parse_errors_++;
        if (parse_warnings_.size() < static_cast<size_t>(kMaxParseWarnings)) {
          parse_warnings_.push_back(line);
        }
      }
      continue;  // any other comment is ignored
    }
    GoldenCommit g;
    if (!parse_record(line, g)) {
      parse_errors_++;
      if (parse_warnings_.size() < static_cast<size_t>(kMaxParseWarnings)) {
        parse_warnings_.push_back(line);
      }
      continue;
    }
    q_.push_back(g);
    loaded_++;
  }
}

bool CsvCosim::parse_record(const std::string &line, GoldenCommit &g) {
  // golden trap record: "T,<pc_hex>,<mcause_hex>" (pc = mepc); trailing
  // extra fields are rejected (strict-parse contract, see file header)
  if (line[0] == 'T' && line.size() > 1 && line[1] == ',') {
    size_t pos = 2;
    uint64_t pc = 0, mcause = 0;
    bool more = false;
    if (!parse_field(line, pos, 16, pc, more)) return false;
    if (!parse_field(line, pos, 16, mcause, more)) return false;
    if (more) return false;
    if (pc > kFieldMax || mcause > kFieldMax) return false;
    g = GoldenCommit();
    g.trap   = true;
    g.pc     = static_cast<uint32_t>(pc);
    g.mcause = static_cast<uint32_t>(mcause);
    return true;
  }
  // retire record: pc,instr,wr,rd,rd_data[,csr_addr,csr_wdata]
  size_t pos = 0;
  uint64_t pc = 0, instr = 0, wr = 0, rd = 0, val = 0;
  bool more = false;
  if (!parse_field(line, pos, 16, pc, more) ||
      !parse_field(line, pos, 16, instr, more) ||
      !parse_field(line, pos, 10, wr, more) ||
      !parse_field(line, pos, 10, rd, more) ||
      !parse_field(line, pos, 16, val, more)) {
    return false;
  }
  if (pc > kFieldMax || instr > kFieldMax || wr > 1 ||
      rd > kRdAddrMax || val > kFieldMax) {
    return false;
  }
  g = GoldenCommit();
  g.pc      = static_cast<uint32_t>(pc);
  g.instr   = static_cast<uint32_t>(instr);
  g.rd_wr   = (wr != 0) && (rd != 0);
  g.rd_addr = static_cast<uint32_t>(rd);
  g.rd_data = static_cast<uint32_t>(val);
  // optional CSR sideband (phase A): engine compares presence + address;
  // value is carried but not compared (DUT csr_w_data is the bus OPERAND,
  // golden is the RESULT - see README 2B)
  if (more) {
    uint64_t csr_addr = 0, csr_wdata = 0;
    bool more2 = false;
    if (!parse_field(line, pos, 16, csr_addr, more2)) return false;
    if (!parse_field(line, pos, 16, csr_wdata, more2)) return false;
    if (more2) return false;
    if (csr_addr > kCsrAddrMax || csr_wdata > kFieldMax) return false;
    g.csr_w_req  = true;
    g.csr_addr   = static_cast<uint32_t>(csr_addr);
    g.csr_w_data = static_cast<uint32_t>(csr_wdata);
  }
  return true;
}

bool CsvCosim::golden_next(GoldenCommit &g) {
  if (q_.empty()) return false;
  g = q_.front();
  q_.pop_front();
  return true;
}

}  // namespace scr1_cosim
