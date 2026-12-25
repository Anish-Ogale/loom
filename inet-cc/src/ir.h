// Closed block IR: every block is a function that sees only its parameters.
// linearize() then makes every value have exactly one definition and one use,
// which is what lets net.cpp turn each value into a single wire.
#pragma once
#include <cstdint>
#include <iosfwd>
#include <set>
#include <string>
#include <utility>
#include <vector>

[[noreturn]] void fatal(const std::string &msg);

// Integers of width w are always kept sign-extended to 64 bits. An i1 "true"
// is therefore -1, and sext is a no-op.
inline int64_t canon(uint64_t v, unsigned w) {
  return w >= 64 ? (int64_t)v : (int64_t)(v << (64 - w)) >> (64 - w);
}
inline uint64_t zeroExt(int64_t v, unsigned w) {
  return w >= 64 ? (uint64_t)v : (uint64_t)v & ((1ull << w) - 1);
}

enum class Opc : uint8_t {
  Add, Sub, Mul, SDiv, UDiv, SRem, URem, And, Or, Xor, Shl, LShr, AShr,
  Eq, Ne, SLt, SLe, SGt, SGe, ULt, ULe, UGt, UGe, SMax, SMin, UMax, UMin,
};
const char *opcName(Opc op);

struct Operand {
  bool isConst;
  int64_t v; // the constant, or a value id
  static Operand val(int id) { return {false, id}; }
  static Operand cst(int64_t c) { return {true, c}; }
};

enum Fill : uint8_t { Unset, Zeros, Ones }; // Ones: every element is -1

struct Instr {
  // New: a tree from constants `in`, or filled as `fill` says.
  // Read: tree, index -> value, tree.  Write: tree, index, value -> tree.
  enum Kind { Op, Call, Select, Dup, Erase, New, Read, Write } kind;
  Opc op{};
  unsigned width = 0; // operand width, for Op
  int callee = -1;    // for Call
  uint32_t size = 0;  // number of elements, for New, Read and Write
  Fill fill = Unset;  // for New
  std::vector<Operand> in;
  std::vector<int> out;
};

struct Term {
  enum Kind { Jump, Switch, Return, Trap } kind = Trap;
  Operand v{true, 0};        // condition (Switch) or result (Return)
  std::vector<Operand> args; // Jump, Switch
  std::vector<std::pair<int64_t, int>> cases;
  int target = -1; // Jump target, or Switch default
};

struct Def {
  std::string name;
  std::vector<int> params;
  std::vector<Instr> body;
  Term term;
  std::set<int> trees; // values that are arrays; these must never be duplicated
  int nextId = 0;
};

struct Program {
  std::vector<Def> defs;
  int entry = -1;
  std::vector<unsigned> argWidths;
  unsigned retWidth = 0; // 0 means void
};

void linearize(Program &p);    // insert Dup / Erase
void verifyLinear(const Program &p); // fatal() unless every wire is one-to-one
void print(const Program &p, std::ostream &os);
