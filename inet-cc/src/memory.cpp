#include "memory.h"
#include "ir.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/Demangle/Demangle.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/RegionGraphTraits.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/DataLayoutInterfaces.h"
#include <map>
#include <memory>
#include <optional>
#include <set>

using namespace mlir;
namespace L = mlir::LLVM;

bool isBuiltin(StringRef name) { return name == "__inet_index" || name == "__inet_copy" || name == "__inet_move"; }

namespace {

constexpr int64_t maxElems = (1 << 28) - 1; // an index must fit in Port::meta
constexpr int64_t maxLiteral = 1 << 16;     // elements written one by one, or stored as constants
constexpr int maxVersions = 8;              // per function, before pointer offsets are passed at run time

bool isPtr(Type t) { return isa<L::LLVMPointerType>(t); }

std::optional<int64_t> constInt(Value v) {
  if (auto c = v.getDefiningOp<L::ConstantOp>())
    if (auto a = dyn_cast<IntegerAttr>(c.getValue())) return a.getValue().getSExtValue();
  if (v.getDefiningOp<L::ZeroOp>() && isa<IntegerType>(v.getType())) return 0;
  return {};
}

// ---- types and constants ----
// An array inside the elements of another one, such as the rows of a vector of vectors,
// is one tree too: element j of row i has the index i + (j << bits), so the row is the
// branch that i leads to, and can be moved or copied as a whole.
struct Dim {
  int64_t start, count, stride; // in bytes; start is that of the first element
  int bits() const { // digits of a tree index are 3 bits; there is room for `count` itself, the end
    int b = 0;
    while ((int64_t(1) << b) <= count) b += 3;
    return b;
  }
};
struct Region { // one number (count 1), or an array
  std::vector<Dim> dims; // outermost first; the last one counts numbers
  unsigned width;
  int64_t elem() const { return width / 8; }
  int64_t start() const { return dims.back().start; }
  bool nested() const { return dims.size() > 1; }
  bool single() const { return !nested() && dims[0].count == 1; }
  int shift(size_t k) const { // where the index of dimension k begins
    int s = 0;
    for (size_t i = 0; i < k; i++) s += dims[i].bits();
    return s;
  }
  int64_t size() const { // one more than the largest index
    int64_t n = 1;
    for (size_t k = 0; k < dims.size(); k++) n += (dims[k].count - 1) << shift(k);
    return n;
  }
  std::optional<int64_t> byteOf(int64_t index) const {
    int64_t at = start();
    for (size_t k = 0; k < dims.size(); k++) {
      int64_t i = k + 1 < dims.size() ? index & ((int64_t(1) << dims[k].bits()) - 1) : index;
      if (i >= dims[k].count) return {};
      at += i * dims[k].stride;
      index >>= dims[k].bits();
    }
    return at;
  }
  // Byte `at` as an index in the first d dimensions, and the byte that is left when these
  // are 0. In the first `known` ones the pointer also has a run-time index.
  struct Pos { int64_t index, at; };
  std::optional<Pos> pos(int64_t at, size_t known, size_t d, bool loose = false) const {
    Pos p{0, at};
    for (size_t k = 0; k < d; k++) {
      const Dim &x = dims[k];
      int64_t rel = p.at - x.start, i = rel >= 0 ? rel / x.stride : -((x.stride - 1 - rel) / x.stride);
      p.at -= i * x.stride;
      if (k + 1 < dims.size()) // the end of an inner array may also be the start of the next element
        if (auto &y = dims[k + 1]; p.at < y.start && p.at + x.stride <= y.start + y.count * y.stride) i--, p.at += x.stride;
      if (k >= known && !loose && (i < 0 || i > x.count)) return {};
      p.index += i * (int64_t(1) << shift(k));
    }
    if (d == dims.size() && p.at != start()) return {}; // not a whole element
    return p;
  }
  bool contains(int64_t at, size_t known) const {
    for (size_t k = 0; k < dims.size(); k++) {
      int64_t rel = at - dims[k].start;
      if (k < known) at -= (rel >= 0 ? rel / dims[k].stride : -((dims[k].stride - 1 - rel) / dims[k].stride)) * dims[k].stride;
      else if (rel < 0 || rel >= dims[k].count * dims[k].stride) return false;
      else at -= rel / dims[k].stride * dims[k].stride;
    }
    return true;
  }
  bool shares(const Region &o, size_t d) const { // the first d dimensions
    if (dims.size() < d || o.dims.size() < d) return false;
    for (size_t k = 0; k < d; k++)
      if (dims[k].start != o.dims[k].start || dims[k].count != o.dims[k].count || dims[k].stride != o.dims[k].stride) return false;
    return true;
  }
};
struct Layout {
  std::vector<Region> regions;
  std::string key() const {
    std::string s;
    for (auto &r : regions) {
      for (auto &d : r.dims) s += std::to_string(d.start) + ":" + std::to_string(d.count) + "*" + std::to_string(d.stride) + "/";
      s += std::to_string(r.width) + ",";
    }
    return s;
  }
};
using Bytes = std::vector<uint8_t>;

struct Types {
  ModuleOp module;
  DataLayout dl;
  explicit Types(ModuleOp m) : module(m), dl(m) {}

  int64_t size(Type t) { return dl.getTypeSize(t); }
  int64_t fieldAt(L::LLVMStructType s, int64_t k) {
    int64_t at = 0;
    for (int64_t i = 0;; i++) {
      Type e = s.getBody()[i];
      if (!s.isPacked()) at = llvm::alignTo(at, dl.getTypeABIAlignment(e));
      if (i == k) return at;
      at += size(e);
    }
  }
  // Counts the integers in `t` if it consists only of integers of one width, without padding.
  bool flatten(Type t, unsigned &w, int64_t &n) {
    if (auto i = dyn_cast<IntegerType>(t)) {
      if (w && w != i.getWidth()) return false;
      w = i.getWidth();
      n = 1;
      return w == 8 || w == 16 || w == 32 || w == 64;
    }
    if (auto a = dyn_cast<L::LLVMArrayType>(t)) {
      if (!flatten(a.getElementType(), w, n)) return false;
      if (n && a.getNumElements() > (uint64_t)(maxElems / n)) return false;
      n *= a.getNumElements();
      return n > 0;
    }
    if (auto s = dyn_cast<L::LLVMStructType>(t)) {
      if (s.isOpaque() || s.getBody().empty()) return false;
      int64_t sum = 0;
      for (Type e : s.getBody()) {
        if (!flatten(e, w, n)) return false;
        sum += n;
      }
      n = sum;
      return n * (w / 8) == size(t);
    }
    return false;
  }
  bool split(Type t, int64_t at, Layout &out, std::vector<Dim> outer = {}) {
    if (auto s = dyn_cast<L::LLVMStructType>(t)) {
      if (s.isOpaque()) return false;
      for (int64_t k = 0; k < (int64_t)s.getBody().size(); k++)
        if (!split(s.getBody()[k], at + fieldAt(s, k), out, outer)) return false;
      return true;
    }
    auto a = dyn_cast<L::LLVMArrayType>(t);
    if (a && a.getNumElements() == 0) return true;
    unsigned w = 0;
    int64_t n = 0;
    // Elements that contain a vector stay branches of their own, even if all is of one width.
    bool rows = a && isa<L::LLVMStructType>(a.getElementType()) && size(a.getElementType()) >= (1 << 20);
    if (!rows && flatten(t, w, n)) {
      outer.push_back({at, n, w / 8});
      int bits = 0;
      for (auto &d : outer) bits += d.bits();
      if (outer.size() > 1 && bits > 59) return false;
      out.regions.push_back({outer, w});
      return true;
    }
    w = 0;
    if (!a || (!rows && flatten(a.getElementType(), w, n))) return false; // too many numbers
    outer.push_back({at, (int64_t)a.getNumElements(), size(a.getElementType())});
    return split(a.getElementType(), at, out, outer);
  }

