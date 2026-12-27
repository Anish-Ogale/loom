// The rules of the net, and the memory they work on. net.cpp runs them on one
// thread, parallel.cpp on several.
//
// A node belongs to whoever holds the port that names it, so its slots need no
// synchronization. The only thing two threads can reach at once is a wire. Each
// wire is one shared cell, and AUX names that cell: the first end to be linked
// leaves its partner there with an atomic swap, the second finds it.
#pragma once
#include "net.h"
#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <sys/mman.h>

[[noreturn]] inline void stop(const std::string &msg) { // other threads may still be running
  static std::mutex once;
  once.lock();
  std::cerr << "inetcc: error: " << msg << std::endl;
  std::_Exit(1);
}

// T is float or double, and the operands are the bits of one, except where noted.
template <class T> int64_t evalFloat(Opc op, int64_t a, int64_t b) {
  using Bits = std::conditional_t<sizeof(T) == 4, int32_t, int64_t>;
  T x = std::bit_cast<T>((Bits)a), y = std::bit_cast<T>((Bits)b);
  auto bits = [](auto v) -> int64_t {
    if constexpr (sizeof v == 4) return std::bit_cast<int32_t>(v);
    else return std::bit_cast<int64_t>(v);
  };
  auto flag = [](bool v) -> int64_t { return -(int64_t)v; };
  auto inside = [&](T low, T high) { // written so that it also refuses NaN
    if (T t = std::trunc(x); !(t >= low && t < high))
      stop("the floating point number " + std::to_string(x) + " does not fit in an integer of " + std::to_string(b) + " bits");
  };
  switch (op) {
  case Opc::FAdd: return bits(x + y);
  case Opc::FSub: return bits(x - y);
  case Opc::FMul: return bits(x * y);
  case Opc::FDiv: return bits(x / y);
  case Opc::FRem: return bits(std::fmod(x, y));
  case Opc::FPow: return bits(std::pow(x, y));
  case Opc::FAtan2: return bits(std::atan2(x, y));
  case Opc::FHypot: return bits(std::hypot(x, y));
  case Opc::FMin: return bits(std::fmin(x, y));
  case Opc::FMax: return bits(std::fmax(x, y));
  case Opc::FCopySign: return bits(std::copysign(x, y));
  case Opc::FEq: return flag(x == y);
  case Opc::FNe: return flag(x != y);
  case Opc::FLt: return flag(x < y);
  case Opc::FLe: return flag(x <= y);
  case Opc::FGt: return flag(x > y);
  case Opc::FGe: return flag(x >= y);
  case Opc::FULt: return flag(!(x >= y));
  case Opc::FULe: return flag(!(x > y));
  case Opc::FUGt: return flag(!(x <= y));
  case Opc::FUGe: return flag(!(x < y));
  case Opc::FONe: return flag(x < y || x > y);
  case Opc::FUEq: return flag(!(x < y || x > y));
  case Opc::FOrd: return flag(x == x && y == y);
  case Opc::FUno: return flag(x != x || y != y);
  case Opc::FMath:
    switch ((MathFn)b) {
#define F(name) case MathFn::name: return bits(std::name(x));
      INET_MATH(F)
#undef F
    }
    break;
  case Opc::FClass: { // signaling NaN, quiet NaN, -inf, -normal, -subnormal, -0, +0, and so on up
    int k = 0;
    if (x != x) k = (a >> (sizeof(T) == 4 ? 22 : 51)) & 1;
    else {
      int size = std::isinf(x) ? 3 : x == 0 ? 0 : std::isnormal(x) ? 2 : 1;
      k = std::signbit(x) ? 5 - size : 6 + size;
    }
    return flag(b >> k & 1);
  }
  case Opc::FExt: return bits((double)x);
  case Opc::FTrunc: return bits((float)x);
  case Opc::FToS: inside(-std::ldexp((T)1, b - 1), std::ldexp((T)1, b - 1)); return (int64_t)x;
  case Opc::FToU: inside(0, std::ldexp((T)1, b)); return canon((uint64_t)x, b);
  case Opc::SToF: return bits((T)a);
  case Opc::UToF: return bits((T)(uint64_t)a);
  default: stop("internal: bad operator");
  }
  stop("internal: bad math function");
}

