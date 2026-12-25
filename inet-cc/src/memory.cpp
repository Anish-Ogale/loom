#include "memory.h"
#include "ir.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/RegionGraphTraits.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/DataLayoutInterfaces.h"
#include <optional>

using namespace mlir;
namespace L = mlir::LLVM;

namespace {

constexpr int64_t maxElems = (1 << 28) - 1; // an index must fit in Port::meta
constexpr int64_t maxLiteral = 1 << 16;
constexpr int unknown = -1; // base of a pointer that is not one known array

bool isPtr(Type t) { return isa<L::LLVMPointerType>(t); }

std::optional<int64_t> constInt(Value v) {
  if (auto c = v.getDefiningOp<L::ConstantOp>())
    if (auto a = dyn_cast<IntegerAttr>(c.getValue())) return a.getValue().getSExtValue();
  if (v.getDefiningOp<L::ZeroOp>() && isa<IntegerType>(v.getType())) return 0;
  return {};
}

struct Memory {
  ModuleOp module;
  L::LLVMFuncOp func;
  DataLayout dl;
  Memory(ModuleOp m, L::LLVMFuncOp f) : module(m), func(f), dl(m) {}

  struct Slot { // one local array, or a struct made of equal integers
    L::AllocaOp op;
    int64_t count;
    unsigned width;
    int64_t bytes() const { return width / 8; }
  };
  std::vector<Slot> slots;
  llvm::DenseMap<Value, int> base; // pointer -> slot

