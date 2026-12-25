#include "net.h"
#include <iostream>
#include <map>
#include <optional>

static bool fitsInline(int64_t v) { return v >= -(1ll << 59) && v < (1ll << 59); }
static Port inlineNum(int64_t v) { return {(uint64_t)v << 4 | NUM}; }

// ---- pass 5: linear IR -> net templates ----
namespace {
struct Builder {
  Book &book;
  Net &net;
  std::map<int, Port> open; // values whose first end is known

  Port aux(uint32_t n, int s) { return Port::make(AUX, 2 * n + s); }
  uint32_t node() {
    net.nodes.push_back({});
    return net.nodes.size() - 1;
  }
  void link(Port a, Port b) {
    if (a.tag() != AUX && b.tag() != AUX) return net.redexes.push_back({a, b});
    if (a.tag() == AUX) net.nodes[a.idx() / 2][a.idx() % 2] = b;
    if (b.tag() == AUX) net.nodes[b.idx() / 2][b.idx() % 2] = a;
  }
  Port num(int64_t v) {
    if (fitsInline(v)) return inlineNum(v);
    book.consts.push_back(v);
    return Port::make(BOX, book.consts.size() - 1);
  }
  // Attach one end of a value; the second call for the same value joins the wire.
  void end(int id, Port p) {
    auto it = open.find(id);
    if (it == open.end()) {
      open[id] = p;
      return;
    }
    Port q = it->second;
    open.erase(it);
    link(q, p);
  }
  void end(const Operand &o, Port p) {
    if (o.isConst) link(num(o.v), p);
    else end((int)o.v, p);
  }
  // PAIR(x1, PAIR(x2, ... last)); returns the principal port and the last slot.
  template <class V> std::pair<Port, Port> tuple(const std::vector<V> &xs) {
    Port first, last;
    for (size_t i = 0; i < xs.size(); i++) {
      uint32_t n = node();
      Port p = Port::make(PAIR, n);
      if (i) link(last, p);
      else first = p;
      end(xs[i], aux(n, 0));
      last = aux(n, 1);
    }
    return {first, last};
  }
  // Elements at, at+step, ... as a tree; the same split that GET and SET follow.
  Port literal(const std::vector<Operand> &xs, size_t at, size_t step) {
    if (at + step >= xs.size()) return num(xs[at].v);
    uint32_t n = node();
    link(aux(n, 0), literal(xs, at, 2 * step));
    link(aux(n, 1), literal(xs, at + step, 2 * step));
    return Port::make(TREE, n);
  }
  // Start a GET or SET at the root of the tree, once the index is known.
  void access(Tag t, uint32_t n, const Operand &tree, const Operand &index, uint32_t size) {
    if (index.isConst && index.v >= 0 && index.v < size) return end(tree, Port::make(t, n, index.v));
    uint32_t m = node();
    end(tree, aux(m, 0));
    link(aux(m, 1), Port::make(t, n));
    end(index, Port::make(AT, m, size));
  }
  // The switch keeps the argument tuple in slot 0 and faces the condition.
  Port switchNode(Table t, Port args) {
    uint32_t n = node();
    book.tables.push_back(std::move(t));
    link(aux(n, 0), args);
    return Port::make(SWI, n, book.tables.size() - 1);
  }
};
} // namespace

