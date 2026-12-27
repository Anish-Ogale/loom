#include "net.h"
#include "rules.h"
#include <algorithm>
#include <iostream>
#include <map>

// ---- pass 5: linear IR -> block code ----
namespace {
struct Builder {
  const Program &p;
  Book &book;
  std::map<int64_t, int32_t> known; // constants seen so far
  std::vector<bool> placed;         // blocks whose parameters have registers
  std::vector<int> work;            // of those, the ones still to be built
  int32_t scratch = 0, first = 0;   // `first` and up are free for values

  int32_t constant(int64_t v) {
    auto [it, fresh] = known.try_emplace(v, -1 - (int32_t)book.consts.size());
    if (fresh) book.consts.push_back(v);
    return it->second;
  }
  Code &emit(Code c) {
    book.code.push_back(c);
    return book.code.back();
  }
  void drop(const std::vector<int32_t> &regs) {
    int32_t none = constant(0);
    auto at = [&](size_t i) { return i < regs.size() ? regs[i] : none; };
    for (size_t i = 0; i < regs.size(); i += 3) emit({.act = (uint8_t)Act::Drop, .a = at(i), .b = at(i + 1), .c = at(i + 2)});
  }

  // Give the parameters of a block their registers. Where possible they are the ones
  // that hold the arguments already, so that the first way into the block moves nothing.
  void place(int b, const std::vector<int32_t> &args, uint32_t rets) {
    Block &to = book.blocks[b];
    if (placed[b]) {
      if (to.rets != rets) fatal("internal: @" + to.name + " is used with different numbers of results");
      return;
    }
    placed[b] = true;
    work.push_back(b);
    to.rets = rets;
    std::vector<int32_t> &params = to.params;
    auto taken = [&](int32_t r) { return std::find(params.begin(), params.end(), r) != params.end(); };
    for (int32_t r : args) params.push_back(r < 0 || taken(r) ? -1 : r);
    int32_t next = first;
    for (int32_t &r : params)
      if (r < 0) {
        while (taken(next)) next++;
        r = next;
      }
    for (int32_t r : params) book.registers = std::max<uint32_t>(book.registers, r + 1);
  }

  // Move all arguments at once to the parameters of block `b` and continue there.
  // `rets` hold the wires for its results, if they are not those of this block.
  void go(int b, std::vector<int32_t> args, const std::vector<int32_t> &rets = {}) {
    std::vector<int32_t> params = book.blocks[b].params;
    for (size_t i = 0; i < rets.size(); i++) params.push_back(i), args.push_back(rets[i]);
    std::vector<std::pair<int32_t, int32_t>> todo, order; // to, from
    for (size_t i = 0; i < args.size(); i++)
      if (params[i] != args[i]) todo.push_back({params[i], args[i]});
    while (!todo.empty()) {
      auto free = std::find_if(todo.begin(), todo.end(), [&](auto &m) { // nobody needs what it overwrites
        return std::none_of(todo.begin(), todo.end(), [&](auto &o) { return o.second == m.first; });
      });
      if (free != todo.end()) {
        order.push_back(*free);
        todo.erase(free);
        continue;
      }
      int32_t from = todo[0].second; // a cycle
      order.push_back({scratch, from});
      for (auto &m : todo)
        if (m.second == from) m.second = scratch;
    }
    for (size_t i = 0; i < order.size(); i++) {
      auto [to, from] = order[i];
      bool again = false; // is it read once more before it gets a new value?
      for (size_t j = i + 1; j < order.size() && !again && order[j - 1].first != from; j++) again = order[j].second == from;
      for (size_t j = 0; j < args.size(); j++) again |= args[j] == from && params[j] == from; // it also stays
      emit({.act = (uint8_t)Act::Move, .keep = again, .a = from, .c = to});
    }
    emit({.act = (uint8_t)Act::Goto, .width = !rets.empty(), .x = (uint32_t)b});
  }