  // The bytes of a constant.
  std::optional<Bytes> image(Attribute v, Type t) {
    Bytes out;
    int64_t n = size(t);
    if (!v || n > (1 << 22)) return {};
    auto put = [&](const APInt &x) {
      for (unsigned i = 0; i < (x.getBitWidth() + 7) / 8; i++)
        out.push_back(x.getSExtValue() >> (8 * i)); // at most 64 bits, checked below
    };
    if (auto i = dyn_cast<IntegerAttr>(v); i && i.getValue().getBitWidth() <= 64) put(i.getValue());
    else if (isa<L::ZeroAttr>(v)) out.assign(n, 0);
    else if (auto s = dyn_cast<StringAttr>(v)) out.assign(s.getValue().bytes_begin(), s.getValue().bytes_end());
    else if (auto d = dyn_cast<DenseElementsAttr>(v); d && d.getElementType().isIntOrIndex() && d.getElementType().getIntOrFloatBitWidth() <= 64)
      for (const APInt &x : d.getValues<APInt>()) put(x);
    if ((int64_t)out.size() != n) return {};
    return out;
  }
  // Structs and arrays of structs are built up by insertvalue operations.
  std::optional<Bytes> image(Value v) {
    std::vector<L::InsertValueOp> parts;
    for (; auto i = v.getDefiningOp<L::InsertValueOp>(); v = i.getContainer()) parts.push_back(i);
    std::optional<Bytes> out;
    if (auto c = v.getDefiningOp<L::ConstantOp>()) out = image(c.getValue(), v.getType());
    else if ((v.getDefiningOp<L::ZeroOp>() || v.getDefiningOp<L::UndefOp>()) && !isPtr(v.getType()) && size(v.getType()) <= (1 << 22))
      out.emplace(size(v.getType()), 0);
    if (!out) return {};
    for (auto i : llvm::reverse(parts)) {
      Type t = i.getContainer().getType();
      int64_t at = 0;
      for (int64_t k : i.getPosition())
        if (auto a = dyn_cast<L::LLVMArrayType>(t)) {
          t = a.getElementType();
          at += k * size(t);
        } else {
          auto s = cast<L::LLVMStructType>(t);
          at += fieldAt(s, k);
          t = s.getBody()[k];
        }
      auto part = image(i.getValue());
      if (!part) return {};
      std::copy(part->begin(), part->end(), out->begin() + at);
    }
    return out;
  }
  std::optional<Bytes> image(L::GlobalOp g) {
    if (!g || !g.getConstant()) return {};
    if (Block *b = g.getInitializerBlock()) return image(cast<L::ReturnOp>(b->getTerminator()).getArg());
    return image(g.getValueOrNull(), g.getGlobalType());
  }
};
int64_t numberAt(const Bytes &b, int64_t at, unsigned width) {
  uint64_t v = 0;
  for (unsigned i = 0; i < width / 8; i++) v |= (uint64_t)b[at + i] << (8 * i);
  return canon(v, width);
}

// ---- pointers ----
struct Object {
  Layout layout;
  std::string global;         // name, if it is a constant global
  std::optional<Bytes> bytes; // its contents
  int firstSlot = 0;
};
// What is known about a pointer: an exact byte in an object, or a place in some element
// of an array, whose index is computed at run time.
struct Ref {
  enum Kind { Unseen, Const, Dyn, Bad } kind = Unseen;
  int obj = 0;
  int64_t at = 0;  // byte offset; Dyn: when the run-time index is 0
  int region = -1; // Dyn: the index is one in the first `depth` dimensions of this region
  int depth = 0;
  bool operator==(const Ref &o) const {
    return kind == o.kind && (kind == Unseen || kind == Bad || (obj == o.obj && at == o.at && region == o.region && depth == o.depth));
  }
  static Ref bad() { return {Bad, 0, 0, -1}; }
};

struct Pass;

struct Function {
  Pass &pass;
  Types &types;
  L::LLVMFuncOp func;
  std::vector<Ref> params;    // for each argument; Unseen for integers
  std::vector<Object> objects; // the caller's objects first
  int external = 0;

  llvm::DenseMap<Value, Ref> refs;
  llvm::DenseMap<Operation *, int> objectOf; // allocas and addresses of globals
  std::map<Operation *, Function *> callees;
  std::map<Operation *, std::vector<int>> passed; // objects handed to each call

  struct Slot { int obj, region; };
  std::vector<Slot> slots;

  Function(Pass &p, Types &t, L::LLVMFuncOp f) : pass(p), types(t), func(f) {}

  const Region &region(int slot) { return objects[slots[slot].obj].layout.regions[slots[slot].region]; }
  bool single(int slot) { return region(slot).single(); }

  // The region holding byte `at`. A pointer just past the end is allowed if asked.
  int regionAt(int obj, int64_t at, bool end = false) { return regionFrom({Ref::Const, obj}, at, end); }
  int regionFrom(const Ref &p, int64_t at, bool end = false) { // only where the run-time index of p applies
    auto &rs = objects[p.obj].layout.regions;
    auto fits = [&](const Region &x) { return !p.depth || x.shares(rs[p.region], p.depth); };
    for (size_t i = 0; i < rs.size(); i++)
      if (fits(rs[i]) && rs[i].contains(at, p.depth)) return i;
    if (end)
      for (size_t i = 0; i < rs.size(); i++)
        if (fits(rs[i]) && rs[i].pos(at, p.depth, rs[i].dims.size())) return i;
    return -1;
  }
  // Several regions may share their outer dimensions; always name the first one.
  Ref dynRef(int obj, int64_t at, int region, int depth) {
    auto &rs = objects[obj].layout.regions;
    for (int i = 0; i < region; i++)
      if (rs[i].shares(rs[region], depth)) region = i;
    return {Ref::Dyn, obj, at, region, depth};
  }
  Ref merge(const Ref &a, const Ref &b) {
    if (a.kind == Ref::Unseen || a == b) return b;
    if (b.kind == Ref::Unseen) return a;
    if (a.kind == Ref::Bad || b.kind == Ref::Bad || a.obj != b.obj) return Ref::bad();
    auto &rs = objects[a.obj].layout.regions;
    int r = -1, least = std::max({a.depth, b.depth, 1});
    for (const Ref &x : {a, b}) // a run-time index in the innermost array decides
      if (x.kind == Ref::Dyn && x.depth == (int)rs[x.region].dims.size()) r = x.region;
    for (const Ref &x : {a.at < b.at ? a : b, a, b})
      if (r < 0) r = regionFrom(x, x.at);
    if (r < 0) return Ref::bad();
    for (const Ref &x : {a, b})
      if (x.depth && !rs[r].shares(rs[x.region], x.depth)) return Ref::bad();
    for (int d = least; d <= (int)rs[r].dims.size(); d++) { // the outermost array in which they differ by whole elements
      auto x = rs[r].pos(a.at, a.depth, d), y = rs[r].pos(b.at, b.depth, d);
      if (x && y && x->at == y->at) return dynRef(a.obj, x->at, r, d);
    }
    return Ref::bad();
  }
  Ref ref(Value p) { return refs.lookup(p); }