Book buildNets(const Program &p) {
  Book book;
  book.entry = p.entry;
  book.nets.resize(p.defs.size());
  int pick[2] = {-1, -1}; // nets returning the first or second of two values, for select
  auto pickNet = [&](int which) {
    if (pick[which] >= 0) return pick[which];
    Def d;
    d.name = which ? "pick.2" : "pick.1";
    d.params = {0, 1};
    d.nextId = 2;
    d.body.push_back({.kind = Instr::Erase, .in = {Operand::val(1 - which)}, .out = {}});
    d.term.kind = Term::Return;
    d.term.v = Operand::val(which);
    Net n;
    n.name = d.name;
    Builder b{book, n, {}};
    auto [root, ret] = b.tuple(d.params);
    n.root = root;
    b.end(d.body[0].in[0], Port::make(ERA));
    b.end(d.term.v, ret);
    book.nets.push_back(std::move(n));
    return pick[which] = book.nets.size() - 1;
  };

  for (size_t k = 0; k < p.defs.size(); k++) {
    const Def &d = p.defs[k];
    Net net;
    net.name = d.name;
    Builder b{book, net, {}};
    auto [root, ret] = b.tuple(d.params);
    net.root = root;
    for (const Instr &i : d.body) {
      switch (i.kind) {
      case Instr::Op: {
        uint32_t n = b.node();
        b.end(i.in[1], b.aux(n, 0));
        b.end(i.out[0], b.aux(n, 1));
        b.end(i.in[0], Port::make(OP2, n, (uint32_t)i.op << 7 | i.width));
        break;
      }
      case Instr::Call: {
        auto [args, res] = b.tuple(i.in);
        b.end(i.out[0], res);
        b.link(Port::make(REF, i.callee), args);
        break;
      }
      case Instr::Select: {
        auto [args, res] = b.tuple(std::vector<Operand>{i.in[1], i.in[2]});
        b.end(i.out[0], res);
        b.end(i.in[0], b.switchNode({{{0, pickNet(1)}}, pickNet(0)}, args));
        break;
      }
      case Instr::Dup: {
        uint32_t n = b.node();
        b.end(i.out[0], b.aux(n, 0));
        b.end(i.out[1], b.aux(n, 1));
        b.end(i.in[0], Port::make(DUP, n));
        break;
      }
      case Instr::New:
        b.end(i.out[0], i.in.empty() ? Port::make(FRESH, i.size, i.fill) : b.literal(i.in, 0, 1));
        break;
      case Instr::Read: {
        uint32_t n = b.node();
        b.end(i.out[0], b.aux(n, 0));
        b.end(i.out[1], b.aux(n, 1));
        b.access(GET, n, i.in[0], i.in[1], i.size);
        break;
      }
      case Instr::Write: {
        uint32_t n = b.node();
        b.end(i.in[2], b.aux(n, 0));
        b.end(i.out[0], b.aux(n, 1));
        b.access(SET, n, i.in[0], i.in[1], i.size);
        break;
      }
      case Instr::Erase: b.end(i.in[0], Port::make(ERA)); break;
      }
    }
    const Term &t = d.term;
    switch (t.kind) {
    case Term::Return: b.end(t.v, ret); break;
    case Term::Trap: net.trap = true; break;
    case Term::Jump: {
      auto [args, last] = b.tuple(t.args);
      b.link(last, ret);
      b.link(Port::make(REF, t.target), args);
      break;
    }
    case Term::Switch: {
      auto [args, last] = b.tuple(t.args);
      b.link(last, ret);
      b.end(t.v, b.switchNode({t.cases, t.target}, args));
      break;
    }
    }
    if (!b.open.empty()) fatal("internal: @" + d.name + " has a wire with a loose end");
    book.nets[k] = std::move(net);
  }
  return book;
}