  void build(int k) {
    const Def &d = p.defs[k];
    book.blocks[k].start = book.code.size();
    if (d.term.kind == Term::Trap) { // nothing before it can be seen
      emit({.act = (uint8_t)Act::Trap, .x = (uint32_t)k});
      return;
    }
    uint32_t rets = book.blocks[k].rets, ops = 0, dups = 0, erases = 0, switches = d.term.kind == Term::Switch;

    // Copies of a number stay in one register, which is just read several times.
    std::vector<int> same(d.nextId), uses(d.nextId);
    for (int v = 0; v < d.nextId; v++) same[v] = v;
    auto scalarDup = [&](const Instr &i) { return i.kind == Instr::Dup && !i.in[0].isConst && !d.trees.count(i.in[0].v); };
    for (const Instr &i : d.body)
      if (scalarDup(i)) dups++, same[i.out[0]] = same[i.out[1]] = same[i.in[0].v];
    auto count = [&](const Operand &o) { if (!o.isConst) uses[same[o.v]]++; };
    for (const Instr &i : d.body) {
      if (i.kind == Instr::Erase) erases += !d.trees.count(i.in[0].v);
      else if (!scalarDup(i))
        for (auto &o : i.in) count(o);
      ops += i.kind == Instr::Op;
      switches += i.kind == Instr::Select;
    }
    if (d.term.kind == Term::Switch) count(d.term.v);
    for (auto &o : d.term.args) count(o);

    // Compute a value right where the next block wants it, if that is known.
    std::map<int, int32_t> wish;
    std::vector<int> targets;
    if (d.term.kind == Term::Switch)
      for (auto &c : d.term.cases) targets.push_back(c.second);
    if (d.term.kind == Term::Switch || d.term.kind == Term::Jump) targets.push_back(d.term.target);
    for (int t : targets)
      if (placed[t]) {
        for (size_t i = 0; i < d.term.args.size(); i++)
          if (auto &o = d.term.args[i]; !o.isConst) wish.try_emplace(same[o.v], book.blocks[t].params[i]);
        break;
      }

    std::vector<int32_t> reg(d.nextId, -1), unused;
    std::vector<bool> busy;
    auto isBusy = [&](int32_t r) { return r < (int32_t)busy.size() && busy[r]; };
    auto take = [&](int v, int32_t r) {
      if (r >= (int32_t)busy.size()) busy.resize(r + 1);
      busy[r] = true;
      book.registers = std::max<uint32_t>(book.registers, r + 1);
      if (v < 0) return r; // not a value of the program
      reg[v] = r;
      if (!uses[v]) unused.push_back(r), busy[r] = false;
      return r;
    };
    auto define = [&](int v) {
      if (auto w = wish.find(v); w != wish.end() && !isBusy(w->second)) return take(v, w->second);
      auto wanted = [&](int32_t r) { return std::any_of(wish.begin(), wish.end(), [&](auto &w) { return w.second == r; }); };
      int32_t r = first;
      while (isBusy(r) || wanted(r)) r++;
      return take(v, r);
    };
    auto lowest = [&] {
      int32_t r = first;
      while (isBusy(r)) r++;
      return r;
    };
    // The last call need not go through memory: this block continues with it when all else is done.
    const Instr *last = nullptr;
    std::vector<int32_t> lastRets;
    if (d.term.kind == Term::Return)
      for (const Instr &i : d.body)
        if (i.kind == Instr::Call) last = &i;
    std::vector<int32_t> ended; // registers free once the instruction has read its operands
    struct Use {
      int32_t reg;
      bool again;
      int32_t listed() const { return reg * 2 + again; }
    };
    auto use = [&](const Operand &o) -> Use {
      if (o.isConst) return {constant(o.v), false};
      int v = same[o.v];
      bool again = --uses[v] > 0;
      if (!again) ended.push_back(reg[v]);
      return {reg[v], again};
    };
    auto finish = [&] { // the operands are read
      for (int32_t r : ended) busy[r] = false;
      ended.clear();
    };
    auto dropUnused = [&] {
      drop(unused);
      unused.clear();
    };

    for (size_t i = 0; i < d.params.size(); i++) take(d.params[i], book.blocks[k].params[i]);
    dropUnused();
    for (const Instr &i : d.body) {
      if (i.kind == Instr::Erase || scalarDup(i)) continue;
      Code c{.act = 0};
      auto operands = [&](size_t n) {
        int32_t *at[3] = {&c.a, &c.b, &c.c};
        for (size_t j = 0; j < n; j++) {
          Use u = use(i.in[j]);
          *at[j] = u.reg;
          c.keep |= u.again << j;
        }
      };
      // Trees are changed in place, so an undefined one (a constant) first moves to a register.
      auto ownTree = [&] {
        if (c.a >= 0) return;
        int32_t r = lowest();
        emit({.act = (uint8_t)Act::Move, .a = c.a, .c = r});
        c.a = r;
      };
      switch (i.kind) {
      case Instr::Op:
        operands(2);
        finish();
        c.act = (uint8_t)i.op, c.width = i.width, c.c = define(i.out[0]);
        break;
      case Instr::Select:
        operands(3);
        finish();
        c.act = (uint8_t)Act::Select, c.x = define(i.out[0]);
        break;
      case Instr::Call: {
        c.act = (uint8_t)Act::Call, c.a = i.callee, c.x = book.lists.size();
        place(i.callee, std::vector<int32_t>(i.in.size(), -1), i.out.size());
        if (&i == last) { // its arguments stay in their registers until the end of the block
          for (int v : i.out) {
            int32_t r = lowest();
            take(v, r);
            busy[r] = true;
            lastRets.push_back(lowest());
            take(-1, lastRets.back());
            emit({.act = (uint8_t)Act::Wire, .a = r, .b = lastRets.back()});
          }
          for (int32_t r : unused) busy[r] = false;
          dropUnused();
          continue;
        }
        for (auto &o : i.in) book.lists.push_back(use(o).listed());
        finish();
        // All results are written together, so even unused ones need a register of their own.
        std::vector<int32_t> outs;
        for (int v : i.out) {
          outs.push_back(define(v));
          busy[outs.back()] = true;
        }
        for (int32_t r : unused) busy[r] = false;
        book.lists.insert(book.lists.end(), outs.begin(), outs.end());
        break;
      }
      case Instr::New:
        if (i.in.empty()) c.act = (uint8_t)Act::Fresh, c.width = i.fill, c.x = i.size;
        else {
          c.act = (uint8_t)Act::Literal, c.x = book.literals.size();
          book.literals.push_back({});
          for (auto &o : i.in) book.literals.back().push_back(o.v);
        }
        c.c = define(i.out[0]);
        break;
      case Instr::Dup: // a tree: the original stays where it is
        operands(1);
        ownTree();
        ended.clear();
        take(i.out[0], c.a);
        busy[c.a] = true;
        c.act = (uint8_t)Act::Copy, c.c = define(i.out[1]);
        if (!uses[i.out[0]]) busy[c.a] = false;
        break;
      case Instr::Read:
      case Instr::Write: // changed in place, so the new version has the same register
        operands(i.in.size());
        ownTree();
        std::erase(ended, c.a);
        finish();
        take(i.out[i.kind == Instr::Read], c.a);
        busy[c.a] = true;
        c.act = (uint8_t)(i.kind == Instr::Read ? Act::Read : Act::Write), c.x = i.size, c.width = i.levels | (i.move ? Moved : 0);
        if (i.kind == Instr::Read) c.c = define(i.out[0]);
        if (!uses[i.out[i.kind == Instr::Read]]) busy[c.a] = false;
        break;
      default: break;
      }
      emit(c);
      dropUnused();
    }

    const Term &t = d.term;
    if (t.kind == Term::Switch) {
      Use on = use(t.v);
      Table table{{}, (uint32_t)book.lists.size()};
      std::vector<int32_t> args;
      for (auto &o : t.args) {
        Use u = use(o);
        args.push_back(u.reg);
        book.lists.push_back(u.listed());
      }
      bool two = t.cases.size() == 1 && t.cases[0].first == 0;
      size_t at = book.code.size(), id = book.tables.size();
      if (two && at > book.blocks[k].start)
        if (Code &c = book.code.back(); c.c == on.reg && isComparison(c.act)) c.keep |= 128;
      emit({.act = (uint8_t)(two ? Act::Branch : Act::Switch), .keep = on.again, .a = on.reg, .x = (uint32_t)id});
      auto way = [&](int64_t label, int to) {
        place(to, args, rets);
        table.ways.push_back({label, (uint32_t)to, (int32_t)book.code.size()});
        go(to, args);
        if ((int32_t)book.code.size() == table.ways.back().code + 1) { // only the Goto
          book.code.pop_back();
          table.ways.back().code = -1 - to;
        }
      };
      for (auto &c : t.cases) way(c.first, c.second);
      way(0, t.target);
      if (two) book.code[at].b = table.ways[0].code, book.code[at].c = table.ways[1].code;
      book.tables.push_back(std::move(table));
    } else if (t.kind == Term::Jump) {
      std::vector<int32_t> args;
      for (auto &o : t.args) args.push_back(use(o).reg);
      place(t.target, args, rets);
      go(t.target, args);
    } else {
      if (t.args.size() != rets) fatal("internal: @" + d.name + " returns a wrong number of results");
      emit({.act = (uint8_t)(last ? Act::Give : Act::Return), .a = (int32_t)rets, .x = (uint32_t)book.lists.size()});
      for (auto &o : t.args) book.lists.push_back(use(o).listed());
      if (last) {
        std::vector<int32_t> args;
        for (auto &o : last->in) args.push_back(use(o).reg);
        go(last->callee, args, lastRets);
      }
    }
    Block &b = book.blocks[k];
    b.ops = ops, b.dups = dups, b.erases = erases, b.switches = switches;
  }
};
} // namespace