  // A GEP as steps from the outside in: a constant number of bytes, or value * size.
  struct Move {
    Value v;
    int64_t bytes;
  };
  std::optional<std::vector<Move>> movesOf(L::GEPOp g) {
    std::vector<Move> out;
    Type t = g.getElemType();
    auto dyn = g.getDynamicIndices().begin();
    bool first = true;
    for (int32_t raw : g.getRawConstantIndices()) {
      Value v;
      int64_t c = raw;
      if (raw == L::GEPOp::kDynamicIndex) {
        v = *dyn++;
        if (!isa<IntegerType>(v.getType()) || cast<IntegerType>(v.getType()).getWidth() > 64) return {};
        if (auto k = constInt(v)) c = *k, v = {};
      }
      if (!std::exchange(first, false)) {
        if (auto s = dyn_cast<L::LLVMStructType>(t)) {
          if (v) return {};
          out.push_back({{}, types.fieldAt(s, c)});
          t = s.getBody()[c];
          continue;
        }
        auto a = dyn_cast<L::LLVMArrayType>(t);
        if (!a) return {};
        t = a.getElementType();
      }
      out.push_back({v, v ? types.size(t) : c * types.size(t)});
    }
    return out;
  }
  // Where the pointer goes, and its new run-time index: the old one, plus `index`, plus the terms.
  struct Term {
    Value v;
    int64_t times;
    int64_t count = 0; // if set, there is no term: check that the index so far is below this,
    int shift = 0;     // from this bit on
  };
  struct Walk {
    Ref to;
    int64_t index = 0;
    std::vector<Term> terms{};
  };
  Walk walk(L::GEPOp g) {
    Walk w{ref(g.getBase())};
    if (w.to.kind == Ref::Unseen || w.to.kind == Ref::Bad) return w;
    Ref p = w.to;
    auto &rs = objects[p.obj].layout.regions;
    auto moves = movesOf(g);
    if (!moves) return {Ref::bad()};
    int64_t before = p.at; // the last place known to be in or at the end of an array
    for (auto [v, bytes] : *moves) {
      if (p.kind == Ref::Dyn) { // by whole elements of the array it is in?
        const Region &x = rs[p.region];
        int64_t stride = x.dims[p.depth - 1].stride;
        if (bytes % stride == 0) {
          int64_t times = bytes / stride * (int64_t(1) << x.shift(p.depth - 1));
          if (v) w.terms.push_back({v, times});
          else w.index += times;
          continue;
        }
        if (p.depth == (int)x.dims.size()) return {Ref::bad()};
      }
      if (!v) {
        p.at += bytes;
        continue;
      }
      int r = regionFrom(p, p.at);
      if (r < 0) r = regionFrom(p, p.at, true);
      if (r < 0) r = regionFrom(p, before, true); // such as p[i - 1]
      if (r < 0) return {Ref::bad()};
      const Region &x = rs[r];
      size_t k = p.depth;
      while (k < x.dims.size() && bytes % x.dims[k].stride) k++;
      auto at = k < x.dims.size() ? x.pos(p.at, p.depth, k + 1, true) : std::nullopt;
      if (!at) return {Ref::bad()};
      // An index outside the array would lead into another row. Vectors check theirs already.
      if (p.depth)
        if (auto &d = x.dims[p.depth - 1]; d.count < (1 << 12) - 1) w.terms.push_back({{}, 0, d.count, x.shift(p.depth - 1)});
      w.index += at->index;
      w.terms.push_back({v, bytes / x.dims[k].stride * (int64_t(1) << x.shift(k))});
      p = dynRef(p.obj, at->at, r, k + 1);
      before = p.at;
    }
    w.to = p;
    return w;
  }

  // `c ? "yes" : "no"` may point to either constant, so such strings are joined into one.
  std::map<std::string, std::pair<std::string, int64_t>> joined; // global -> pool, position
  std::map<std::string, Bytes> pools;
  void joinConstants() {
    llvm::DenseMap<Value, llvm::SetVector<StringRef>> from; // which constants a pointer may come from
    bool changed = true;
    auto flow = [&](Value to, Value v) {
      auto source = from.lookup(v);
      auto &set = from[to];
      for (StringRef s : source) changed |= set.insert(s);
    };
    func.walk([&](L::AddressOfOp g) {
      auto global = types.module.lookupSymbol<L::GlobalOp>(g.getGlobalName());
      unsigned w = 0;
      int64_t n = 0;
      if (global && types.flatten(global.getGlobalType(), w, n) && w == 8 && types.image(global)) from[g.getRes()].insert(global.getName());
    });
    while (std::exchange(changed, false))
      for (Block &blk : func.getBody()) {
        for (Operation &op : blk) {
          if (auto g = dyn_cast<L::GEPOp>(op)) flow(g.getRes(), g.getBase());
          if (auto s = dyn_cast<L::SelectOp>(op); s && isPtr(s.getType())) flow(s.getRes(), s.getTrueValue()), flow(s.getRes(), s.getFalseValue());
        }
        if (auto br = dyn_cast<BranchOpInterface>(blk.getTerminator()))
          for (unsigned i = 0; i < br->getNumSuccessors(); i++)
            for (auto [arg, v] : llvm::zip(br->getSuccessor(i)->getArguments(), br.getSuccessorOperands(i).getForwardedOperands()))
              if (isPtr(arg.getType())) flow(arg, v);
      }
    std::map<std::string, std::string> leader; // groups of constants that meet
    std::function<std::string(std::string)> find = [&](std::string s) {
      auto it = leader.find(s);
      return it == leader.end() || it->second == s ? s : find(it->second);
    };
    for (auto &[v, set] : from)
      for (StringRef s : set) {
        std::string a = find(set[0].str()), b = find(s.str());
        leader.try_emplace(a, a);
        if (a != b) leader[std::max(a, b)] = std::min(a, b);
      }
    for (auto &[name, _] : leader) {
      std::string to = find(name);
      if (llvm::none_of(leader, [&](auto &x) { return x.first != to && find(x.first) == to; })) continue; // alone
      auto bytes = types.image(types.module.lookupSymbol<L::GlobalOp>(name));
      Bytes &pool = pools["pool of " + to];
      joined[name] = {"pool of " + to, pool.size()};
      pool.insert(pool.end(), bytes->begin(), bytes->end());
    }
  }

  void findRefs(const Reject &reject) {
    joinConstants();
    for (auto [i, a] : llvm::enumerate(func.getArguments()))
      if (isPtr(a.getType())) refs[a] = params[i];
    func.walk([&](Operation *op) {
      if (auto a = dyn_cast<L::AllocaOp>(op)) {
        auto len = constInt(a.getArraySize());
        Object o;
        if (!len) return reject(a, "arrays whose size is only known at run time are not supported; use std::vector");
        Type t = a.getElemType();
        if (*len != 1) t = L::LLVMArrayType::get(t, *len);
        if (*len < 1 || !types.split(t, 0, o.layout))
          return reject(a, "this local variable has a type that is not supported: only integers, float, double, and arrays and objects "
                           "made of them, with fewer than 2^28 elements (no pointers)");
        objectOf[op] = objects.size();
        objects.push_back(o);
      } else if (auto g = dyn_cast<L::AddressOfOp>(op)) {
        auto global = types.module.lookupSymbol<L::GlobalOp>(g.getGlobalName());
        auto bytes = types.image(global);
        if (!bytes) return;
        std::string name = g.getGlobalName().str();
        if (auto it = joined.find(name); it != joined.end()) name = it->second.first;
        for (size_t i = external; i < objects.size(); i++)
          if (objects[i].global == name) return void(objectOf[op] = i);
        Object o;
        if (auto it = pools.find(name); it != pools.end()) {
          o.layout.regions.push_back({{{0, (int64_t)it->second.size(), 1}}, 8});
          o.global = name;
          o.bytes = it->second;
          objectOf[op] = objects.size();
          return objects.push_back(std::move(o));
        }
        unsigned w = 0;
        int64_t n = 0;
        if (types.flatten(global.getGlobalType(), w, n)) o.layout.regions.push_back({{{0, n, w / 8}}, w});
        else if (!types.split(global.getGlobalType(), 0, o.layout)) return;
        for (auto &r : o.layout.regions)
          if (r.nested() && r.size() > (1 << 20)) return;
        o.global = name;
        o.bytes = std::move(bytes);
        objectOf[op] = objects.size();
        objects.push_back(std::move(o));
      }
    });
    for (size_t o = 0; o < objects.size(); o++) {
      objects[o].firstSlot = slots.size();
      for (size_t r = 0; r < objects[o].layout.regions.size(); r++) slots.push_back({(int)o, (int)r});
    }

    for (bool changed = true; std::exchange(changed, false);) {
      auto set = [&](Value v, const Ref &r) {
        Ref now = ref(v), next = merge(now, r);
        // A pointer that is computed from another follows it from exact to run-time.
        if (now.kind == Ref::Const && v.getDefiningOp<L::GEPOp>()) next = r;
        if (!(next == now)) refs[v] = next, changed = true;
      };
      for (Block &b : func.getBody()) {
        for (Operation &op : b) {
          if (auto s = dyn_cast<L::SelectOp>(op); s && isPtr(s.getType())) {
            set(s.getRes(), ref(s.getTrueValue()));
            set(s.getRes(), ref(s.getFalseValue()));
          } else if (auto g = dyn_cast<L::GEPOp>(op)) set(g.getRes(), walk(g).to);
          else if (op.getNumResults() == 1 && isPtr(op.getResult(0).getType())) {
            auto it = objectOf.find(&op);
            int64_t at = 0;
            if (auto g = dyn_cast<L::AddressOfOp>(op))
              if (auto j = joined.find(g.getGlobalName().str()); j != joined.end()) at = j->second.second;
            set(op.getResult(0), it == objectOf.end() ? Ref::bad() : Ref{Ref::Const, it->second, at, -1});
          }
        }
        if (auto br = dyn_cast<BranchOpInterface>(b.getTerminator()))
          for (unsigned i = 0; i < br->getNumSuccessors(); i++)
            for (auto [arg, v] : llvm::zip(br->getSuccessor(i)->getArguments(), br.getSuccessorOperands(i).getForwardedOperands()))
              if (isPtr(arg.getType())) set(arg, ref(v));
      }
    }
  }
  bool known(Value p) {
    auto k = ref(p).kind;
    return k == Ref::Const || k == Ref::Dyn;
  }