void print(const Book &b, std::ostream &os) {
  for (const Net &n : b.nets) {
    std::map<uint32_t, int> names;
    auto wire = [&](uint32_t here, uint32_t there) {
      auto it = names.try_emplace(std::min(here, there), names.size()).first;
      return "w" + std::to_string(it->second);
    };
    auto show = [&](auto &self, Port p) -> std::string {
      auto slot = [&](int s) {
        uint32_t here = 2 * p.idx() + s;
        Port q = n.nodes[p.idx()][s];
        return q.tag() == AUX ? wire(here, q.idx()) : self(self, q);
      };
      switch (p.tag()) {
      case NUM: return std::to_string(p.num());
      case BOX: return std::to_string(b.consts[p.idx()]);
      case REF: return "@" + b.nets[p.idx()].name;
      case ERA: return "*";
      case PAIR: return "(" + slot(0) + " " + slot(1) + ")";
      case DUP: return "{" + slot(0) + " " + slot(1) + "}";
      case OP2:
        return "$" + std::string(opcName(Opc(p.meta() >> 7))) + ".i" + std::to_string(p.meta() & 127) + "(" +
               slot(0) + " " + slot(1) + ")";
      case SWI: {
        const Table &t = b.tables[p.meta()];
        std::string s = "?{";
        for (auto &c : t.cases) s += std::to_string(c.first) + ":@" + b.nets[c.second].name + " ";
        return s + "else:@" + b.nets[t.dflt].name + "}" + slot(0);
      }
      case TREE: return "[" + slot(0) + " " + slot(1) + "]";
      case FRESH: return "new" + std::to_string(p.idx()) + (p.meta() == Zeros ? ":0" : p.meta() == Ones ? ":-1" : "");
      case GET: case SET:
        return (p.tag() == GET ? "get." : "set.") + std::to_string(p.meta()) + "(" + slot(0) + " " + slot(1) + ")";
      case AT: return "at" + std::to_string(p.meta()) + "(" + slot(0) + " " + slot(1) + ")";
      default: return "<?>";
      }
    };
    os << "@" << n.name << " = ";
    if (n.trap) {
      os << "trap\n\n";
      continue;
    }
    os << show(show, n.root) << "\n";
    for (auto &r : n.redexes) os << "  & " << show(show, r.first) << " ~ " << show(show, r.second) << "\n";
    os << "\n";
  }
}

// ---- runtime ----
namespace {
int64_t evalOp(Opc op, unsigned w, int64_t a, int64_t b) {
  uint64_t x = zeroExt(a, w), y = zeroExt(b, w);
  auto flag = [](bool v) -> int64_t { return v ? -1 : 0; };
  switch (op) {
  case Opc::Add: return canon(x + y, w);
  case Opc::Sub: return canon(x - y, w);
  case Opc::Mul: return canon(x * y, w);
  case Opc::SDiv:
  case Opc::SRem:
    if (!b) fatal("division by zero");
    if (b == -1) return op == Opc::SDiv ? canon(0 - x, w) : 0;
    return canon(op == Opc::SDiv ? a / b : a % b, w);
  case Opc::UDiv:
  case Opc::URem:
    if (!y) fatal("division by zero");
    return canon(op == Opc::UDiv ? x / y : x % y, w);
  case Opc::And: return canon(x & y, w);
  case Opc::Or: return canon(x | y, w);
  case Opc::Xor: return canon(x ^ y, w);
  // Shifting by the width or more is undefined in C++; we give 0.
  case Opc::Shl: return y >= w ? 0 : canon(x << y, w);
  case Opc::LShr: return y >= w ? 0 : canon(x >> y, w);
  case Opc::AShr: return y >= w ? 0 : canon(a >> y, w);
  case Opc::Eq: return flag(a == b);
  case Opc::Ne: return flag(a != b);
  case Opc::SLt: return flag(a < b);
  case Opc::SLe: return flag(a <= b);
  case Opc::SGt: return flag(a > b);
  case Opc::SGe: return flag(a >= b);
  case Opc::ULt: return flag(x < y);
  case Opc::ULe: return flag(x <= y);
  case Opc::UGt: return flag(x > y);
  case Opc::UGe: return flag(x >= y);
  case Opc::SMax: return a > b ? a : b;
  case Opc::SMin: return a < b ? a : b;
  case Opc::UMax: return x > y ? a : b;
  case Opc::UMin: return x < y ? a : b;
  }
  fatal("internal: bad operator");
}

struct Machine {
  const Book &book;
  uint64_t maxNodes;
  Stats &st;
  std::vector<Node> arena;
  std::vector<uint32_t> freeList;
  std::vector<Redex> stack; // last in, first out: depth-first keeps memory small
  std::vector<uint32_t> remap;

