#include "ir.h"
#include <cstdlib>
#include <deque>
#include <iostream>

void fatal(const std::string &msg) {
  std::cerr << "inetcc: error: " << msg << "\n";
  std::exit(1);
}

const char *opcName(Opc op) {
  static const char *n[] = {"add", "sub", "mul", "sdiv", "udiv", "srem", "urem", "and", "or",
                            "xor", "shl", "lshr", "ashr", "eq", "ne", "slt", "sle", "sgt",
                            "sge", "ult", "ule", "ugt", "uge",
                            "feq", "fne", "flt", "fle", "fgt", "fge", "fult", "fule", "fugt", "fuge", "fone", "fueq", "ford", "funo",
                            "smax", "smin", "umax", "umin",
                            "fadd", "fsub", "fmul", "fdiv", "frem", "fpow", "fatan2", "fhypot", "fmin", "fmax", "fcopysign", "fmath", "fclass", "fext", "ftrunc", "ftos", "ftou", "stof", "utof", "index"};
  return n[(int)op];
}

template <class D, class F> static void eachUse(D &d, F f) {
  for (auto &i : d.body)
    for (auto &o : i.in)
      if (!o.isConst) f(o);
  if (d.term.kind == Term::Switch)
    if (!d.term.v.isConst) f(d.term.v);
  for (auto &o : d.term.args)
    if (!o.isConst) f(o);
}

// A jump to a small block, or to one that nobody else uses, is replaced by a copy of
// that block. Only the taken way out of `d` is extended, so nothing runs earlier than before.
void mergeBlocks(Program &p) {
  constexpr size_t small = 12; // instructions worth copying
  auto targets = [](Def &d, auto f) {
    for (Instr &i : d.body)
      if (i.kind == Instr::Call) f(i.callee);
    if (d.term.kind == Term::Jump || d.term.kind == Term::Switch) f(d.term.target);
    for (auto &c : d.term.cases) f(c.second);
  };
  std::vector<int> users(p.defs.size());
  users[p.entry]++;
  for (Def &d : p.defs) targets(d, [&](int t) { users[t]++; });

  for (int k = 0; k < (int)p.defs.size(); k++) {
    Def &d = p.defs[k];
    std::set<int> seen{k}; // so that a loop is not unrolled
    for (;;) {
      if (d.term.kind == Term::Switch && d.term.v.isConst) { // the way is known now
        int to = d.term.target;
        for (size_t i = d.term.cases.size(); i-- > 0;)
          if (d.term.cases[i].first == d.term.v.v) to = d.term.cases[i].second;
        d.term.kind = Term::Jump, d.term.target = to;
        d.term.cases.clear();
      }
      if (d.term.kind != Term::Jump) break;
      const Def &t = p.defs[d.term.target];
      if (t.term.kind == Term::Trap || (t.body.size() > small && users[d.term.target] > 1)) break;
      if (!seen.insert(d.term.target).second) break;
      std::vector<Operand> now(t.nextId, Operand::cst(0)); // its values, as seen in d
      std::vector<bool> isParam(t.nextId);
      for (size_t i = 0; i < t.params.size(); i++) now[t.params[i]] = d.term.args[i], isParam[t.params[i]] = true;
      for (int v = 0; v < t.nextId; v++)
        if (!isParam[v]) {
          now[v] = Operand::val(d.nextId++);
          if (t.trees.count(v)) d.trees.insert(now[v].v);
        }
      auto rename = [&](std::vector<Operand> &os) {
        for (Operand &o : os)
          if (!o.isConst) o = now[o.v];
      };
      for (Instr i : t.body) {
        rename(i.in);
        for (int &v : i.out) v = now[v].v;
        d.body.push_back(std::move(i));
      }
      Term next = t.term;
      if (!next.v.isConst) next.v = now[next.v.v];
      rename(next.args);
      d.term = std::move(next);
    }
  }

  // Leave out the blocks that are not used any more.
  std::vector<int> to(p.defs.size(), -1), order{p.entry};
  to[p.entry] = 0;
  for (size_t i = 0; i < order.size(); i++)
    targets(p.defs[order[i]], [&](int t) {
      if (to[t] < 0) to[t] = order.size(), order.push_back(t);
    });
  std::vector<Def> left;
  for (int k : order) {
    left.push_back(std::move(p.defs[k]));
    targets(left.back(), [&](int &t) { t = to[t]; });
  }
  p.defs = std::move(left);
  p.entry = 0;
}

