// Interaction nets as compact block code, and the reducers that run them.
#pragma once
#include "ir.h"
#include <array>

// A port is a tag plus an index (or a small number). AUX names a wire; every
// other tag is the principal port of a node.
//
// Arrays: TREE has 8 parts; element i is in part i % 8, and there at i / 8, and so on down
// to single elements, which are plain numbers. FRESH is a whole subtree nobody has touched:
// idx elements, all as Fill in meta says; an unset one grows to any size. A number also
// stands for a subtree where only element 0 was written. GET(value, tree, path) and
// SET(new value, tree, path) wait for a subtree; path is the rest of the index. If meta is not
// 0, the value is itself a tree: the branch that many levels down (see `Levels`).
// AT(tree, GET or SET) waits for the index.
//
// CALL and SWI hold the arguments of a block and the wires for its results, side
// by side. CALL can run at once, unless it paused for a value; SWI (its table is in meta) first waits for the condition.
// OP2(right operand, out) waits for the left operand, OP1(left operand, out) for
// the right one, SEL(if true, if false, out) for the condition.
enum Tag : uint8_t { AUX, NUM, BOX, ERA, DUP, OP2, OP1, SWI, SEL, TREE, FRESH, GET, SET, AT, CALL };

struct Port {
  uint64_t bits = 0;
  Tag tag() const { return Tag(bits & 15); }
  uint32_t idx() const { return bits >> 32; }          // node or wire
  uint32_t meta() const { return (bits >> 4) & 0xfffffff; } // operator and width, table, block or path
  int64_t num() const { return (int64_t)bits >> 4; }
  static Port make(Tag t, uint32_t idx = 0, uint32_t meta = 0) {
    return {(uint64_t)idx << 32 | (uint64_t)meta << 4 | t};
  }
};

using Node = std::array<Port, 2>; // larger nodes take 2, 4, 8, ... of these in a row
using Redex = std::pair<Port, Port>;

// A block runs as one step: everything in it whose inputs are plain numbers is
// computed on registers and never becomes a node. Only what must wait for a value
// that is not there yet (the result of a call, say) is written out as nodes, one
// for each operation, so nothing waits for an input it does not need.
//
// A register operand is an index; negative ones are the program's constants.
// Bits 0, 1 and 2 of `keep` say that the register in a, b or c is used again later.
enum class Act : uint8_t {
  // First all of Opc, as c = a op b. Then:
  Move = (int)Opc::Index + 1, // c = a
  Drop,    // erase a, b and c
  Goto,    // continue with block x; width is 1 if that is a call
  Branch,  // table x, on a: the way b if a is 0, else c (see Way::code)
  Switch,  // table x, on a
  Call,    // block a; list at x: arguments, then the registers for the results
  Wire,    // a and b = the two ends of a new wire
  Give,    // send the a results in the list at x to the caller
  Return,  // the same, and this was all
  Trap,
  Select,  // x = a ? b : c
  Fresh,   // c = an untouched tree of x elements, filled as in width
  Literal, // c = tree of the numbers in literals[x]
  Copy,    // c = copy of tree a
  Read,    // c = a[b], x elements; the tree stays in a. In width: see Levels
  Write,   // a[b] = c, x elements
};

enum Levels : uint8_t { Element = 0, Moved = 64 }; // or how many levels down; Moved: leave nothing behind

struct Code {
  uint8_t act; // Opc or Act
  uint8_t width = 0;
  uint8_t keep = 0; // on a comparison, bit 7: a Branch on the outcome follows
  int32_t a = 0, b = 0, c = 0;
  uint32_t x = 0;
};

struct Block {
  std::string name;
  uint32_t start = 0; // first instruction
  uint32_t rets = 0;  // number of results
  std::vector<int32_t> params; // the registers that receive the arguments
  uint32_t ops = 0, dups = 0, erases = 0, switches = 0; // interactions in one run, trees aside
  uint32_t frame() const { return params.size() + rets; }
};

struct Table {
  struct Way {
    int64_t label;
    uint32_t block;
    int32_t code; // instructions that move the arguments and go to the block, or -1-block if there is nothing to move
  };
  std::vector<Way> ways; // the last one is the default
  uint32_t args;         // list of the arguments, for when the condition is not there yet
  const Way &pick(int64_t v) const {
    size_t i = 0;
    while (i + 1 < ways.size() && ways[i].label != v) i++;
    return ways[i];
  }
};

struct Book {
  std::vector<Block> blocks;
  std::vector<Code> code;
  std::vector<int32_t> lists; // register * 2 + 1 if used again later
  std::vector<Table> tables;
  std::vector<int64_t> consts; // constant k is register -1-k
  std::vector<std::vector<int64_t>> literals;
  // Registers 0 ... maxRets-1 hold the wires for the results of the running function.
  uint32_t maxRets = 0, registers = 0;
  int entry = -1;
};

Book buildNets(const Program &p);
void print(const Book &b, std::ostream &os);

struct Stats {
  uint64_t expand = 0, dup = 0, erase = 0, op = 0, swi = 0, tree = 0;
  uint64_t peakNodes = 0, peakStack = 0;
  uint64_t total() const { return expand + dup + erase + op + swi + tree; }
};
int64_t run(const Book &b, const std::vector<int64_t> &args, uint64_t maxNodes, Stats &st);
// The same with several threads (parallel.cpp). Interaction counts do not depend on it.
int64_t runParallel(const Book &b, const std::vector<int64_t> &args, uint64_t maxNodes, unsigned threads, Stats &st);