  // One element: number `k` of a slot, plus the pointer's run-time index if there is one.
  struct Place {
    int slot;
    int64_t k;
    Value dyn;
    bool whole(const Region &r) const { return !dyn && k == 0 && r.single(); }
  };
  std::optional<Place> placeAt(Value p, int64_t offset) {
    Ref r = ref(p);
    Value dyn = r.kind == Ref::Dyn ? p : Value();
    auto &rs = objects[r.obj].layout.regions;
    if (dyn && r.depth == (int)rs[r.region].dims.size()) { // already in the innermost array
      const Region &x = rs[r.region];
      if (offset % x.elem()) return {};
      return Place{objects[r.obj].firstSlot + r.region, offset / x.elem() * (int64_t(1) << x.shift(r.depth - 1)), dyn};
    }
    int reg = regionFrom(r, r.at + offset);
    if (reg < 0) return {};
    auto at = rs[reg].pos(r.at + offset, r.depth, rs[reg].dims.size());
    if (!at) return {};
    return Place{objects[r.obj].firstSlot + reg, at->index, dyn};
  }
  // All regions of the array that begins at `p` (the elements of a vector), and in `levels`
  // how far down their trees it is.
  struct Part {
    Place at;
    size_t outer; // dimensions around the array
  };
  std::vector<Part> partsOf(Value p) {
    Ref r = ref(p);
    auto &rs = objects[r.obj].layout.regions;
    int first = regionFrom(r, r.at);
    std::vector<Part> out;
    if (first < 0) return out;
    for (size_t k = r.depth; k < rs[first].dims.size(); k++) {
      auto at = rs[first].pos(r.at, r.depth, k);
      if (!at || at->at != rs[first].dims[k].start) continue;
      for (size_t i = first; i < rs.size(); i++)
        if (rs[i].shares(rs[first], k + 1)) out.push_back({{objects[r.obj].firstSlot + (int)i, at->index, r.kind == Ref::Dyn ? p : Value()}, k});
      break;
    }
    return out;
  }
  // The elements that a load or store of `bits` touches, lowest first.
  std::vector<Place> placesOf(Value p, unsigned bits) {
    std::vector<Place> out;
    int64_t at = 0, bytes = bits / 8;
    while (at < bytes) {
      auto q = bits % 8 ? std::nullopt : placeAt(p, at);
      if (!q || at + region(q->slot).elem() > bytes) return {};
      at += region(q->slot).elem();
      out.push_back(*q);
    }
    return out;
  }
  // A load from a constant at a fixed position.
  std::optional<int64_t> constLoad(L::LoadOp l) {
    Ref r = ref(l.getAddr());
    auto t = dyn_cast<IntegerType>(l.getType());
    if (r.kind != Ref::Const || !objects[r.obj].bytes || !t || t.getWidth() % 8 || t.getWidth() > 64) return {};
    auto &b = *objects[r.obj].bytes;
    if (r.at < 0 || r.at + t.getWidth() / 8 > (int64_t)b.size()) return {};
    return numberAt(b, r.at, t.getWidth());
  }

  // Fills and copies as steps on single elements and whole regions.
  struct Step {
    enum Kind { Put, Fill, Copy, CopyAll, MoveAll } kind;
    Place to, from{};
    std::vector<int64_t> values{}; // Put: one. Fill: one for all elements, or one each.
    // CopyAll, MoveAll: these are branches of a tree, so many steps down (0: the whole tree).
    int toLevels = 0, fromLevels = 0;
    // Copy between numbers of different sizes, lowest part first: the rest of a wider
    // number, or from which bit on a narrower one is taken.
    std::vector<Place> more{};
    int shift = 0;
  };
  std::optional<std::vector<Step>> stepsOf(Operation *op, std::string &why) {
    std::vector<Step> out;
    Value dst = op->getOperand(0);
    auto fail = [&](const char *w) { return why = w, std::nullopt; };
    if (!known(dst)) return fail("it writes through a pointer to an unknown object");
    if (objects[ref(dst).obj].bytes) return fail("it writes to a constant");

    if (auto call = dyn_cast<L::CallOp>(op)) { // __inet_copy or __inet_move
      Value src = op->getOperand(1);
      if (!known(src)) return fail("it reads through a pointer to an unknown object");
      auto to = partsOf(dst), from = partsOf(src);
      if (to.empty() || to.size() != from.size()) return fail("it is only supported for whole vectors");
      for (size_t i = 0; i < to.size(); i++) {
        auto [t, k] = to[i];
        auto [f, l] = from[i];
        const Region &x = region(t.slot), &y = region(f.slot);
        if (x.width != y.width || x.dims.size() - k != y.dims.size() - l) return fail("it is only supported for whole vectors");
        if (t.slot == f.slot && !k && !l) continue;
        out.push_back({*call.getCallee() == "__inet_copy" ? Step::CopyAll : Step::MoveAll, t, f, {}, x.shift(k) / 3, y.shift(l) / 3});
      }
      return out;
    }

    auto len = constInt(op->getOperand(2));
    if (!len) return fail("its length is only known at run time");
    bool set = isa<L::MemsetOp>(op);
    Value src = set ? Value() : op->getOperand(1);
    std::optional<int64_t> byte;
    if (set && !(byte = constInt(src = op->getOperand(1)))) return fail("its value is only known at run time");
    if (!set && !known(src)) return fail("it reads through a pointer to an unknown object");
    const std::optional<Bytes> none, &bytes = set ? none : objects[ref(src).obj].bytes;
    if (bytes && ref(src).kind != Ref::Const) return fail("it copies part of a constant");

    std::set<int> filled;
    for (int64_t at = 0; at < *len;) {
      auto to = placeAt(dst, at);
      if (!to) { // padding
        if (ref(dst).kind == Ref::Dyn || regionFrom(ref(dst), ref(dst).at + at) >= 0) return fail("it splits an element");
        if (++at > *len + 64) break;
        continue;
      }
      const Region &x = region(to->slot);
      const int64_t count = x.dims[0].count;
      if (filled.count(to->slot)) {
        at += x.elem();
        continue;
      }
      if (x.nested() && set && !to->dyn && to->k == 0 && *len - at >= count * x.dims[0].stride - (x.start() - x.dims[0].start) && x.size() < (1u << 31)) {
        int64_t v = canon((uint64_t)(*byte & 255) * 0x0101010101010101ull, x.width);
        if (v == 0 || v == -1) {
          filled.insert(to->slot);
          out.push_back({Step::Fill, *to, {}, {v}});
          at += x.elem();
          continue;
        }
      }
      bool all = !x.nested() && !to->dyn && to->k == 0 && *len - at >= count * x.elem();
      if (*len - at < x.elem()) return fail("it splits an element");
      if (set || bytes) {
        int64_t n = all ? count : 1, from = set ? 0 : ref(src).at + at;
        if (bytes && (from < 0 || from + n * x.elem() > (int64_t)bytes->size())) return fail("it reads past the end of a constant");
        auto value = [&](int64_t i) {
          return set ? canon((uint64_t)(*byte & 255) * 0x0101010101010101ull, x.width) : numberAt(*bytes, from + i * x.elem(), x.width);
        };
        Step s{all ? Step::Fill : Step::Put, *to};
        bool simple = set && (value(0) == 0 || value(0) == -1);
        if (all && !simple && n > maxLiteral) return fail("it is too large");
        for (int64_t i = 0; i < (simple ? 1 : n); i++) s.values.push_back(value(i));
        out.push_back(std::move(s));
        at += n * x.elem();
      } else {
        auto from = placeAt(src, at);
        if (!from && regionFrom(ref(src), ref(src).at + at) < 0) { // padding there, so its value does not matter
          at += x.elem();
          continue;
        }
        if (!from || region(from->slot).width != x.width) { // LLVM may copy numbers as bytes
          Step s{Step::Copy, *to};
          for (int back = 0; !from && back < 8; back++)
            if ((from = placeAt(src, at - back)) && region(from->slot).elem() > back) s.shift = 8 * back;
            else from = {};
          if (!from) return fail("the two objects have different layouts");
          s.from = *from;
          for (int64_t have = region(from->slot).elem() - s.shift / 8; have < x.elem();) {
            auto next = placeAt(src, at + have);
            if (!next) return fail("the two objects have different layouts");
            have += region(next->slot).elem();
            s.more.push_back(*next);
          }
          out.push_back(std::move(s));
          at += x.elem();
          continue;
        }
        const Region &y = region(from->slot);
        all = all && !from->dyn && from->k == 0 && !y.nested() && y.dims[0].count == count;
        if (to->slot != from->slot || !all) out.push_back({all ? Step::CopyAll : Step::Copy, *to, *from});
        at += all ? count * x.elem() : x.elem();
      }
      if ((int64_t)out.size() > maxLiteral) return fail("it is too large");
    }
    return out;
  }