  // ---- analysis ----
  // Counts the integers in `t`; false unless all of them have the same width.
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
      return true;
    }
    if (auto s = dyn_cast<L::LLVMStructType>(t)) {
      if (s.isOpaque()) return false;
      int64_t sum = 0;
      for (Type e : s.getBody()) {
        if (!flatten(e, w, n)) return false;
        sum += n;
      }
      n = sum;
      return true;
    }
    return false;
  }

  bool findSlots(const Reject &reject) {
    bool ok = true;
    func.walk([&](L::AllocaOp a) {
      Slot s{a, 0, 0};
      auto len = constInt(a.getArraySize());
      if (!len) return ok = false, reject(a, "arrays whose size is only known at run time are not supported");
      bool flat = flatten(a.getElemType(), s.width, s.count);
      if (flat && *len > 0 && s.count <= maxElems / *len) s.count *= *len;
      else flat = false;
      if (!flat || s.count < 1 || s.count * s.bytes() != (int64_t)dl.getTypeSize(a.getElemType()) * *len)
        return ok = false, reject(a, "only local arrays and objects made of integers of one size are supported "
                                     "(no floats, pointers, mixed sizes, or more than 2^28 elements)");
      base[a.getRes()] = slots.size();
      slots.push_back(s);
    });
    return ok;
  }

  // Which array does each pointer point into? Iterate because of loops.
  void findBases() {
    bool changed = true;
    auto merge = [&](Value to, Value from) {
      auto it = base.find(from);
      if (it == base.end()) return;
      int slot = it->second; // the insertion below may move the entry
      auto [old, fresh] = base.try_emplace(to, slot);
      if (fresh) changed = true;
      else if (old->second != slot && old->second != unknown) old->second = unknown, changed = true;
    };
    for (BlockArgument a : func.getArguments())
      if (isPtr(a.getType())) base[a] = unknown;
    func.walk([&](Operation *op) {
      if (isa<L::AllocaOp, L::GEPOp, L::SelectOp>(op)) return;
      for (Value r : op->getResults())
        if (isPtr(r.getType())) base[r] = unknown;
    });
    while (std::exchange(changed, false))
      for (Block &b : func.getBody()) {
        for (Operation &op : b) {
          if (auto g = dyn_cast<L::GEPOp>(op)) merge(g.getRes(), g.getBase());
          if (auto s = dyn_cast<L::SelectOp>(op); s && isPtr(s.getType()))
            merge(s.getRes(), s.getTrueValue()), merge(s.getRes(), s.getFalseValue());
        }
        if (auto br = dyn_cast<BranchOpInterface>(b.getTerminator()))
          for (unsigned i = 0; i < br->getNumSuccessors(); i++)
            for (auto [arg, v] : llvm::zip(br->getSuccessor(i)->getArguments(),
                                           br.getSuccessorOperands(i).getForwardedOperands()))
              if (isPtr(arg.getType())) merge(arg, v);
      }
  }
  int baseOf(Value p) {
    auto it = base.find(p);
    return it == base.end() ? unknown : it->second;
  }

  // A GEP as an element offset: a constant plus a sum of index * stride.
  struct Offset {
    int64_t cst = 0;
    std::vector<std::pair<Value, int64_t>> terms;
  };
  std::optional<Offset> offsetOf(L::GEPOp g, int64_t bytes) {
    Offset o;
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
      int64_t stride;
      if (std::exchange(first, false)) stride = dl.getTypeSize(t);
      else if (auto a = dyn_cast<L::LLVMArrayType>(t)) {
        t = a.getElementType();
        stride = dl.getTypeSize(t);
      } else if (auto s = dyn_cast<L::LLVMStructType>(t)) {
        if (v) return {};
        int64_t at = 0;
        for (int64_t k = 0;; k++) {
          Type e = s.getBody()[k];
          if (!s.isPacked()) at = llvm::alignTo(at, dl.getTypeABIAlignment(e));
          if (k == c) break;
          at += dl.getTypeSize(e);
        }
        t = s.getBody()[c];
        o.cst += at;
        continue;
      } else return {};
      if (!v) o.cst += c * stride;
      else if (stride % bytes) return {};
      else o.terms.push_back({v, stride / bytes});
    }
    if (o.cst % bytes) return {};
    o.cst /= bytes;
    return o;
  }
  std::optional<int64_t> constOffset(Value p, int64_t bytes) {
    if (p.getDefiningOp<L::AllocaOp>()) return 0;
    auto g = p.getDefiningOp<L::GEPOp>();
    if (!g) return {};
    auto at = constOffset(g.getBase(), bytes);
    auto o = offsetOf(g, bytes);
    if (!at || !o || !o->terms.empty()) return {};
    return *at + o->cst;
  }

  // All elements of a constant global that holds integers of one width.
  std::optional<std::vector<int64_t>> constants(L::AddressOfOp from, unsigned width) {
    auto g = from ? module.lookupSymbol<L::GlobalOp>(from.getGlobalName()) : nullptr;
    if (!g || !g.getConstant()) return {};
    if (Block *b = g.getInitializerBlock()) return evaluate(cast<L::ReturnOp>(b->getTerminator()).getArg(), width);
    return literal(g.getValueOrNull(), g.getGlobalType(), width);
  }
  // Number of elements in `t`; 0 if it has padding or other types than iN.
  int64_t countOf(Type t, unsigned width) {
    int64_t n = 0;
    return flatten(t, width, n) && n * (width / 8) == (int64_t)dl.getTypeSize(t) ? n : 0;
  }
  std::optional<std::vector<int64_t>> literal(Attribute v, Type t, unsigned width) {
    int64_t n = countOf(t, width);
    std::vector<int64_t> out;
    if (!n || !v) return {};
    if (auto i = dyn_cast<IntegerAttr>(v)) out.push_back(i.getValue().getSExtValue());
    else if (isa<L::ZeroAttr>(v)) out.assign(n, 0);
    else if (auto str = dyn_cast<StringAttr>(v); str && width == 8) {
      for (char c : str.getValue()) out.push_back((signed char)c);
    } else if (auto d = dyn_cast<DenseElementsAttr>(v); d && d.getElementType().isInteger(width)) {
      for (const APInt &x : d.getValues<APInt>()) out.push_back(x.getSExtValue());
    }
    if ((int64_t)out.size() != n) return {};
    return out;
  }
  // Structs and arrays of structs are built up by insertvalue operations.
  std::optional<std::vector<int64_t>> evaluate(Value v, unsigned width) {
    std::vector<L::InsertValueOp> parts;
    for (; auto i = v.getDefiningOp<L::InsertValueOp>(); v = i.getContainer()) parts.push_back(i);
    std::optional<std::vector<int64_t>> out;
    if (auto c = v.getDefiningOp<L::ConstantOp>()) out = literal(c.getValue(), v.getType(), width);
    else if (int64_t n = countOf(v.getType(), width); n && (v.getDefiningOp<L::ZeroOp>() || v.getDefiningOp<L::UndefOp>()))
      out.emplace(n, 0);
    if (!out) return {};
    for (auto i : llvm::reverse(parts)) {
      Type t = i.getContainer().getType();
      int64_t at = 0;
      for (int64_t k : i.getPosition())
        if (auto a = dyn_cast<L::LLVMArrayType>(t)) {
          t = a.getElementType();
          at += k * countOf(t, width);
        } else {
          auto body = cast<L::LLVMStructType>(t).getBody();
          for (int64_t j = 0; j < k; j++) at += countOf(body[j], width);
          t = body[k];
        }
      auto part = evaluate(i.getValue(), width);
      if (!part) return {};
      std::copy(part->begin(), part->end(), out->begin() + at);
    }
    return out;
  }
  // LLVM may read an initial value directly from the constant it is copied from.
  std::optional<int64_t> constLoad(L::LoadOp l) {
    auto t = dyn_cast<IntegerType>(l.getType());
    if (!t || t.getWidth() % 8 || t.getWidth() > 64) return {};
    int64_t bytes = t.getWidth() / 8, at = 0;
    Value p = l.getAddr();
    while (auto g = p.getDefiningOp<L::GEPOp>()) {
      auto o = offsetOf(g, bytes);
      if (!o || !o->terms.empty()) return {};
      at += o->cst;
      p = g.getBase();
    }
    auto vs = constants(p.getDefiningOp<L::AddressOfOp>(), t.getWidth());
    if (!vs || at < 0 || at >= (int64_t)vs->size()) return {};
    return (*vs)[at];
  }

  // memset, or memcpy from a constant: writes known numbers to a known range.
  struct Fill {
    int slot = unknown;
    int64_t at = 0, count = 0;
    int64_t same = 0;            // the value of every element, or
    std::vector<int64_t> values; // one value for each
    bool whole = false;
  };
  std::optional<Fill> fillOf(Operation *op, std::string &why) {
    Fill f;
    Value dst = op->getOperand(0), len = op->getOperand(2);
    f.slot = baseOf(dst);
    if (f.slot == unknown) return why = "it writes through a pointer to an unknown array", std::nullopt;
    const Slot &s = slots[f.slot];
    auto at = constOffset(dst, s.bytes()), n = constInt(len);
    if (!at || !n) return why = "its position or length is only known at run time", std::nullopt;
    if (*n % s.bytes() || *at < 0 || *at + *n / s.bytes() > s.count)
      return why = "it does not cover whole elements of one array", std::nullopt;
    f.at = *at;
    f.count = *n / s.bytes();
    f.whole = f.count == s.count;
    if (isa<L::MemsetOp>(op)) {
      auto byte = constInt(op->getOperand(1));
      if (!byte) return why = "its value is only known at run time", std::nullopt;
      f.same = canon((uint64_t)(*byte & 255) * 0x0101010101010101ull, s.width);
    } else {
      auto from = op->getOperand(1).getDefiningOp<L::AddressOfOp>();
      if (!from) return why = "copying one array to another is not supported yet", std::nullopt;
      if (auto vs = constants(from, s.width)) f.values = *vs;
      if ((int64_t)f.values.size() < f.count) return why = "the initial values have an unsupported layout", std::nullopt;
      f.values.resize(f.count);
    }
    if (f.count > maxLiteral && !(f.whole && f.values.empty() && (f.same == 0 || f.same == -1)))
      return why = "it is too large", std::nullopt;
    return f;
  }

  bool onlyConstLoads(Operation *address) { // or copies, which fillOf() checks
    return llvm::all_of(address->getUsers(), [&](Operation *u) {
      if (auto l = dyn_cast<L::LoadOp>(u)) return constLoad(l).has_value();
      if (isa<L::GEPOp>(u)) return baseOf(u->getResult(0)) == unknown && onlyConstLoads(u);
      return isa<L::MemcpyOp>(u) && isa<L::AddressOfOp>(address);
    });
  }

  void check(const Reject &reject) {
    if (!findSlots(reject)) return;
    findBases();
    for (Block &b : func.getBody())
      for (BlockArgument a : b.getArguments())
        if (!b.isEntryBlock() && isPtr(a.getType()) && baseOf(a) == unknown)
          return reject(b.getTerminator(), "a pointer that may point to different arrays is not supported");
    func.walk([&](Operation *op) { checkOp(op, reject); });
  }

  void checkOp(Operation *op, const Reject &reject) {
    auto lost = [&](Value p) {
      if (baseOf(p) != unknown) return false;
      if (p.getDefiningOp<L::AddressOfOp>()) return true; // reported at the addressof
      reject(op, "memory access through a pointer that is not known to point into one local array is not supported");
      return true;
    };
    auto access = [&](Value p, Type t, bool atomic) {
      if (lost(p)) return;
      if (isPtr(t)) return reject(op, "storing pointers in memory is not supported");
      if (atomic) return reject(op, "atomic memory access is not supported");
      if (!t.isInteger(slots[baseOf(p)].width))
        reject(op, "reading or writing memory as a different type is not supported");
    };
    if (isa<L::AllocaOp, L::LifetimeStartOp, L::LifetimeEndOp>(op)) return;
    if (auto l = dyn_cast<L::LoadOp>(op); l && constLoad(l)) return;
    if (auto l = dyn_cast<L::LoadOp>(op)) return access(l.getAddr(), l.getType(), l.getOrdering() != L::AtomicOrdering::not_atomic);
    if (auto s = dyn_cast<L::StoreOp>(op))
      return access(s.getAddr(), s.getValue().getType(), s.getOrdering() != L::AtomicOrdering::not_atomic);
    if (auto g = dyn_cast<L::GEPOp>(op)) {
      if (onlyConstLoads(op)) return;
      if (!lost(g.getBase()) && !offsetOf(g, slots[baseOf(g.getBase())].bytes()))
        reject(op, "pointer arithmetic that does not move by whole elements is not supported");
      return;
    }
    if (isa<L::MemsetOp, L::MemcpyOp>(op)) {
      std::string why;
      if (!fillOf(op, why)) reject(op, "this block copy or fill is not supported: " + why);
      return;
    }
    if (isa<L::AddressOfOp>(op)) {
      if (!onlyConstLoads(op)) reject(op, "memory access to global variables is not supported");
      return;
    }
    bool ptr = llvm::any_of(op->getOperandTypes(), isPtr);
    if (isa<L::CallOp>(op) && ptr)
      return reject(op, "passing an array, object or reference to a function is not supported; --inline may remove the call");
    if (auto c = dyn_cast<L::ICmpOp>(op); c && ptr) {
      if (baseOf(c.getLhs()) == unknown || baseOf(c.getLhs()) != baseOf(c.getRhs()))
        reject(op, "comparing pointers to different arrays, or with null, is not supported");
      return;
    }
    if (auto s = dyn_cast<L::SelectOp>(op); s && isPtr(s.getType())) return void(lost(s.getRes()));
    if (ptr && !isa<L::BrOp, L::CondBrOp, L::SwitchOp>(op)) reject(op, "this use of a pointer is not supported");
  }

  // ---- rewriting ----
  Value makeInt(OpBuilder &b, Location loc, int64_t v, unsigned w = 64) {
    Type t = b.getIntegerType(w);
    return L::ConstantOp::create(b, loc, t, b.getIntegerAttr(t, APInt(w, (uint64_t)v, true, true)));
  }
  Value add(OpBuilder &b, Location loc, Value x, Value y) {
    auto cx = constInt(x), cy = constInt(y);
    if (cx && cy) return makeInt(b, loc, *cx + *cy);
    if (cx == 0) return y;
    if (cy == 0) return x;
    return L::AddOp::create(b, loc, x, y);
  }

  void rewrite() {
    findSlots([](Operation *, const Twine &) { fatal("internal: memory was not checked"); });
    findBases();
    func.walk([&](L::LoadOp l) {
      auto v = baseOf(l.getAddr()) == unknown ? constLoad(l) : std::nullopt;
      if (!v) return;
      OpBuilder b(l);
      l.getRes().replaceAllUsesWith(makeInt(b, l.getLoc(), *v, cast<IntegerType>(l.getType()).getWidth()));
      l.erase();
    });
    bool more = true;
    while (std::exchange(more, false)) // now unused addresses of constants
      func.walk([&](Operation *op) {
        if (isa<L::GEPOp>(op) && op->use_empty()) op->erase(), more = true;
      });
    if (slots.empty()) return;
    // Bases were keyed by values; some of those are gone now.
    base.clear();
    for (size_t i = 0; i < slots.size(); i++) base[slots[i].op.getRes()] = i;
    findBases();
    MLIRContext *ctx = func.getContext();
    Type tree = OpaqueType::get(StringAttr::get(ctx, "inet"), "tree"), i64 = IntegerType::get(ctx, 64);

    // Collect everything that depends on pointers before replacing them.
    llvm::DenseMap<Operation *, int> slotOf;
    llvm::DenseMap<Operation *, Fill> fills;
    func.walk([&](Operation *op) {
      std::string why;
      if (isa<L::AllocaOp>(op)) slotOf[op] = baseOf(op->getResult(0));
      if (isa<L::LifetimeStartOp, L::LifetimeEndOp, L::LoadOp, L::GEPOp>(op)) slotOf[op] = baseOf(op->getOperand(0));
      if (auto s = dyn_cast<L::StoreOp>(op)) slotOf[op] = baseOf(s.getAddr());
      if (isa<L::MemsetOp, L::MemcpyOp>(op)) fills[op] = *fillOf(op, why), slotOf[op] = fills[op].slot;
    });
    auto starts = [&](Operation &op) { // gives the array new contents
      if (isa<L::AllocaOp, L::LifetimeStartOp, L::LifetimeEndOp>(op)) return true;
      auto f = fills.find(&op);
      return f != fills.end() && f->second.whole;
    };

    // Where is each array still needed? Only there does it get a phi.
    size_t n = slots.size();
    struct Live { std::vector<bool> use, start, in; };
    llvm::DenseMap<Block *, Live> live;
    for (Block &b : func.getBody()) {
      Live &l = live[&b] = {std::vector<bool>(n), std::vector<bool>(n), {}};
      for (Operation &op : b) {
        auto it = slotOf.find(&op);
        if (it == slotOf.end() || isa<L::GEPOp>(op) || it->second == unknown) continue;
        if (starts(op)) l.start[it->second] = true;
        else if (!l.start[it->second]) l.use[it->second] = true;
      }
      l.in = l.use;
    }
    for (bool changed = true; std::exchange(changed, false);)
      for (Block &b : func.getBody())
        for (Block *s : b.getSuccessors())
          for (size_t k = 0; k < n; k++)
            if (live[s].in[k] && !live[&b].start[k] && !live[&b].in[k]) live[&b].in[k] = changed = true;

    auto several = [](Block *b) { return !b->hasNoPredecessors() && std::next(b->pred_begin()) != b->pred_end(); };
    llvm::DenseMap<Block *, std::vector<Value>> cur; // the current tree of each array; null = no contents
    llvm::DenseMap<Block *, std::vector<int>> phis;
    for (Block &b : func.getBody()) {
      for (BlockArgument a : b.getArguments())
        if (isPtr(a.getType())) a.setType(i64);
      cur[&b].resize(n);
      if (!several(&b)) continue;
      for (size_t k = 0; k < n; k++)
        if (live[&b].in[k]) {
          cur[&b][k] = b.addArgument(tree, func.getLoc());
          phis[&b].push_back(k);
        }
    }

    OpBuilder b(ctx);
    auto make = [&](Location loc, StringRef name, ValueRange in, TypeRange out, ArrayRef<NamedAttribute> attrs) {
      OperationState st(loc, name, in, out, attrs);
      return b.create(st);
    };
    auto size = [&](int k) { return b.getNamedAttr("size", b.getI64IntegerAttr(slots[k].count)); };
    auto fresh = [&](Location loc, int k, const Fill *f = nullptr) -> Value {
      SmallVector<NamedAttribute> attrs{size(k)};
      if (f) {
        std::vector<int64_t> v = f->values;
        if (v.empty() && f->same != 0 && f->same != -1) v.assign(f->count, f->same);
        if (!v.empty()) attrs.push_back(b.getNamedAttr("values", b.getDenseI64ArrayAttr(v)));
        else attrs.push_back(b.getNamedAttr("fill", b.getI64IntegerAttr(f->same)));
      }
      return make(loc, "inet.new", {}, tree, attrs)->getResult(0);
    };

    for (Block *blk : llvm::ReversePostOrderTraversal<Block *>(&func.getBody().front())) {
      auto now = cur[blk];
      if (!blk->isEntryBlock() && !several(blk)) now = cur[*blk->pred_begin()];
      auto treeOf = [&](Location loc, int k) { return now[k] ? now[k] : fresh(loc, k); };
      auto write = [&](Location loc, int k, Value at, Value v) {
        now[k] = make(loc, "inet.write", {treeOf(loc, k), at, v}, tree, {size(k)})->getResult(0);
      };
      for (Operation &op : llvm::make_early_inc_range(*blk)) {
        auto it = slotOf.find(&op);
        if (it == slotOf.end()) {
          if (auto s = dyn_cast<L::SelectOp>(op); s && isPtr(s.getType())) s.getRes().setType(i64);
          continue;
        }
        int k = it->second;
        Location loc = op.getLoc();
        b.setInsertionPoint(&op);
        if (auto g = dyn_cast<L::GEPOp>(op)) {
          Offset o = *offsetOf(g, slots[k].bytes());
          Value at = add(b, loc, g.getBase(), makeInt(b, loc, o.cst));
          for (auto [v, stride] : o.terms) {
            if (v.getType() != i64) v = L::SExtOp::create(b, loc, i64, v);
            if (stride != 1) v = L::MulOp::create(b, loc, v, makeInt(b, loc, stride));
            at = add(b, loc, at, v);
          }
          g.getRes().replaceAllUsesWith(at);
        } else if (auto l = dyn_cast<L::LoadOp>(op)) {
          Operation *r = make(loc, "inet.read", {treeOf(loc, k), l.getAddr()}, {l.getType(), tree}, {size(k)});
          now[k] = r->getResult(1);
          l.getRes().replaceAllUsesWith(r->getResult(0));
        } else if (auto s = dyn_cast<L::StoreOp>(op)) {
          write(loc, k, s.getAddr(), s.getValue());
        } else if (auto f = fills.find(&op); f != fills.end()) {
          const Fill &x = f->second;
          if (x.whole) now[k] = fresh(loc, k, &x);
          else
            for (int64_t i = 0; i < x.count; i++)
              write(loc, k, makeInt(b, loc, x.at + i), makeInt(b, loc, x.values.empty() ? x.same : x.values[i], slots[k].width));
        } else { // the array begins or ends here
          if (isa<L::AllocaOp>(op)) op.getResult(0).replaceAllUsesWith(makeInt(b, loc, 0));
          now[k] = {};
        }
        op.erase();
      }
      cur[blk] = now;
    }

    // Hand each phi the tree at the end of every predecessor.
    for (Block &p : func.getBody()) {
      auto br = dyn_cast<BranchOpInterface>(p.getTerminator());
      if (!br) continue;
      b.setInsertionPoint(br);
      for (unsigned i = 0; i < br->getNumSuccessors(); i++)
        if (auto it = phis.find(br->getSuccessor(i)); it != phis.end())
          for (int k : it->second) {
            if (!cur[&p][k]) cur[&p][k] = fresh(br.getLoc(), k);
            br.getSuccessorOperands(i).append(cur[&p][k]);
          }
    }
  }
};

} // namespace

void checkMemory(ModuleOp module, L::LLVMFuncOp f, const Reject &reject) { Memory(module, f).check(reject); }
void memoryToTrees(ModuleOp module, L::LLVMFuncOp f) { Memory(module, f).rewrite(); }