  uint32_t alloc() {
    if (!freeList.empty()) {
      uint32_t n = freeList.back();
      freeList.pop_back();
      return n;
    }
    if (arena.size() >= maxNodes)
      fatal("out of nodes (" + std::to_string(maxNodes) + "); raise --max-nodes if this is expected");
    arena.push_back({});
    return arena.size() - 1;
  }
  void release(uint32_t n) { freeList.push_back(n); }
  Port &slot(uint32_t s) { return arena[s / 2][s % 2]; }

  void link(Port a, Port b) {
    if (a.tag() != AUX && b.tag() != AUX) {
      stack.push_back({a, b});
      return;
    }
    if (a.tag() == AUX) slot(a.idx()) = b;
    if (b.tag() == AUX) slot(b.idx()) = a;
  }

  Port makeNum(int64_t v) {
    if (fitsInline(v)) return inlineNum(v);
    uint32_t n = alloc();
    arena[n][0].bits = (uint64_t)v;
    return Port::make(BOX, n);
  }
  int64_t takeNum(Port p) {
    if (p.tag() == NUM) return p.num();
    int64_t v = (int64_t)arena[p.idx()][0].bits;
    release(p.idx());
    return v;
  }

  void expand(uint32_t id, Port args) {
    const Net &net = book.nets[id];
    if (net.trap) fatal("reached code that C++ marks unreachable (in " + net.name + ")");
    remap.resize(net.nodes.size());
    for (auto &r : remap) r = alloc();
    auto move = [&](Port p) -> Port {
      switch (p.tag()) {
      case NUM: case REF: case ERA: case FRESH: return p;
      case BOX: return makeNum(book.consts[p.idx()]);
      case AUX: return Port::make(AUX, 2 * remap[p.idx() / 2] + p.idx() % 2);
      default: return Port::make(p.tag(), remap[p.idx()], p.meta());
      }
    };
    for (size_t i = 0; i < net.nodes.size(); i++)
      for (int s = 0; s < 2; s++) {
        Port q = move(net.nodes[i][s]); // may grow the arena
        arena[remap[i]][s] = q;
      }
    for (auto &r : net.redexes) {
      Port a = move(r.first), b = move(r.second);
      stack.push_back({a, b});
    }
    link(move(net.root), args);
  }

  // GET or SET (b) meets a subtree or an untouched element (a).
  void walk(Port a, Port b) {
    uint32_t n = b.idx();
    if (a.tag() == FRESH && a.idx() == 1) {
      if (b.tag() == SET) return store(n);
      if (a.meta() == Unset) fatal("an array element is read before it is written");
      link(arena[n][0], inlineNum(a.meta() == Ones ? -1 : 0));
      link(arena[n][1], a);
      return release(n);
    }
    if (a.tag() == FRESH) { // build only the branch we walk through
      uint32_t t = alloc();
      arena[t] = {Port::make(FRESH, (a.idx() + 1) / 2, a.meta()), Port::make(FRESH, a.idx() / 2, a.meta())};
      a = Port::make(TREE, t);
    }
    // Give the tree back now, with its child connected to where the access ends.
    uint32_t t = a.idx(), s = b.meta() & 1;
    Port child = arena[t][s], out = arena[n][1];
    arena[t][s] = Port::make(AUX, 2 * n + 1);
    arena[n][1] = Port::make(AUX, 2 * t + s);
    link(out, a);
    link(Port::make(b.tag(), n, b.meta() >> 1), child);
  }
  void store(uint32_t n) {
    Port v = arena[n][0], out = arena[n][1];
    release(n);
    link(out, v);
  }