  static bool isBlockOp(Operation *op) {
    if (isa<L::MemsetOp, L::MemcpyOp, L::MemmoveOp>(op)) return true;
    auto c = dyn_cast<L::CallOp>(op);
    return c && c.getCallee() && (*c.getCallee() == "__inet_copy" || *c.getCallee() == "__inet_move");
  }
  // Two pointers into the same object, as places in one array.
  Ref common(Value a, Value b) {
    Ref x = ref(a), y = ref(b);
    return known(a) && known(b) ? merge(x, y) : Ref::bad();
  }

  bool apart(L::ICmpOp c) { // == or != on pointers into different objects
    return known(c.getLhs()) && known(c.getRhs()) && ref(c.getLhs()).obj != ref(c.getRhs()).obj &&
           (c.getPredicate() == L::ICmpPredicate::eq || c.getPredicate() == L::ICmpPredicate::ne);
  }

  bool joinValues(BlockArgument p);
  void check(const Reject &reject);
  void checkOp(Operation *op, const Reject &reject);

  // ---- rewriting ----
  OpBuilder b{func.getContext()};
  Type i64 = IntegerType::get(func.getContext(), 64);
  Type tree = OpaqueType::get(StringAttr::get(func.getContext(), "inet"), "tree");
  llvm::DenseMap<Value, Value> index; // run-time element index of a pointer
  std::vector<Value> now;             // current value of each slot; null = no contents

  Value num(Location loc, int64_t v, unsigned w = 64) {
    Type t = b.getIntegerType(w);
    return L::ConstantOp::create(b, loc, t, b.getIntegerAttr(t, APInt(w, (uint64_t)v, true, true)));
  }
  Value add(Location loc, Value x, Value y) {
    auto cx = constInt(x), cy = constInt(y);
    if (cx && cy) return num(loc, *cx + *cy);
    if (cx == 0) return y;
    if (cy == 0) return x;
    return L::AddOp::create(b, loc, x, y);
  }
  Operation *make(Location loc, StringRef name, ValueRange in, TypeRange out, ArrayRef<NamedAttribute> attrs = {}) {
    OperationState st(loc, name, in, out, attrs);
    return b.create(st);
  }
  Type typeOf(int k) { return single(k) ? Type(b.getIntegerType(region(k).width)) : tree; }
  NamedAttribute size(int k) { return b.getNamedAttr("size", b.getI64IntegerAttr(region(k).size())); }

  Value fresh(Location loc, int k, std::vector<int64_t> values = {}) {
    const Region &r = region(k);
    if (auto &bytes = objects[slots[k].obj].bytes; bytes && values.empty())
      for (int64_t i = 0, n = r.size(); i < n; i++) values.push_back(r.byteOf(i) ? numberAt(*bytes, *r.byteOf(i), r.width) : 0);
    if (single(k)) return values.empty() ? L::UndefOp::create(b, loc, typeOf(k)).getResult() : num(loc, values[0], r.width);
    SmallVector<NamedAttribute> attrs{size(k)};
    if (values.size() == 1 && r.size() > 1 && (values[0] == 0 || values[0] == -1))
      attrs.push_back(b.getNamedAttr("fill", b.getI64IntegerAttr(values[0])));
    else if (!values.empty()) {
      if (values.size() == 1) values.assign(r.size(), values[0]);
      attrs.push_back(b.getNamedAttr("values", b.getDenseI64ArrayAttr(values)));
    }
    return make(loc, "inet.new", {}, tree, attrs)->getResult(0);
  }
  Value current(Location loc, int k) {
    if (!now[k]) now[k] = fresh(loc, k);
    return now[k];
  }
  // The run-time index that `p` has if it is seen as `as` says.
  Value indexOf(Location loc, Value p, const Ref &as) {
    Ref x = ref(p);
    if (as.kind != Ref::Dyn || !known(p) || (x.kind == Ref::Dyn && !index.count(p))) return num(loc, 0); // the same place, or unreachable code
    auto at = objects[x.obj].layout.regions[as.region].pos(x.at, x.depth, as.depth, true);
    Value k = num(loc, at ? at->index : 0);
    return x.kind == Ref::Dyn ? add(loc, index.at(p), k) : k;
  }
  Value position(Location loc, const Place &p) {
    if (p.dyn) { // the field of an element: is there such an element?
      Ref r = ref(p.dyn);
      const Region &x = region(p.slot);
      if (r.depth < (int)x.dims.size() && x.dims[r.depth - 1].count < (1 << 12) - 1) {
        Value i = index.at(p.dyn);
        if (int s = x.shift(r.depth - 1)) i = L::AShrOp::create(b, loc, i, num(loc, s));
        make(loc, "inet.index", {i, num(loc, x.dims[r.depth - 1].count)}, i64);
      }
    }
    return p.dyn ? add(loc, index.at(p.dyn), num(loc, p.k)) : num(loc, p.k);
  }
  void checkSingle(Location loc, const Place &p) { // *(p + i) where p points to one number
    if (!p.whole(region(p.slot))) make(loc, "inet.index", {position(loc, p), num(loc, 1)}, i64);
  }
  Value read(Location loc, const Place &p) {
    if (single(p.slot)) return checkSingle(loc, p), current(loc, p.slot);
    Operation *r = make(loc, "inet.read", {current(loc, p.slot), position(loc, p)},
                        {b.getIntegerType(region(p.slot).width), tree}, {size(p.slot)});
    now[p.slot] = r->getResult(1);
    return r->getResult(0);
  }
  void write(Location loc, const Place &p, Value v) {
    if (single(p.slot)) return checkSingle(loc, p), void(now[p.slot] = v);
    now[p.slot] = make(loc, "inet.write", {current(loc, p.slot), position(loc, p), v}, tree, {size(p.slot)})->getResult(0);
  }

  // Which slots does an operation use, and which get entirely new contents?
  void effects(Operation *op, std::vector<int> &uses, std::vector<int> &starts) {
    auto all = [&](int obj, std::vector<int> &out) {
      for (size_t r = 0; r < objects[obj].layout.regions.size(); r++) out.push_back(objects[obj].firstSlot + r);
    };
    if (isa<L::AllocaOp>(op)) all(objectOf.at(op), starts);
    else if (isa<L::LifetimeStartOp, L::LifetimeEndOp>(op)) {
      Ref r = ref(op->getOperand(0));
      if (r.kind == Ref::Const && r.at == 0 && r.obj >= external && !objects[r.obj].bytes) all(r.obj, starts);
    } else if (auto l = dyn_cast<L::LoadOp>(op)) {
      if (!constLoad(l))
        for (auto &p : placesOf(l.getAddr(), l.getType().getIntOrFloatBitWidth())) uses.push_back(p.slot);
    } else if (auto s = dyn_cast<L::StoreOp>(op)) {
      for (auto &p : placesOf(s.getAddr(), s.getValue().getType().getIntOrFloatBitWidth()))
        (p.whole(region(p.slot)) ? starts : uses).push_back(p.slot);
    } else if (isBlockOp(op)) {
      std::string why;
      auto steps = *stepsOf(op, why);
      for (auto &s : steps) {
        if (s.kind >= Step::Copy) uses.push_back(s.from.slot);
        for (auto &p : s.more) uses.push_back(p.slot);
        (s.kind == Step::Fill || (s.kind >= Step::CopyAll && !s.toLevels) || s.to.whole(region(s.to.slot)) ? starts : uses).push_back(s.to.slot);
      }
    } else if (auto it = passed.find(op); it != passed.end()) {
      for (int o : it->second) all(o, uses);
    } else if (isa<L::ReturnOp>(op))
      for (int o = 0; o < external; o++) all(o, uses);
  }