inline int64_t evalOp(Opc op, unsigned w, int64_t a, int64_t b) {
  uint64_t x = zeroExt(a, w), y = zeroExt(b, w);
  auto flag = [](bool v) -> int64_t { return -(int64_t)v; };
  switch (op) {
  case Opc::Add: return canon(x + y, w);
  case Opc::Sub: return canon(x - y, w);
  case Opc::Mul: return canon(x * y, w);
  case Opc::SDiv:
  case Opc::SRem:
    if (!b) stop("division by zero");
    if (b == -1) return op == Opc::SDiv ? canon(0 - x, w) : 0;
    return canon(op == Opc::SDiv ? a / b : a % b, w);
  case Opc::UDiv:
  case Opc::URem:
    if (!y) stop("division by zero");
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
  case Opc::Index:
    if (x >= y) stop("index " + std::to_string(a) + " is out of range for size " + std::to_string(y));
    return a;
  default: return w == 32 ? evalFloat<float>(op, a, b) : evalFloat<double>(op, a, b);
  }
  stop("internal: bad operator");
}

// Memory that all threads allocate from, in batches. A piece of kind k is 2^k items in a row.
constexpr unsigned kinds = 12;
constexpr uint32_t maxFrame = 2u << (kinds - 1); // values a block can receive
constexpr uint32_t batch(unsigned k) { return std::max(1024u >> k, 4u); }

template <class T> struct Memory {
  T *at;
  uint64_t limit;
  std::atomic<uint64_t> used{0};
  std::mutex lock;
  std::vector<std::vector<uint32_t>> spare[kinds]; // batches that some thread had left over
  explicit Memory(uint64_t n) : limit(std::min<uint64_t>(n, UINT32_MAX)) {
    void *p = mmap(nullptr, limit * sizeof(T), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) fatal("cannot reserve memory for the net; try a smaller --max-nodes");
    at = (T *)p;
  }
  ~Memory() { munmap((void *)at, limit * sizeof(T)); }
};
template <class T> struct Local { // one thread's share of it
  Memory<T> &all;
  T *const at;
  int64_t live = 0; // items allocated minus released; adds up over all threads
  struct Free {
    uint32_t count = 0;
    uint32_t at[4 * batch(0)];
  };
  Free free[kinds];
  explicit Local(Memory<T> &m) : all(m), at(m.at) {}
  uint32_t alloc(unsigned k = 0) {
    Free &f = free[k];
    if (__builtin_expect(f.count == 0, 0)) refill(k);
    live += 1 << k;
    return f.at[--f.count];
  }
  void release(uint32_t n, unsigned k = 0) {
    Free &f = free[k];
    live -= 1 << k;
    f.at[f.count++] = n;
    if (__builtin_expect(f.count == 4 * batch(k), 0)) spill(k);
  }
  __attribute__((noinline)) void spill(unsigned k) {
    Free &f = free[k];
    f.count -= 2 * batch(k);
    std::vector<uint32_t> give(f.at + f.count, f.at + f.count + 2 * batch(k));
    std::lock_guard g(all.lock);
    all.spare[k].push_back(std::move(give));
  }
  __attribute__((noinline)) void refill(unsigned k) {
    Free &f = free[k];
    {
      std::lock_guard g(all.lock);
      if (!all.spare[k].empty()) {
        for (uint32_t n : all.spare[k].back()) f.at[f.count++] = n;
        all.spare[k].pop_back();
        return;
      }
    }
    uint64_t from = all.used.fetch_add((uint64_t)batch(k) << k);
    uint64_t fit = from < all.limit ? (all.limit - from) >> k : 0;
    if (!fit) stop("out of nodes (" + std::to_string(all.limit) + "); raise --max-nodes if this is expected");
    for (uint32_t i = std::min<uint64_t>(batch(k), fit); i-- > 0;) f.at[f.count++] = from + ((uint64_t)i << k);
  }
};

using Cell = std::atomic<uint64_t>;
constexpr uint64_t emptyCell = 15; // no port has this tag
constexpr uint32_t maxAhead = 64;  // see pause()

