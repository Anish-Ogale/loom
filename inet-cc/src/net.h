// Interaction nets in a flat arena, and the reducer that runs them.
#pragma once
#include "ir.h"
#include <array>

// A port is a tag plus an index (or a small number). AUX names a slot in the
// arena; every other tag is the principal port of a node.
//
// Arrays: TREE(even elements, odd elements) down to single elements, which are
// plain numbers. FRESH is a whole subtree nobody has touched: idx elements, all
// as Fill in meta says. GET(value, tree) and SET(new value, tree) walk down with
// the index in meta, lowest bit first. AT(tree, GET or SET) waits for the index.
enum Tag : uint8_t { AUX, NUM, BOX, REF, ERA, PAIR, DUP, OP2, OP1, SWI, TREE, FRESH, GET, SET, AT };

struct Port {
  uint64_t bits = 0;
  Tag tag() const { return Tag(bits & 15); }
  uint32_t idx() const { return bits >> 32; }          // node, slot, net or constant
  uint32_t meta() const { return (bits >> 4) & 0xfffffff; } // operator and width, or switch table
  int64_t num() const { return (int64_t)bits >> 4; }
  static Port make(Tag t, uint32_t idx = 0, uint32_t meta = 0) {
    return {(uint64_t)idx << 32 | (uint64_t)meta << 4 | t};
  }
};

using Node = std::array<Port, 2>; // two auxiliary slots; slot s of node n is 2n+s
using Redex = std::pair<Port, Port>;

struct Net { // template for one definition, with local indices
  std::string name;
  bool trap = false;
  Port root;
  std::vector<Node> nodes;
  std::vector<Redex> redexes;
};

struct Table {
  std::vector<std::pair<int64_t, int>> cases;
  int dflt;
};

struct Book {
  std::vector<Net> nets;
  std::vector<Table> tables;
  std::vector<int64_t> consts; // numbers too big to sit inside a port
  int entry = -1;
};

Book buildNets(const Program &p);
void print(const Book &b, std::ostream &os);

struct Stats {
  uint64_t expand = 0, pair = 0, dup = 0, erase = 0, op = 0, swi = 0, tree = 0;
  uint64_t peakNodes = 0, peakStack = 0;
  uint64_t total() const { return expand + pair + dup + erase + op + swi + tree; }
};
int64_t run(const Book &b, const std::vector<int64_t> &args, uint64_t maxNodes, Stats &st);