Book buildNets(const Program &p) {
  Book book;
  book.entry = p.entry;
  book.maxRets = 1;
  for (const Def &d : p.defs) {
    book.blocks.push_back({.name = d.name, .params = {}});
    for (const Instr &i : d.body)
      if (i.kind == Instr::Call) book.maxRets = std::max<uint32_t>(book.maxRets, i.out.size());
  }
  Builder b{p, book, {}, std::vector<bool>(p.defs.size()), {}};
  b.scratch = book.maxRets, b.first = b.scratch + 1;
  book.registers = b.first;
  b.place(p.entry, std::vector<int32_t>(p.defs[p.entry].params.size(), -1), 1);
  while (!b.work.empty()) {
    int k = b.work.back();
    b.work.pop_back();
    if (book.blocks[k].frame() > maxFrame) fatal("@" + book.blocks[k].name + " needs too many values at once");
    b.build(k);
  }
  return book;
}

void print(const Book &b, std::ostream &os) {
  auto reg = [&](int32_t r) { return r < 0 ? std::to_string(b.consts[-1 - r]) : "r" + std::to_string(r); };
  auto list = [&](uint32_t at, uint32_t n, bool raw = false) {
    std::string s;
    for (uint32_t i = 0; i < n; i++) s += (i ? ", " : "") + reg(raw ? b.lists[at + i] : b.lists[at + i] >> 1);
    return s;
  };
  std::map<uint32_t, uint32_t> starts;
  for (uint32_t k = 0; k < b.blocks.size(); k++)
    if (b.blocks[k].rets) starts[b.blocks[k].start] = k;
  for (uint32_t at = 0; at < b.code.size(); at++) {
    if (auto s = starts.find(at); s != starts.end()) {
      const Block &k = b.blocks[s->second];
      os << (at ? "\n" : "") << "@" << k.name << "(";
      for (size_t i = 0; i < k.params.size(); i++) os << (i ? ", " : "") << reg(k.params[i]);
      os << "):\n";
    }
    const Code &c = b.code[at];
    os << "  " << at << ": ";
    switch (Act(c.act)) {
    case Act::Move: os << reg(c.c) << " = " << reg(c.a); break;
    case Act::Drop:
      os << "erase";
      for (int32_t r : {c.a, c.b, c.c})
        if (r >= 0) os << " " << reg(r);
      break;
    case Act::Goto: os << "goto @" << b.blocks[c.x].name; break;
    case Act::Branch:
    case Act::Switch:
      os << "switch " << reg(c.a) << " {";
      for (size_t i = 0; i < b.tables[c.x].ways.size(); i++) {
        auto &w = b.tables[c.x].ways[i];
        os << (i + 1 < b.tables[c.x].ways.size() ? std::to_string(w.label) : "else") << ": "
           << (w.code < 0 ? "@" + b.blocks[w.block].name : std::to_string(w.code)) << (i + 1 < b.tables[c.x].ways.size() ? ", " : "}");
      }
      break;
    case Act::Call: {
      const Block &to = b.blocks[c.a];
      os << list(c.x + to.params.size(), to.rets, true) << " = call @" << to.name << "(" << list(c.x, to.params.size()) << ")";
      break;
    }
    case Act::Wire: os << reg(c.a) << ", " << reg(c.b) << " = wire"; break;
    case Act::Give: os << "give " << list(c.x, c.a); break;
    case Act::Return: os << "return " << list(c.x, c.a); break;
    case Act::Trap: os << "trap"; break;
    case Act::Select: os << reg(c.x) << " = select " << reg(c.a) << ", " << reg(c.b) << ", " << reg(c.c); break;
    case Act::Fresh: os << reg(c.c) << " = new." << c.x << (c.width == Zeros ? " zeros" : c.width == Ones ? " ones" : ""); break;
    case Act::Literal:
      os << reg(c.c) << " = new";
      for (int64_t v : b.literals[c.x]) os << " " << v;
      break;
    case Act::Copy: os << reg(c.c) << " = copy " << reg(c.a); break;
    case Act::Read: os << reg(c.c) << (c.width & Moved ? " = move " : " = ") << reg(c.a) << "[" << reg(c.b) << (c.width ? "...]" : "]"); break;
    case Act::Write: os << reg(c.a) << "[" << reg(c.b) << (c.width ? "...] = " : "] = ") << reg(c.c); break;
    default: os << reg(c.c) << " = " << opcName(Opc(c.act)) << ".i" << (int)c.width << " " << reg(c.a) << ", " << reg(c.b);
    }
    os << "\n";
  }
}

namespace {
struct Single : Rules<Single, false> {
  using Rules::Rules;
  void tick() {}
  bool hungry() { return false; }
};
} // namespace

int64_t run(const Book &book, const std::vector<int64_t> &args, uint64_t maxNodes, Stats &st) {
  Memory<Node> nodes(maxNodes);
  Memory<Cell> wires(maxNodes);
  auto m = std::make_unique<Single>(book, nodes, wires);
  Port result = m->start(args);
  while (!m->stack.empty()) m->next();
  return finish(*m, result, std::vector{&m->base()}, st);
}