// A tree node has 8 parts: an access to n elements takes log8(n) steps. With 2 parts
// sorting took 1.7 times as long; 16 gained little more and make small arrays larger.
constexpr uint32_t treeBits = 3, ways = 1 << treeBits, treeKind = treeBits - 1;

struct Reg {
  int64_t v;       // the number, or
  int64_t waiting; // if this is set, the bits of a port: a wire or a tree
};

// Memory that only one thread writes, on cache lines of its own; next to another
// thread's data it would make both slow.
template <class T> struct Own {
  T *at;
  explicit Own(size_t n) : at((T *)std::aligned_alloc(128, (n * sizeof(T) + 255) / 128 * 128)) { std::uninitialized_value_construct_n(at, n); }
  ~Own() { std::free(at); }
  Own(const Own &) = delete;
};

// `Self` provides tick(), called between two blocks, and hungry(): is a thread out of
// work? `shared`: several threads run on this memory.
template <class Self, bool shared> struct Rules {
  const Book &book;
  Local<Node> nodes;
  Local<Cell> wires;
  std::vector<Redex> stack; // last in, first out: depth-first keeps memory small
  Own<uint64_t> runs; // how often each block ran
  std::vector<const Code *> starts; // where the code of each block is
  size_t before = 0; // size of the stack when the running function was entered
  uint64_t dups = 0, erases = 0, trees = 0, peakStack = 0; // only what the trees do
  Own<Reg> file;
  Reg *R; // register 0; the constants are below it

  Rules(const Book &b, Memory<Node> &n, Memory<Cell> &w)
      : book(b), nodes(n), wires(w), runs(b.blocks.size()), file(b.consts.size() + b.registers) {
    R = file.at + b.consts.size();
    for (size_t i = 0; i < b.consts.size(); i++) R[-1 - (int64_t)i] = {b.consts[i], 0};
    for (const Block &k : b.blocks) starts.push_back(&b.code[k.start]);
    stack.reserve(4096);
  }
  Rules &base() { return *this; }

  // ---- ports and wires ----
  Node &node(uint32_t n) { return nodes.at[n]; }
  Port *slots(uint32_t n) { return nodes.at[n].data(); } // of a node of any size
  static unsigned kindFor(uint32_t slots) { return slots <= 2 ? 0 : std::bit_width(slots - 1) - 1; }
  Port wire() {
    uint32_t w = wires.alloc();
    wires.at[w].store(emptyCell, std::memory_order_relaxed);
    return Port::make(AUX, w);
  }
  void link(Port a, Port b) {
    for (;;) {
      if (a.tag() != AUX) std::swap(a, b);
      if (a.tag() != AUX) return stack.push_back({a, b});
      Cell &c = wires.at[a.idx()];
      uint64_t other = c.load(std::memory_order_acquire); // full: we are second, and nobody else will come
      if (other == emptyCell) {
        if constexpr (shared) other = c.exchange(b.bits, std::memory_order_acq_rel);
        else c.store(b.bits, std::memory_order_relaxed);
      }
      if (other == emptyCell) return;
      wires.release(a.idx());
      a.bits = other;
    }
  }
  // What has arrived at this end of a wire; the wire itself if nothing has.
  Port arrived(Port p) {
    while (p.tag() == AUX) {
      uint64_t other = wires.at[p.idx()].load(std::memory_order_acquire);
      if (other == emptyCell) break;
      wires.release(p.idx());
      p.bits = other;
    }
    return p;
  }

  static bool isNum(Port p) { return p.tag() == NUM || p.tag() == BOX; }
  Port makeNum(int64_t v) {
    if (v >= -(1ll << 59) && v < (1ll << 59)) return {(uint64_t)v << 4 | NUM};
    uint32_t n = nodes.alloc();
    node(n)[0].bits = (uint64_t)v;
    return Port::make(BOX, n);
  }
  int64_t peekNum(Port p) { return p.tag() == NUM ? p.num() : (int64_t)node(p.idx())[0].bits; }
  int64_t takeNum(Port p) {
    int64_t v = peekNum(p);
    if (p.tag() == BOX) nodes.release(p.idx());
    return v;
  }

  // ---- registers ----
  static Reg waitingFor(Port p) { return {(int64_t)p.bits, 1}; }
  Reg load(Port p) {
    p = arrived(p);
    return isNum(p) ? Reg{takeNum(p), 0} : waitingFor(p);
  }
  Port store(Reg r) { return r.waiting ? Port{(uint64_t)r.v} : makeNum(r.v); }
  Reg take(int32_t r, bool again) {
    if (__builtin_expect(R[r].waiting && again, 0)) return split(r);
    return R[r];
  }
  __attribute__((noinline)) Reg split(int32_t r) { // a number that is not there yet: one copy for now, one for later
    uint32_t n = nodes.alloc();
    Port now = wire(), later = wire();
    node(n) = {now, later};
    link(Port::make(DUP, n), Port{(uint64_t)R[r].v});
    R[r] = waitingFor(later);
    return waitingFor(now);
  }
  Port takeListed(int32_t l) { return store(take(l >> 1, l & 1)); }

  // ---- trees ----
  Port tree(Port first, Port rest) {
    uint32_t n = nodes.alloc(treeKind);
    Port *s = slots(n);
    s[0] = first;
    for (uint32_t i = 1; i < ways; i++) s[i] = rest;
    return Port::make(TREE, n);
  }
  Port literal(const std::vector<int64_t> &xs, size_t at, size_t step) { // the same split that GET and SET follow
    if (at >= xs.size()) return Port::make(FRESH, 1, Unset);
    if (at + step >= xs.size()) return makeNum(xs[at]);
    Port t = tree({}, {});
    for (uint32_t i = 0; i < ways; i++) slots(t.idx())[i] = literal(xs, at + i * step, ways * step);
    return t;
  }
  // The part of the tree at `at` is not there yet: leave a GET or SET waiting for it.
  // The rest of the tree can be used at once, with a wire where the access will end.
  void await(Tag t, Port *at, uint64_t path, uint32_t levels, Port value) {
    uint32_t n = nodes.alloc(1);
    Port part = *at, w = wire(), *s = slots(n);
    s[0] = value, s[1] = w, s[2].bits = path;
    *at = w;
    link(Port::make(t, n, levels), part);
  }
  static Port fresh(Port p, uint64_t part) { // of an untouched tree
    return p.meta() == Unset ? p : Port::make(FRESH, (p.idx() + ways - 1 - part) / ways, p.meta());
  }
  Reg get(Port *at, uint64_t path, uint32_t levels) { // the value stays in the tree, so copy it, unless it is moved
    const uint32_t moved = levels & Moved;
    for (uint32_t left = levels - moved;; path >>= treeBits, left--) {
      Port p = *at = arrived(*at);
      if (levels && !left) { // here is the branch
        if (!moved) return load(copy(at));
        *at = Port::make(FRESH, 1, Unset);
        return load(p);
      }
      if (p.tag() == AUX) {
        Port value = wire();
        await(GET, at, path, levels ? left | moved : 0, value);
        return waitingFor(value);
      }
      trees++;
      if (p.tag() == TREE) {
        at = &slots(p.idx())[path % ways];
        continue;
      }
      if (levels && p.tag() == FRESH) {
        for (; left; path >>= treeBits, left--) p = fresh(p, path % ways);
        return waitingFor(p);
      }
      if (levels && path) return waitingFor(Port::make(FRESH, 1, Unset)); // only element 0 was written
      if (p.tag() == FRESH && p.meta() != Unset) return {p.meta() == Ones ? -1 : 0, 0};
      if (p.tag() == FRESH || path) stop("an array element is read before it is written");
      if (moved) *at = Port::make(FRESH, 1, Unset);
      return moved ? load(p) : Reg{peekNum(p), 0};
    }
  }
  void set(Port *at, uint64_t path, uint32_t levels, Port value) {
    for (bool branch = levels;; path >>= treeBits, levels--) {
      Port p = *at = arrived(*at);
      if (branch && !levels) { // here is the branch to replace
        erase(p);
        break;
      }
      if (p.tag() == AUX) return await(SET, at, path, branch ? levels : 0, value);
      trees++;
      if (p.tag() == FRESH && p.meta() != Unset) { // build only the branch we walk through
        if (!branch && p.idx() == 1) break;
        Port t = tree({}, {});
        for (uint32_t i = 0; i < ways; i++) slots(t.idx())[i] = fresh(p, i);
        p = t;
      } else if (p.tag() != TREE) { // unset, or only element 0 was written so far
        if (!branch && path == 0) {
          if (p.tag() == BOX) nodes.release(p.idx());
          break;
        }
        p = tree(p, Port::make(FRESH, 1, Unset));
      }
      *at = p;
      at = &slots(p.idx())[path % ways];
    }
    *at = value;
  }
  void erase(Port p) {
    p = arrived(p);
    if (p.tag() == AUX) return link(Port::make(ERA), p);
    if (p.tag() == BOX) nodes.release(p.idx());
    if (p.tag() != TREE) return;
    erases++;
    for (uint32_t i = 0; i < ways; i++) erase(slots(p.idx())[i]);
    nodes.release(p.idx(), treeKind);
  }
  Port copy(Port *at) {
    Port p = *at = arrived(*at);
    if (p.tag() == AUX) {
      uint32_t n = nodes.alloc();
      Port a = wire(), b = wire();
      node(n) = {a, b};
      *at = a;
      link(Port::make(DUP, n), p);
      return b;
    }
    if (p.tag() == BOX) return makeNum(peekNum(p));
    if (p.tag() != TREE) return p;
    dups++;
    Port t = tree({}, {});
    for (uint32_t i = 0; i < ways; i++) slots(t.idx())[i] = copy(&slots(p.idx())[i]);
    return t;
  }
  uint64_t pathOf(int64_t i, uint32_t size) {
    if (i < 0 || (size && i >= size))
      stop("array index " + std::to_string(i) + " is out of range for " + std::to_string(size) + " elements");
    return i;
  }

  // ---- blocks ----
  // Arguments and result wires are side by side in the frame.
  void enter(uint32_t b, uint32_t frame) {
    const Block &to = book.blocks[b];
    const Port *f = slots(frame);
    size_t n = to.params.size();
    for (size_t i = 0; i < n; i++) R[to.params[i]] = load(f[i]);
    for (size_t i = 0; i < to.rets; i++) R[i] = waitingFor(f[n + i]);
    nodes.release(frame, kindFor(to.frame()));
    execute(b);
  }
  void execute(uint32_t b) {
    // Local copies, which the compiler can keep in machine registers.
    Reg *const R = this->R;
    uint64_t *const runs = this->runs.at;
    const Code *const *const starts = this->starts.data(), *const code = book.code.data(), *pc = starts[b];
    before = stack.size();
    runs[b]++;
    uint32_t ahead = 0; // blocks since the last call or pause
    for (;;) {
      const Code &i = *pc++;
      // Both return true if this function has to be left for now.
      auto go = [&](uint32_t to, bool call = false) {
        Self *self = static_cast<Self *>(this);
        if (call) before = stack.size();
        else if (__builtin_expect(stack.size() > before && !self->hungry(), 0)) {
          postpone(to);
          return true;
        } else if (__builtin_expect(++ahead > maxAhead, 0)) {
          ahead = 0;
          if (pause(to)) return true;
        }
        runs[to]++;
        pc = starts[to];
        self->tick();
        return false;
      };
      auto follow = [&](int32_t way) {
        if (way < 0) return go(-1 - way);
        pc = code + way;
        return false;
      };
      switch (i.act) {
#define OP(name)                                                                       \
  case (uint8_t)Opc::name:                                                             \
    if (__builtin_expect(R[i.a].waiting | R[i.b].waiting, 0)) {                        \
      awaitOperand(i);                                                                 \
      break;                                                                           \
    }                                                                                  \
    R[i.c] = {evalOp(Opc::name, i.width, R[i.a].v, R[i.b].v), 0};                      \
    if (isComparison((int)Opc::name) && i.keep & 128 && \
        follow(R[i.c].v ? pc->c : pc->b))                                              \
      return;                                                                          \
    break;
        OP(Add) OP(Sub) OP(Mul) OP(SDiv) OP(UDiv) OP(SRem) OP(URem) OP(And) OP(Or) OP(Xor) OP(Shl) OP(LShr) OP(AShr)
        OP(Eq) OP(Ne) OP(SLt) OP(SLe) OP(SGt) OP(SGe) OP(ULt) OP(ULe) OP(UGt) OP(UGe) OP(SMax) OP(SMin) OP(UMax) OP(UMin)
        OP(FEq) OP(FNe) OP(FLt) OP(FLe) OP(FGt) OP(FGe) OP(FULt) OP(FULe) OP(FUGt) OP(FUGe) OP(FONe) OP(FUEq) OP(FOrd) OP(FUno)
        OP(FAdd) OP(FSub) OP(FMul) OP(FDiv) OP(FRem) OP(FPow) OP(FAtan2) OP(FHypot) OP(FMin) OP(FMax) OP(FCopySign)
        OP(FMath) OP(FClass) OP(FExt) OP(FTrunc) OP(FToS) OP(FToU) OP(SToF) OP(UToF)
        OP(Index)
#undef OP
      case (uint8_t)Act::Move: R[i.c] = take(i.a, i.keep); break;
      case (uint8_t)Act::Drop:
        for (int32_t r : {i.a, i.b, i.c})
          if (R[r].waiting) erase(Port{(uint64_t)R[r].v});
        break;
      case (uint8_t)Act::Goto:
        if (go(i.x, i.width)) return;
        break;
      case (uint8_t)Act::Branch:
        if (R[i.a].waiting) return awaitCondition(i);
        if (follow(R[i.a].v ? i.c : i.b)) return;
        break;
      case (uint8_t)Act::Switch:
        if (R[i.a].waiting) return awaitCondition(i);
        if (follow(book.tables[i.x].pick(R[i.a].v).code)) return;
        break;
      case (uint8_t)Act::Call: call(i), ahead = 0; break;
      case (uint8_t)Act::Wire: R[i.a] = R[i.b] = waitingFor(wire()); break;
      case (uint8_t)Act::Give:
      case (uint8_t)Act::Return:
        for (int32_t k = 0; k < i.a; k++) link(Port{(uint64_t)R[k].v}, takeListed(book.lists[i.x + k]));
        if (i.act == (uint8_t)Act::Return) return;
        break;
      case (uint8_t)Act::Trap:
        stop("reached code that must not run, such as a failed std::stoi (in " + book.blocks[i.x].name + ")");
      case (uint8_t)Act::Select: {
        Reg on = take(i.a, i.keep & 1), yes = take(i.b, i.keep & 2), no = take(i.c, i.keep & 4);
        if (on.waiting) {
          uint32_t n = nodes.alloc(1);
          Port *s = slots(n), out = wire();
          s[0] = store(yes), s[1] = store(no), s[2] = out;
          R[i.x] = waitingFor(out);
          link(Port::make(SEL, n), store(on));
          break;
        }
        if (!on.v) std::swap(yes, no);
        R[i.x] = yes;
        if (no.waiting) erase(store(no));
        break;
      }
      case (uint8_t)Act::Fresh: R[i.c] = waitingFor(Port::make(FRESH, i.x, i.width)); break;
      case (uint8_t)Act::Literal: R[i.c] = load(literal(book.literals[i.x], 0, 1)); break;
      case (uint8_t)Act::Copy: {
        Port root = store(R[i.a]), other = copy(&root);
        R[i.a] = load(root);
        R[i.c] = load(other);
        break;
      }
      case (uint8_t)Act::Read:
      case (uint8_t)Act::Write: {
        bool read = i.act == (uint8_t)Act::Read;
        Port root = store(R[i.a]);
        Reg at = take(i.b, i.keep & 2), value = read ? Reg{} : take(i.c, i.keep & 4);
        if (at.waiting) { // the tree has to wait for the index
          uint32_t n = nodes.alloc(1), m = nodes.alloc();
          Port v = read ? wire() : store(value), out = wire();
          slots(n)[0] = v, slots(n)[1] = out;
          node(m) = {root, Port::make(read ? GET : SET, n, i.width)};
          if (read) R[i.c] = waitingFor(v);
          R[i.a] = waitingFor(out);
          link(Port::make(AT, m, i.x), store(at));
          break;
        }
        uint64_t path = pathOf(at.v, i.x);
        if (read) R[i.c] = get(&root, path, i.width);
        else set(&root, path, i.width, store(value));
        R[i.a] = load(root);
        break;
      }
      default: stop("internal: bad instruction");
      }
    }
  }
  // The slow half of the above: something is not there yet.
  __attribute__((noinline)) void awaitOperand(const Code &i) {
    Reg x = take(i.a, i.keep & 1), y = take(i.b, i.keep & 2);
    uint32_t n = nodes.alloc(), what = (uint32_t)i.act << 7 | i.width;
    Port out = wire();
    R[i.c] = waitingFor(out);
    node(n) = {store(x.waiting ? y : x), out};
    link(Port::make(x.waiting ? OP2 : OP1, n, what), store(x.waiting ? x : y));
  }
  __attribute__((noinline)) void awaitCondition(const Code &i) {
    const Table &t = book.tables[i.x];
    const Block &to = book.blocks[t.ways[0].block];
    Port on = store(take(i.a, i.keep & 1));
    uint32_t n = nodes.alloc(kindFor(to.frame()));
    Port *f = slots(n);
    for (size_t k = 0; k < to.params.size(); k++) *f++ = takeListed(book.lists[t.args + k]);
    for (size_t k = 0; k < to.rets; k++) *f++ = Port{(uint64_t)R[k].v};
    link(Port::make(SWI, n, i.x), on);
  }
  // The function has made calls and is about to go on without their results. Let them
  // run first: a loop over the results would only leave a pile of waiting nodes.
  // (Not if another thread needs work: then the more calls are ready, the better.)
  __attribute__((noinline)) void postpone(uint32_t b) {
    const Block &to = book.blocks[b];
    uint32_t n = nodes.alloc(kindFor(to.frame()));
    Port *f = slots(n);
    for (int32_t r : to.params) *f++ = store(R[r]);
    for (size_t k = 0; k < to.rets; k++) *f++ = Port{(uint64_t)R[k].v};
    stack.insert(stack.begin() + before, {Port::make(CALL, n, b), {}});
  }
  // Running ahead of a result only helps if it leads to more calls. If it has not for a
  // while, wait for one of the missing values instead of piling up nodes that wait.
  __attribute__((noinline)) bool pause(uint32_t b) {
    const Block &to = book.blocks[b];
    int32_t missing = -1;
    for (int32_t r : to.params)
      if (R[r].waiting) {
        R[r] = load(Port{(uint64_t)R[r].v});
        if (R[r].waiting && Port{(uint64_t)R[r].v}.tag() == AUX) missing = r;
      }
    if (missing < 0) return false;
    uint32_t n = nodes.alloc(kindFor(to.frame()));
    Port *f = slots(n), on = Port{(uint64_t)R[missing].v};
    for (int32_t r : to.params) *f++ = r == missing ? Port{emptyCell} : store(R[r]);
    for (size_t k = 0; k < to.rets; k++) *f++ = Port{(uint64_t)R[k].v};
    link(Port::make(CALL, n, b), on);
    return true;
  }
  void call(const Code &i) {
    const Block &to = book.blocks[i.a];
    const int32_t *list = &book.lists[i.x];
    uint32_t n = nodes.alloc(kindFor(to.frame()));
    Port *f = slots(n);
    for (size_t k = to.params.size(); k-- > 0;) *f++ = takeListed(*list++);
    for (size_t k = to.rets; k-- > 0;) {
      Port w = *f++ = wire();
      R[*list++] = waitingFor(w);
    }
    stack.push_back({Port::make(CALL, n, i.a), {}});
  }

  // ---- what happens when two nodes meet ----
  void next() {
    peakStack = std::max<uint64_t>(peakStack, stack.size());
    auto [a, b] = stack.back();
    stack.pop_back();
    if (b.tag() == CALL) std::swap(a, b);
    if (a.tag() == CALL) {
      if (b.bits) *std::find_if(slots(a.idx()), slots(a.idx()) + maxFrame, [](Port p) { return p.bits == emptyCell; }) = b; // it paused for this
      return enter(a.meta(), a.idx());
    }
    if (a.tag() == NUM || a.tag() == BOX || a.tag() == TREE || a.tag() == FRESH) std::swap(a, b);
    uint32_t n = a.idx(); // a waits for b
    switch (a.tag()) {
    case ERA: return erase(b);
    case DUP: {
      Node x = node(n);
      nodes.release(n);
      Port other = copy(&b);
      link(x[0], b);
      return link(x[1], other);
    }
    case GET:
    case SET: {
      Port value = slots(n)[0], out = slots(n)[1];
      uint64_t path = slots(n)[2].bits;
      nodes.release(n, 1);
      if (a.tag() == GET) {
        Reg v = get(&b, path, a.meta());
        link(out, b);
        return link(value, store(v));
      }
      set(&b, path, a.meta(), value);
      return link(out, b);
    }
    default: break;
    }
    if (!isNum(b)) stop("internal: no rule for tags " + std::to_string(a.tag()) + " and " + std::to_string(b.tag()));
    int64_t v = takeNum(b);
    switch (a.tag()) {
    case OP2: { // the left operand; is the right one here too?
      Port rhs = arrived(node(n)[0]);
      if (!isNum(rhs)) {
        node(n)[0] = makeNum(v);
        return link(Port::make(OP1, n, a.meta()), rhs);
      }
      return operate(n, a.meta(), v, takeNum(rhs));
    }
    case OP1: return operate(n, a.meta(), takeNum(node(n)[0]), v);
    case SWI: return enter(book.tables[a.meta()].pick(v).block, n);
    case SEL: {
      Port *s = slots(n), yes = s[0], no = s[1], out = s[2];
      nodes.release(n, 1);
      if (!v) std::swap(yes, no);
      erase(no);
      return link(out, yes);
    }
    case AT: {
      Port root = node(n)[0], access = node(n)[1];
      nodes.release(n);
      slots(access.idx())[2].bits = pathOf(v, a.meta());
      return link(access, root);
    }
    default: stop("internal: no rule for tag " + std::to_string(a.tag()));
    }
  }
  void operate(uint32_t n, uint32_t what, int64_t x, int64_t y) {
    Port out = node(n)[1];
    nodes.release(n);
    link(out, makeNum(evalOp(Opc(what >> 7), what & 127, x, y)));
  }

  // Call the program; the result will arrive at the wire returned here.
  Port start(std::vector<int64_t> args) {
    if (args.empty()) args.push_back(0);
    const Block &to = book.blocks[book.entry];
    Port result = wire();
    uint32_t n = nodes.alloc(kindFor(to.frame()));
    for (size_t i = 0; i < args.size(); i++) slots(n)[i] = makeNum(args[i]);
    slots(n)[args.size()] = result;
    stack.push_back({Port::make(CALL, n, book.entry), {}});
    return result;
  }
};

// Fetch the result, add up the counts, and check that nothing else is left.
template <class Self, bool shared>
int64_t finish(Self &first, Port result, const std::vector<Rules<Self, shared> *> &all, Stats &st) {
  Port r = first.arrived(result);
  if (!first.isNum(r)) fatal("internal: the net stopped without a result");
  int64_t v = first.takeNum(r), liveNodes = 0, liveWires = 0;
  for (auto *x : all) {
    liveNodes += x->nodes.live;
    liveWires += x->wires.live;
    for (size_t b = 0; b < x->book.blocks.size(); b++) {
      const Block &k = x->book.blocks[b];
      st.expand += x->runs.at[b];
      st.op += x->runs.at[b] * k.ops, st.dup += x->runs.at[b] * k.dups;
      st.erase += x->runs.at[b] * k.erases, st.swi += x->runs.at[b] * k.switches;
    }
    st.dup += x->dups, st.erase += x->erases, st.tree += x->trees;
    st.peakStack = std::max(st.peakStack, x->peakStack);
  }
  st.peakNodes = first.nodes.all.used;
  if (liveNodes || liveWires) fatal("internal: the net leaked nodes");
  return v;
}