  void rewrite();
  void rewriteOp(Operation *op);
  void rewriteCall(L::CallOp c);
};

struct Pass {
  ModuleOp module;
  Types types;
  std::map<std::string, std::unique_ptr<Function>> versions; // by function, pointer arguments and layouts
  std::map<std::string, int> count;
  std::vector<Function *> todo;
  explicit Pass(ModuleOp m) : module(m), types(m) {}

  // The version of `f` for these pointer arguments; `objects` are the ones they point into.
  Function *version(L::LLVMFuncOp f, std::vector<Ref> params, const std::vector<Object> &objects) {
    std::string name = f.getName().str();
    auto keyOf = [&] {
      std::string key = name + "|";
      for (auto &r : params)
        key += std::to_string(r.kind) + "." + std::to_string(r.obj) + "." + std::to_string(r.at) + "." + std::to_string(r.region) + "." + std::to_string(r.depth) + ";";
      for (auto &o : objects) key += "|" + o.layout.key();
      return key;
    };
    std::string key = keyOf();
    if (auto it = versions.find(key); it != versions.end()) return it->second.get();
    if (count[name] >= maxVersions) { // such as f(a + 1) calling itself
      for (auto &r : params)
        if (r.kind == Ref::Const && r.at != 0) // at 0 it is more likely the whole object
          for (size_t i = 0; i < objects[r.obj].layout.regions.size(); i++)
            if (auto &x = objects[r.obj].layout.regions[i]; !x.single() && x.contains(r.at, 0))
              if (auto p = x.pos(r.at, 0, 1)) {
                r = {Ref::Dyn, r.obj, p->at, (int)i, 1};
                break;
              }
      key = keyOf();
      if (auto it = versions.find(key); it != versions.end()) return it->second.get();
      if (count[name] > 200) fatal("too many versions of '" + llvm::demangle(name) + "' are needed for its pointer arguments");
    }
    int k = count[name]++;
    if (!objects.empty()) {
      f = f.clone();
      std::string plain = llvm::demangle(name);
      f.setName(plain.substr(0, plain.find('(')) + "#" + std::to_string(k));
      while (module.lookupSymbol(f.getName())) f.setName(f.getName().str() + "'");
      module.push_back(f);
    }
    auto &fn = versions[key] = std::make_unique<Function>(*this, types, f);
    fn->params = std::move(params);
    for (auto &o : objects) {
      Object x;
      x.layout = o.layout;
      fn->objects.push_back(x);
    }
    fn->external = objects.size();
    todo.push_back(fn.get());
    return fn.get();
  }
};

// `*(c ? &a : &b)`, which is what std::min and std::max return: load on each
// branch and join the numbers, not the pointers.
bool Function::joinValues(BlockArgument p) {
  Block *home = p.getOwner();
  if (home->isEntryBlock() || !isPtr(p.getType()) || p.use_empty()) return false;
  Type t;
  for (Operation *u : p.getUsers()) {
    auto l = dyn_cast<L::LoadOp>(u);
    if (!l || (t && l.getType() != t) || !isa<IntegerType>(l.getType())) return false;
    t = l.getType();
  }
  for (Block *b : home->getPredecessors())
    if (!isa<L::BrOp>(b->getTerminator())) return false;
  // Nothing may write to memory between the join and any of the loads.
  auto writes = [](Block *b, Operation *until) {
    for (Operation &op : *b) {
      if (&op == until) return false;
      auto c = dyn_cast<L::CallOp>(op);
      if (isa<L::StoreOp, L::MemsetOp, L::MemcpyOp, L::MemmoveOp>(op) || (c && c.getCallee() != StringRef("__inet_index"))) return true;
    }
    return false;
  };
  for (Operation *u : p.getUsers()) {
    if (writes(home, u->getBlock() == home ? u : nullptr)) return false;
    if (u->getBlock() == home) continue;
    llvm::SetVector<Block *> on; // blocks between them, going backwards from the load
    on.insert(u->getBlock());
    for (size_t i = 0; i < on.size(); i++)
      for (Block *b : on[i]->getPredecessors())
        if (b != home) on.insert(b);
    bool loop = llvm::any_of(u->getBlock()->getSuccessors(), [&](Block *b) { return on.contains(b); });
    for (Block *b : on)
      if (writes(b, b == u->getBlock() && !loop ? u : nullptr)) return false;
  }
  unsigned n = p.getArgNumber();
  for (Block *from : home->getPredecessors()) {
    auto br = cast<L::BrOp>(from->getTerminator());
    b.setInsertionPoint(br);
    Value v = L::LoadOp::create(b, (*p.getUsers().begin())->getLoc(), t, br->getOperand(n));
    br->setOperand(n, v);
  }
  for (Operation *u : llvm::make_early_inc_range(p.getUsers())) {
    u->getResult(0).replaceAllUsesWith(p);
    u->erase();
  }
  p.setType(t);
  return true;
}

void Function::check(const Reject &reject) {
  for (bool changed = true; std::exchange(changed, false);)
    for (Block &blk : func.getBody())
      for (BlockArgument a : blk.getArguments()) changed |= joinValues(a);
  findRefs(reject);
  for (Block &blk : func.getBody())
    for (BlockArgument a : blk.getArguments())
      if (!blk.isEntryBlock() && isPtr(a.getType()) && ref(a).kind == Ref::Bad)
        reject(&blk.front(), "a pointer that may point to different objects is not supported");
  func.walk([&](Operation *op) { checkOp(op, reject); });
}

void Function::checkOp(Operation *op, const Reject &reject) {
  auto lost = [&](Value p) {
    if (known(p)) return false;
    if (auto a = p.getDefiningOp<L::AddressOfOp>()) {
      reject(op, "memory access to global variables is not supported, unless they are constant integers");
      return true;
    }
    if (!p.getDefiningOp<L::AllocaOp>()) // those were reported already
      reject(op, "memory access through a pointer that is not known to point into one local object is not supported");
    return true;
  };
  auto access = [&](Value p, Type t, bool atomic) {
    if (lost(p)) return;
    if (isPtr(t)) return reject(op, "storing pointers in memory is not supported; --inline may remove this");
    if (atomic) return reject(op, "atomic memory access is not supported");
    if (!isa<IntegerType>(t) || placesOf(p, t.getIntOrFloatBitWidth()).empty())
      reject(op, "reading or writing memory as a different type, or outside its object, is not supported");
  };
  if (isa<L::AllocaOp, L::LifetimeStartOp, L::LifetimeEndOp, L::AddressOfOp>(op)) return;
  if (auto l = dyn_cast<L::LoadOp>(op)) {
    if (known(l.getAddr()) && constLoad(l)) return;
    return access(l.getAddr(), l.getType(), l.getOrdering() != L::AtomicOrdering::not_atomic);
  }
  if (auto s = dyn_cast<L::StoreOp>(op)) {
    if (known(s.getAddr()) && objects[ref(s.getAddr()).obj].bytes) return reject(op, "writing to a constant is not supported");
    return access(s.getAddr(), s.getValue().getType(), s.getOrdering() != L::AtomicOrdering::not_atomic);
  }
  if (auto g = dyn_cast<L::GEPOp>(op)) {
    if (!lost(g.getBase()) && !known(g.getRes()))
      reject(op, "pointer arithmetic that does not move by whole elements of one array is not supported");
    return;
  }
  if (isBlockOp(op)) {
    std::string why;
    if (!stepsOf(op, why)) reject(op, "this block copy or fill is not supported: " + why);
    return;
  }
  bool ptr = llvm::any_of(op->getOperandTypes(), isPtr);
  if (auto c = dyn_cast<L::CallOp>(op); c && c.getCallee()) {
    auto f = types.module.lookupSymbol<L::LLVMFuncOp>(*c.getCallee());
    if (!f || f.isExternal()) return; // reported by the caller, or a builtin
    if (c->getNumResults() && isPtr(c->getResult(0).getType()))
      return reject(op, "recursive functions that return a pointer or reference are not supported");
    std::vector<Ref> args;
    std::vector<Object> objs;
    std::vector<int> ids;
    for (Value v : c.getArgOperands()) {
      Ref r;
      if (isPtr(v.getType())) {
        if (lost(v)) return;
        r = ref(v);
        if (objects[r.obj].bytes && r.kind == Ref::Const && r.at != 0 && regionAt(r.obj, r.at) < 0)
          return reject(op, "passing this pointer is not supported");
        auto it = llvm::find(ids, r.obj);
        int k = it - ids.begin();
        if (it == ids.end()) ids.push_back(r.obj), objs.push_back(objects[r.obj]);
        r.obj = k;
      }
      args.push_back(r);
    }
    callees[op] = pass.version(f, args, objs);
    if (!ids.empty()) passed[op] = ids;
    return;
  }
  if (auto c = dyn_cast<L::ICmpOp>(op); c && ptr) {
    if (common(c.getLhs(), c.getRhs()).kind == Ref::Bad && !apart(c))
      reject(op, "comparing pointers to different objects, or with null, is not supported");
    return;
  }
  if (isa<L::PtrToIntOp>(op)) { // only for differences such as end - begin
    for (Operation *u : op->getUsers()) {
      auto s = dyn_cast<L::SubOp>(u);
      auto x = s ? s.getLhs().getDefiningOp<L::PtrToIntOp>() : nullptr, y = s ? s.getRhs().getDefiningOp<L::PtrToIntOp>() : nullptr;
      if (!x || !y || common(x.getArg(), y.getArg()).kind == Ref::Bad) return reject(op, "using a pointer as a number is not supported");
    }
    return;
  }
  if (auto s = dyn_cast<L::SelectOp>(op); s && isPtr(s.getType())) return void(lost(s.getRes()));
  if (isa<L::ReturnOp>(op) && ptr) return reject(op, "returning a pointer or reference is not supported here");
  if (ptr && !isa<L::BrOp, L::CondBrOp, L::SwitchOp>(op)) reject(op, "this use of a pointer is not supported");
}

void Function::rewriteCall(L::CallOp c) {
  Location loc = c.getLoc();
  auto it = callees.find(c);
  if (it == callees.end()) { // __inet_index
    Operation *r = make(loc, "inet.index", c.getArgOperands(), i64);
    c->getResult(0).replaceAllUsesWith(r->getResult(0));
    return c.erase();
  }
  Function &to = *it->second;
  SmallVector<Value> in;
  for (auto [v, r] : llvm::zip(c.getArgOperands(), to.params)) {
    if (!isPtr(v.getType())) in.push_back(v);
    else if (r.kind == Ref::Dyn) in.push_back(indexOf(loc, v, r));
  }
  SmallVector<Type> out(c->getResultTypes());
  std::vector<int> back;
  if (auto p = passed.find(c); p != passed.end())
    for (int o : p->second)
      for (size_t r = 0; r < objects[o].layout.regions.size(); r++) {
        int k = objects[o].firstSlot + r;
        in.push_back(current(loc, k));
        out.push_back(typeOf(k));
        back.push_back(k);
      }
  Operation *call = make(loc, "inet.call", in, out, {b.getNamedAttr("callee", FlatSymbolRefAttr::get(to.func.getNameAttr()))});
  unsigned n = c->getNumResults();
  if (n) c->getResult(0).replaceAllUsesWith(call->getResult(0));
  for (auto [i, k] : llvm::enumerate(back)) now[k] = call->getResult(n + i);
  c.erase();
}

void Function::rewriteOp(Operation *op) {
  Location loc = op->getLoc();
  b.setInsertionPoint(op);
  if (auto g = dyn_cast<L::GEPOp>(op)) {
    Ref r = ref(g.getRes());
    if (r.kind != Ref::Dyn) return;
    auto &rs = objects[r.obj].layout.regions;
    Walk w = walk(g);
    Ref base = ref(g.getBase());
    Value at = base.kind == Ref::Dyn ? index.at(g.getBase()) : num(loc, 0);
    int64_t late = w.index; // constants last: they often cancel
    for (auto &t : w.terms) {
      if (t.count) {
        Value i = add(loc, at, num(loc, std::exchange(late, 0)));
        if (t.shift) make(loc, "inet.index", {L::AShrOp::create(b, loc, i, num(loc, t.shift)), num(loc, t.count)}, i64);
        else i = make(loc, "inet.index", {i, num(loc, t.count)}, i64)->getResult(0);
        at = i;
        continue;
      }
      Value v = t.v;
      if (v.getType() != i64) v = L::SExtOp::create(b, loc, i64, v);
      if (t.times != 1) v = L::MulOp::create(b, loc, v, num(loc, t.times));
      at = add(loc, at, v);
    }
    at = add(loc, at, num(loc, late));
    if (!(w.to == r)) // a loop made this one more general
      if (auto more = rs[r.region].pos(w.to.at, w.to.depth, r.depth, true)) at = add(loc, at, num(loc, more->index));
    index[g.getRes()] = at;
  } else if (auto s = dyn_cast<L::SelectOp>(op); s && isPtr(s.getType())) {
    Ref r = ref(s.getRes());
    if (r.kind != Ref::Dyn) return;
    Value x = indexOf(loc, s.getTrueValue(), r), y = indexOf(loc, s.getFalseValue(), r);
    index[s.getRes()] = L::SelectOp::create(b, loc, s.getCondition(), x, y);
  } else if (auto l = dyn_cast<L::LoadOp>(op)) {
    unsigned w = l.getType().getIntOrFloatBitWidth();
    Value v;
    if (auto c = constLoad(l)) v = num(loc, *c, w);
    else {
      auto ps = placesOf(l.getAddr(), w);
      int64_t at = 0;
      for (auto &p : ps) { // little-endian: the first element is the lowest part
        Value x = read(loc, p);
        if (ps.size() > 1) x = L::ZExtOp::create(b, loc, l.getType(), x);
        if (at) x = L::ShlOp::create(b, loc, x, num(loc, at, w));
        v = v ? L::OrOp::create(b, loc, v, x).getResult() : x;
        at += region(p.slot).width;
      }
    }
    l.getRes().replaceAllUsesWith(v);
    l.erase();
  } else if (auto s = dyn_cast<L::StoreOp>(op)) {
    unsigned w = s.getValue().getType().getIntOrFloatBitWidth();
    int64_t at = 0;
    for (auto &p : placesOf(s.getAddr(), w)) {
      Value x = s.getValue();
      if (at) x = L::LShrOp::create(b, loc, x, num(loc, at, w));
      if (region(p.slot).width != w) x = L::TruncOp::create(b, loc, b.getIntegerType(region(p.slot).width), x);
      write(loc, p, x);
      at += region(p.slot).width;
    }
    s.erase();
  } else if (isBlockOp(op)) {
    std::string why;
    std::vector<std::pair<Place, Value>> later; // read everything before writing: the ranges may overlap
    auto steps = *stepsOf(op, why);
    for (auto &st : steps) {
      int to = st.to.slot, from = st.from.slot;
      switch (st.kind) {
      case Step::Put: write(loc, st.to, num(loc, st.values[0], region(to).width)); break;
      case Step::Fill: now[to] = fresh(loc, to, st.values); break;
      case Step::Copy: {
        Value v = read(loc, st.from);
        unsigned w = region(to).width;
        int64_t have = region(from).width;
        if (have == w) {
          later.push_back({st.to, v});
          break;
        }
        v = L::ZExtOp::create(b, loc, i64, v);
        if (st.shift) v = L::LShrOp::create(b, loc, v, num(loc, st.shift)), have -= st.shift;
        for (auto &p : st.more) {
          Value part = L::ZExtOp::create(b, loc, i64, read(loc, p));
          v = L::OrOp::create(b, loc, v, L::ShlOp::create(b, loc, part, num(loc, have)));
          have += region(p.slot).width;
        }
        later.push_back({st.to, w == 64 ? v : L::TruncOp::create(b, loc, b.getIntegerType(w), v).getResult()});
        break;
      }
      case Step::CopyAll:
      case Step::MoveAll: {
        bool move = st.kind == Step::MoveAll;
        Value v;
        if (st.fromLevels) { // take a branch, or a copy of it
          SmallVector<NamedAttribute> attrs{size(from), b.getNamedAttr("levels", b.getI64IntegerAttr(st.fromLevels))};
          if (move) attrs.push_back(b.getNamedAttr("move", b.getUnitAttr()));
          Operation *c = make(loc, "inet.read", {current(loc, from), position(loc, st.from)}, {tree, tree}, attrs);
          v = c->getResult(0), now[from] = c->getResult(1);
        } else if (move || single(from)) {
          v = current(loc, from);
          if (move) now[from] = {};
        } else {
          Operation *c = make(loc, "inet.copy", current(loc, from), {tree, tree});
          now[from] = c->getResult(0), v = c->getResult(1);
        }
        if (st.toLevels)
          v = make(loc, "inet.write", {current(loc, to), position(loc, st.to), v}, tree,
                   {size(to), b.getNamedAttr("levels", b.getI64IntegerAttr(st.toLevels))})->getResult(0);
        now[to] = v;
        break;
      }
      }
    }
    for (auto &[p, v] : later) write(loc, p, v);
    op->erase();
  } else if (isa<L::AllocaOp, L::LifetimeStartOp, L::LifetimeEndOp>(op)) {
    std::vector<int> uses, starts;
    effects(op, uses, starts);
    for (int k : starts) now[k] = {};
    if (!isa<L::AllocaOp>(op)) op->erase();
  } else if (auto c = dyn_cast<L::CallOp>(op)) {
    rewriteCall(c);
  } else if (auto c = dyn_cast<L::ICmpOp>(op); c && refs.count(c.getLhs())) { // block arguments are i64 by now
    if (apart(c)) return op->setOperands({num(loc, 0), num(loc, 1)});
    Ref r = common(c.getLhs(), c.getRhs());
    Value x = indexOf(loc, c.getLhs(), r), y = indexOf(loc, c.getRhs(), r);
    op->setOperands({x, y});
  } else if (auto s = dyn_cast<L::SubOp>(op)) {
    auto x = s.getLhs().getDefiningOp<L::PtrToIntOp>(), y = s.getRhs().getDefiningOp<L::PtrToIntOp>();
    if (!x || !y) return;
    Ref r = common(x.getArg(), y.getArg());
    Value n = L::SubOp::create(b, loc, indexOf(loc, x.getArg(), r), indexOf(loc, y.getArg(), r));
    if (r.kind == Ref::Dyn) {
      auto &x = objects[r.obj].layout.regions[r.region];
      if (int s = x.shift(r.depth - 1)) n = L::AShrOp::create(b, loc, n, num(loc, s));
      if (int64_t e = x.dims[r.depth - 1].stride; e != 1) n = L::MulOp::create(b, loc, n, num(loc, e));
    }
    s.getRes().replaceAllUsesWith(n);
    s.erase();
  } else if (isa<L::ReturnOp>(op)) {
    std::vector<int> uses, starts;
    effects(op, uses, starts);
    SmallVector<Value> more;
    for (int k : uses) more.push_back(current(loc, k));
    op->insertOperands(op->getNumOperands(), more);
  }
}

void Function::rewrite() {
  size_t n = slots.size();
  // Where is each slot still needed? Only there does it get a phi.
  struct Live { std::vector<bool> start, in; };
  llvm::DenseMap<Block *, Live> live;
  for (Block &blk : func.getBody()) {
    Live l{std::vector<bool>(n), std::vector<bool>(n)};
    for (Operation &op : blk) {
      std::vector<int> uses, starts;
      effects(&op, uses, starts);
      for (int k : uses)
        if (!l.start[k]) l.in[k] = true;
      for (int k : starts) l.start[k] = true;
    }
    live[&blk] = l;
  }
  for (bool changed = true; std::exchange(changed, false);)
    for (Block &blk : func.getBody())
      for (Block *s : blk.getSuccessors())
        for (size_t k = 0; k < n; k++)
          if (live[s].in[k] && !live[&blk].start[k] && !live[&blk].in[k]) live[&blk].in[k] = changed = true;

  auto several = [](Block *x) { return !x->hasNoPredecessors() && std::next(x->pred_begin()) != x->pred_end(); };
  llvm::DenseMap<Block *, std::vector<Value>> last;
  llvm::DenseMap<Block *, std::vector<int>> phis;
  Block &entry = func.getBody().front();
  for (Block &blk : func.getBody()) {
    last[&blk].resize(n);
    if (blk.isEntryBlock()) continue;
    for (BlockArgument a : blk.getArguments())
      if (isPtr(a.getType())) a.setType(i64), index[a] = a;
    if (several(&blk))
      for (size_t k = 0; k < n; k++)
        if (live[&blk].in[k]) {
          last[&blk][k] = blk.addArgument(typeOf(k), func.getLoc());
          phis[&blk].push_back(k);
        }
  }
  // Exact pointer arguments disappear, others become indices, and the caller's regions follow.
  llvm::BitVector gone(entry.getNumArguments());
  for (BlockArgument a : entry.getArguments())
    if (isPtr(a.getType())) {
      if (ref(a).kind == Ref::Dyn) a.setType(i64), index[a] = a;
      else gone.set(a.getArgNumber());
    }
  for (int o = 0; o < external; o++)
    for (size_t r = 0; r < objects[o].layout.regions.size(); r++) {
      int k = objects[o].firstSlot + r;
      last[&entry][k] = entry.addArgument(typeOf(k), func.getLoc());
    }

  for (Block *blk : llvm::ReversePostOrderTraversal<Block *>(&entry)) {
    now = !blk->isEntryBlock() && !several(blk) ? last[*blk->pred_begin()] : last[blk];
    for (Operation &op : llvm::make_early_inc_range(*blk)) rewriteOp(&op);
    last[blk] = now;
  }

  // Hand each block what its arguments stand for at the end of every predecessor.
  for (Block &p : func.getBody()) {
    auto br = dyn_cast<BranchOpInterface>(p.getTerminator());
    if (!br) continue;
    b.setInsertionPoint(br);
    now = last[&p];
    for (unsigned i = 0; i < br->getNumSuccessors(); i++) {
      Block *s = br->getSuccessor(i);
      SuccessorOperands ops = br.getSuccessorOperands(i);
      for (unsigned j = 0; j < ops.size(); j++)
        if (Value v = ops[j]; v && isPtr(v.getType())) {
          Ref r = ref(s->getArgument(j));
          br->setOperand(ops.getOperandIndex(j), indexOf(br.getLoc(), v, r));
        }
      if (auto it = phis.find(s); it != phis.end())
        for (int k : it->second) {
          Value v = current(br.getLoc(), k);
          br.getSuccessorOperands(i).append(v);
        }
    }
    last[&p] = now;
  }

  // Whatever still computes pointers is unused now.
  std::vector<Operation *> dead;
  func.walk([&](Operation *op) {
    if (isa<L::AllocaOp, L::GEPOp, L::AddressOfOp, L::PtrToIntOp>(op) || (isa<L::SelectOp>(op) && isPtr(op->getResult(0).getType())))
      dead.push_back(op);
  });
  for (Operation *op : dead) op->dropAllReferences();
  for (Operation *op : dead) {
    op->dropAllUses();
    op->erase();
  }
  for (unsigned i = 0; i < gone.size(); i++)
    if (gone[i]) entry.getArgument(i).dropAllUses();
  entry.eraseArguments([&](BlockArgument a) { return a.getArgNumber() < gone.size() && gone[a.getArgNumber()]; });
}

} // namespace

void lowerMemory(ModuleOp module, L::LLVMFuncOp entry, const std::function<void(L::LLVMFuncOp)> &checkFn,
                 const Reject &reject, const bool &failed) {
  Pass p(module);
  p.version(entry, std::vector<Ref>(entry.getNumArguments()), {});
  for (size_t i = 0; i < p.todo.size(); i++) { // grows as calls are found
    checkFn(p.todo[i]->func);
    p.todo[i]->check(reject);
    if (failed && i > 50) break;
  }
  if (failed) return;
  for (Function *f : p.todo) f->rewrite();
}