void linearize(Program &p) {
  for (Def &d : p.defs) {
    int n = d.nextId;
    std::vector<int> uses(n);
    eachUse(d, [&](Operand &o) { uses[o.v]++; });
    // copies[v] are the names handed out to the uses of v, one each.
    std::vector<std::deque<int>> copies(n);
    std::vector<Instr> extra;
    for (int v = 0; v < n; v++) {
      if (uses[v] == 0) {
        extra.push_back({.kind = Instr::Erase, .in = {Operand::val(v)}, .out = {}});
        continue;
      }
      if (uses[v] > 1 && d.trees.count(v)) fatal("internal: @" + d.name + " uses one version of an array twice");
      copies[v].push_back(v);
      while ((int)copies[v].size() < uses[v]) { // N uses -> N-1 dups, balanced
        int x = copies[v].front(), a = d.nextId++, b = d.nextId++;
        copies[v].pop_front();
        extra.push_back({.kind = Instr::Dup, .in = {Operand::val(x)}, .out = {a, b}});
        copies[v].push_back(a);
        copies[v].push_back(b);
      }
    }
    eachUse(d, [&](Operand &o) {
      int v = o.v;
      o.v = copies[v].front();
      copies[v].pop_front();
    });
    d.body.insert(d.body.end(), extra.begin(), extra.end());
  }
}

void verifyLinear(const Program &p) {
  for (const Def &d : p.defs) {
    std::vector<int> defs(d.nextId), uses(d.nextId);
    for (int v : d.params) defs[v]++;
    for (auto &i : d.body)
      for (int v : i.out) defs[v]++;
    eachUse(d, [&](const Operand &o) { uses[o.v]++; });
    for (int v = 0; v < d.nextId; v++)
      if (defs[v] != 1 || uses[v] != 1)
        fatal("internal: @" + d.name + ": %" + std::to_string(v) + " has " + std::to_string(defs[v]) +
              " definitions and " + std::to_string(uses[v]) + " uses, expected 1 and 1");
    auto arity = [&](int t, size_t n) {
      if (p.defs[t].params.size() != n)
        fatal("internal: @" + d.name + " passes " + std::to_string(n) + " arguments to @" + p.defs[t].name);
    };
    for (auto &i : d.body)
      if (i.kind == Instr::Call) arity(i.callee, i.in.size());
    if (d.term.kind == Term::Jump || d.term.kind == Term::Switch) arity(d.term.target, d.term.args.size());
    for (auto &c : d.term.cases) arity(c.second, d.term.args.size());
  }
}

void print(const Program &p, std::ostream &os) {
  auto opnd = [&](const Operand &o) { return (o.isConst ? "" : "%") + std::to_string(o.v); };
  auto list = [&](const std::vector<Operand> &v) {
    std::string s;
    for (auto &o : v) s += (s.empty() ? "" : ", ") + opnd(o);
    return s;
  };
  for (const Def &d : p.defs) {
    os << "@" << d.name << "(";
    for (size_t i = 0; i < d.params.size(); i++) os << (i ? ", %" : "%") << d.params[i];
    os << "):\n";
    for (auto &i : d.body) {
      os << "  ";
      for (size_t k = 0; k < i.out.size(); k++) os << (k ? ", %" : "%") << i.out[k];
      if (!i.out.empty()) os << " = ";
      switch (i.kind) {
      case Instr::Op: os << opcName(i.op) << ".i" << i.width << " " << list(i.in); break;
      case Instr::Call: os << "call @" << p.defs[i.callee].name << "(" << list(i.in) << ")"; break;
      case Instr::Select: os << "select " << list(i.in); break;
      case Instr::Dup: os << "dup " << list(i.in); break;
      case Instr::New:
        os << "new." << i.size << (i.fill == Zeros ? " zeros" : i.fill == Ones ? " ones" : "") << " " << list(i.in);
        break;
      case Instr::Read: os << (i.move ? "move." : "read.") << i.size << (i.levels ? "/" + std::to_string(i.levels) : "") << " " << list(i.in); break;
      case Instr::Write: os << "write." << i.size << (i.levels ? "/" + std::to_string(i.levels) : "") << " " << list(i.in); break;
      case Instr::Erase: os << "erase " << list(i.in); break;
      }
      os << "\n";
    }
    const Term &t = d.term;
    switch (t.kind) {
    case Term::Jump: os << "  jump @" << p.defs[t.target].name << "(" << list(t.args) << ")\n"; break;
    case Term::Return: os << "  return " << list(t.args) << "\n"; break;
    case Term::Trap: os << "  trap\n"; break;
    case Term::Switch:
      os << "  switch " << opnd(t.v) << " {";
      for (auto &c : t.cases) os << c.first << ": @" << p.defs[c.second].name << ", ";
      os << "else: @" << p.defs[t.target].name << "} (" << list(t.args) << ")\n";
    }
    os << "\n";
  }
}