  void step(Port a, Port b) {
    if (a.tag() > b.tag()) std::swap(a, b);
    uint32_t n = b.idx();
    if (a.tag() == NUM || a.tag() == BOX) {
      switch (b.tag()) {
      case ERA:
        st.erase++;
        takeNum(a);
        return;
      case DUP: {
        st.dup++;
        int64_t v = takeNum(a);
        link(arena[n][0], makeNum(v));
        link(arena[n][1], makeNum(v));
        release(n);
        return;
      }
      case OP2: { // left operand arrived; turn to face the right one
        st.op++;
        Port rhs = arena[n][0];
        arena[n][0] = a;
        link(Port::make(OP1, n, b.meta()), rhs);
        return;
      }
      case OP1: {
        st.op++;
        int64_t y = takeNum(a), x = takeNum(arena[n][0]);
        Port out = arena[n][1];
        release(n);
        link(out, makeNum(evalOp(Opc(b.meta() >> 7), b.meta() & 127, x, y)));
        return;
      }
      case SWI: {
        st.swi++;
        int64_t v = takeNum(a);
        const Table &t = book.tables[b.meta()];
        int to = t.dflt;
        for (auto &c : t.cases)
          if (c.first == v) {
            to = c.second;
            break;
          }
        Port args = arena[n][0];
        release(n);
        link(Port::make(REF, to), args);
        return;
      }
      case GET: { // the element stays in the tree, so copy it
        st.tree++;
        int64_t v = takeNum(a);
        link(arena[n][0], makeNum(v));
        link(arena[n][1], makeNum(v));
        release(n);
        return;
      }
      case SET:
        st.tree++;
        takeNum(a);
        return store(n);
      case AT: {
        st.tree++;
        int64_t i = takeNum(a);
        if (i < 0 || i >= b.meta())
          fatal("array index " + std::to_string(i) + " is out of range for " + std::to_string(b.meta()) + " elements");
        Port tree = arena[n][0], to = arena[n][1];
        release(n);
        link(Port::make(to.tag(), to.idx(), i), tree);
        return;
      }
      default: break;
      }
    } else if ((a.tag() == TREE || a.tag() == FRESH) && (b.tag() == GET || b.tag() == SET)) {
      st.tree++;
      return walk(a, b);
    } else if (a.tag() == ERA && b.tag() == FRESH) {
      st.erase++;
      return;
    } else if (a.tag() == ERA && b.tag() == TREE) {
      st.erase++;
      link(a, arena[n][0]);
      link(a, arena[n][1]);
      return release(n);
    } else if (a.tag() == REF && b.tag() == PAIR) {
      st.expand++;
      return expand(a.idx(), b);
    } else if (a.tag() == PAIR && b.tag() == PAIR) {
      st.pair++;
      uint32_t m = a.idx();
      // Read the second slots only after the first link: it may rewrite them.
      link(arena[m][0], arena[n][0]);
      link(arena[m][1], arena[n][1]);
      release(m);
      release(n);
      return;
    }
    fatal("internal: no rule for tags " + std::to_string(a.tag()) + " and " + std::to_string(b.tag()));
  }
};
} // namespace

int64_t run(const Book &b, const std::vector<int64_t> &args, uint64_t maxNodes, Stats &st) {
  Machine m{b, maxNodes, st, {}, {}, {}, {}};
  uint32_t rootNode = m.alloc(); // slot 0 receives the result
  Port last = Port::make(AUX, 2 * rootNode);
  std::vector<int64_t> xs = args;
  if (xs.empty()) xs.push_back(0);
  for (size_t i = xs.size(); i-- > 0;) {
    uint32_t n = m.alloc();
    Port v = m.makeNum(xs[i]);
    m.link(Port::make(AUX, 2 * n), v);
    m.link(Port::make(AUX, 2 * n + 1), last);
    last = Port::make(PAIR, n);
  }
  m.link(Port::make(REF, b.entry), last);
  while (!m.stack.empty()) {
    st.peakStack = std::max<uint64_t>(st.peakStack, m.stack.size());
    auto [x, y] = m.stack.back();
    m.stack.pop_back();
    m.step(x, y);
  }
  st.peakNodes = m.arena.size();
  Port r = m.arena[rootNode][0];
  if (r.tag() != NUM && r.tag() != BOX) fatal("internal: the net stopped without a result");
  int64_t v = m.takeNum(r);
  // Everything except the root must have been consumed.
  if (m.freeList.size() + 1 != m.arena.size()) fatal("internal: the net leaked nodes");
  return v;
}
