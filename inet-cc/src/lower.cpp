#include "lower.h"
#include "memory.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/TypeSwitch.h"
#include "llvm/Demangle/Demangle.h"
#include "mlir/Analysis/Liveness.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include <map>
#include <memory>
#include <optional>

using namespace mlir;
namespace L = mlir::LLVM;

namespace {

std::string sourceName(StringRef sym) {
  std::string s = llvm::demangle(sym.str());
  return s.substr(0, s.find('('));
}

bool okType(Type t) {
  auto i = dyn_cast<IntegerType>(t);
  return i && i.getWidth() >= 1 && i.getWidth() <= 64;
}
unsigned widthOf(Value v) { return cast<IntegerType>(v.getType()).getWidth(); }

struct Lower {
  ModuleOp module;
  Program prog;

  struct Fn {
    L::LLVMFuncOp op;
    std::unique_ptr<Liveness> live;
    llvm::DenseMap<Value, int> order; // for deterministic parameter order
    std::string name;
  };
  std::map<Operation *, Fn> fns;
  llvm::DenseMap<Operation *, int> fnDef;
  llvm::DenseMap<Block *, int> blockDef;
  llvm::DenseMap<Value, Value> alias; // argument of a one-edge block -> what is passed

  // A net still to be filled in: `params` are the values it receives.
  struct Work {
    int def;
    std::vector<Value> params;
    Block *block;             // body to compile, or
    Block *jumpTo;            // edge net: just forward to this block
    std::vector<Value> jumpArgs;
  };
  std::vector<Work> work;

  // ---- pass 1: check the subset ----
  bool bad = false;
  void reject(Operation *op, const Twine &why) {
    op->emitError() << why;
    bad = true;
  }

  void check(L::LLVMFuncOp entry) {
    for (BlockArgument a : entry.getArguments())
      if (!okType(a.getType()))
        reject(entry, "function '" + sourceName(entry.getName()) + "' has a parameter that is not a number of up to 64 "
                      "bits; a function you run from the command line cannot take anything else");
    if (bad) fatal("the program uses C++ outside the supported subset");
    auto checkFn = [&](L::LLVMFuncOp fn) {
      if (fn.isVarArg()) reject(fn, "variadic functions are not supported");
      fn.walk([&](Operation *op) {
        if (op != fn.getOperation()) checkOp(op);
      });
    };
    lowerMemory(module, entry, checkFn, [&](Operation *op, const Twine &why) { reject(op, why); }, bad);
    if (bad) fatal("the program uses C++ outside the supported subset");
  }

  void checkOp(Operation *op) {
    if (op->getName().getStringRef() == "inet.op") return; // made by floatsToBits()
    if (isa<L::LoadOp, L::StoreOp, L::AllocaOp, L::GEPOp, L::AddressOfOp, L::MemcpyOp, L::MemmoveOp, L::MemsetOp,
            L::LifetimeStartOp, L::LifetimeEndOp, L::PtrToIntOp>(op))
      return; // lowerMemory() looks at these
    if (isa<L::StackSaveOp, L::StackRestoreOp>(op))
      return reject(op, "arrays whose size is only known at run time are not supported; use std::vector");
    if (auto call = dyn_cast<L::CallOp>(op)) {
      if (!call.getCallee()) return reject(op, "calls through function pointers are not supported");
      auto callee = module.lookupSymbol<L::LLVMFuncOp>(*call.getCallee());
      if (!callee) return reject(op, "unknown callee");
      if (isBuiltin(callee.getName())) return;
      if (callee.isExternal())
        return reject(op, "function '" + sourceName(callee.getName()) + "' has no body here, so it cannot be compiled");
    } else if (!isa<L::AddOp, L::SubOp, L::MulOp, L::SDivOp, L::UDivOp, L::SRemOp, L::URemOp, L::AndOp, L::OrOp,
                    L::XOrOp, L::ShlOp, L::LShrOp, L::AShrOp, L::ICmpOp, L::SExtOp, L::ZExtOp, L::TruncOp,
                    L::FreezeOp, L::SelectOp, L::ConstantOp, L::ZeroOp, L::UndefOp, L::PoisonOp, L::SMaxOp,
                    L::SMinOp, L::UMaxOp, L::UMinOp, L::AbsOp, L::BrOp, L::CondBrOp, L::SwitchOp, L::ReturnOp,
                    L::UnreachableOp, L::Trap, L::NoAliasScopeDeclOp>(op)) {
      return reject(op, "operation '" + op->getName().getStringRef() + "' is not supported");
    }
    // Pointers are left to lowerMemory() too.
    auto tys = [&](auto range) {
      return llvm::all_of(range, [](Type t) { return okType(t) || isa<L::LLVMPointerType>(t); });
    };
    auto grouped = [](Type t) { return isa<L::LLVMStructType, L::LLVMArrayType>(t); };
    if (llvm::any_of(op->getOperandTypes(), grouped) || llvm::any_of(op->getResultTypes(), grouped))
      return reject(op, "passing or returning a small struct by value is not supported here; use a reference");
    if (!tys(op->getOperandTypes()) || !tys(op->getResultTypes()))
      reject(op, "only integers of up to 64 bits, float and double are supported here");
  }

  // ---- pass 2: close the blocks ----
  static bool oneEdge(Block *b) {
    auto it = b->pred_begin();
    return it != b->pred_end() && ++it == b->pred_end();
  }

  // Follows aliases and operations that do not change the canonical integer.
  Value resolve(Value v) {
    for (;;) {
      if (auto it = alias.find(v); it != alias.end()) v = it->second;
      else if (auto s = v.getDefiningOp<L::SExtOp>()) v = s.getArg();
      else if (auto f = v.getDefiningOp<L::FreezeOp>()) v = f->getOperand(0);
      else return v;
    }
  }
  static std::optional<int64_t> constant(Value v) {
    Operation *op = v.getDefiningOp();
    if (!op) return {};
    if (auto c = dyn_cast<L::ConstantOp>(op))
      if (auto a = dyn_cast<IntegerAttr>(c.getValue())) return a.getValue().getSExtValue();
    if (isa<L::ZeroOp, L::UndefOp, L::PoisonOp>(op)) return 0;
    return {};
  }

  int newDef(std::string name) {
    prog.defs.push_back({});
    prog.defs.back().name = std::move(name);
    return prog.defs.size() - 1;
  }

  Fn &fnInfo(L::LLVMFuncOp f) {
    Fn &fn = fns[f];
    if (fn.op) return fn;
    fn.op = f;
    fn.name = sourceName(f.getName());
    for (auto &other : fns) // overloads share a source name
      if (other.first != f.getOperation() && other.second.name == fn.name) fn.name = f.getName().str();
    fn.live = std::make_unique<Liveness>(f);
    int n = 0;
    for (Block &b : f.getBody()) {
      for (Value a : b.getArguments()) fn.order[a] = n++;
      for (Operation &op : b)
        for (Value r : op.getResults()) fn.order[r] = n++;
      if (oneEdge(&b))
        for (auto it = b.pred_begin(); it != b.pred_end(); ++it) {
          auto ops = cast<BranchOpInterface>((*it)->getTerminator()).getSuccessorOperands(it.getSuccessorIndex());
          for (auto [i, a] : llvm::enumerate(b.getArguments())) alias[a] = ops[i];
        }
    }
    return fn;
  }
  Fn &fnOf(Block *b) { return fns.at(b->getParentOp()); }

  // Values from outside that must be handed to the block, apart from its own arguments.
  std::vector<Value> needs(Block *b) {
    Fn &fn = fnOf(b);
    std::vector<Value> in(fn.live->getLiveIn(b).begin(), fn.live->getLiveIn(b).end());
    if (oneEdge(b))
      for (Value a : b->getArguments())
        if (!a.use_empty()) in.push_back(a);
    llvm::SetVector<Value> out;
    for (Value v : in)
      if (Value r = resolve(v); !constant(r)) out.insert(r);
    auto vec = out.takeVector();
    llvm::sort(vec, [&](Value x, Value y) { return fn.order.at(x) < fn.order.at(y); });
    return {vec.begin(), vec.end()};
  }

  std::string blockName(Block *b) {
    return fnOf(b).name + ".bb" + std::to_string(std::distance(b->getParent()->begin(), b->getIterator()));
  }

  int defOfFn(L::LLVMFuncOp f) {
    auto [it, fresh] = fnDef.try_emplace(f, -1);
    if (!fresh) return it->second;
    Fn &fn = fnInfo(f);
    int d = it->second = newDef(fn.name);
    Block *entry = &f.getBody().front();
    work.push_back({d, {entry->args_begin(), entry->args_end()}, entry, nullptr, {}});
    return d;
  }

  int defOfBlock(Block *b) {
    auto [it, fresh] = blockDef.try_emplace(b, -1);
    if (!fresh) return it->second;
    int d = it->second = newDef(blockName(b));
    std::vector<Value> params;
    if (!oneEdge(b)) params.assign(b->args_begin(), b->args_end());
    for (Value v : needs(b)) params.push_back(v);
    work.push_back({d, params, b, nullptr, {}});
    return d;
  }

  void compile(Work w) {
    Def d; // prog.defs may grow while we work, so fill in a local one
    d.name = prog.defs[w.def].name;
    llvm::DenseMap<Value, int> env;
    auto def = [&](Value v) {
      if (isa<OpaqueType>(v.getType())) d.trees.insert(d.nextId);
      return env[v] = d.nextId++;
    };
    auto use = [&](Value v) {
      v = resolve(v);
      if (auto c = constant(v)) return Operand::cst(*c);
      auto it = env.find(v);
      if (it == env.end()) fatal("internal: @" + d.name + " uses a value it did not receive");
      return Operand::val(it->second);
    };
    for (Value v : w.params) d.params.push_back(def(v));
    // Every net takes at least one argument, so that it unfolds only when called.
    auto pad = [](std::vector<Operand> &a) { if (a.empty()) a.push_back(Operand::cst(0)); };
    if (d.params.empty()) d.params.push_back(d.nextId++);

    auto jump = [&](Block *to, auto args) {
      d.term.kind = Term::Jump;
      d.term.target = defOfBlock(to);
      if (!oneEdge(to))
        for (Value v : args) d.term.args.push_back(use(v));
      for (Value v : needs(to)) d.term.args.push_back(use(v));
      pad(d.term.args);
    };

    // One argument tuple must serve every branch: pass the union of their needs.
    auto branch = [&](BranchOpInterface br, Value cond, std::vector<std::optional<int64_t>> labels) {
      Operation *op = br;
      Fn &fn = fnOf(op->getBlock());
      llvm::SetVector<Value> all;
      std::vector<std::vector<Value>> args(op->getNumSuccessors());
      for (unsigned i = 0; i < op->getNumSuccessors(); i++) {
        Block *to = op->getSuccessor(i);
        if (!oneEdge(to))
          for (Value v : br.getSuccessorOperands(i).getForwardedOperands()) {
            args[i].push_back(v);
            if (Value r = resolve(v); !constant(r)) all.insert(r);
          }
        for (Value v : needs(to)) all.insert(v);
      }
      auto tuple = all.takeVector();
      llvm::sort(tuple, [&](Value x, Value y) { return fn.order.at(x) < fn.order.at(y); });
      std::vector<Value> params(tuple.begin(), tuple.end());
      d.term.kind = Term::Switch;
      d.term.v = use(cond);
      for (Value v : params) d.term.args.push_back(use(v));
      pad(d.term.args);
      for (unsigned i = 0; i < op->getNumSuccessors(); i++) {
        Block *to = op->getSuccessor(i);
        int t;
        if (oneEdge(to)) {
          t = newDef(blockName(to));
          work.push_back({t, params, to, nullptr, {}});
        } else {
          t = newDef(d.name + ".to" + std::to_string(i));
          work.push_back({t, params, nullptr, to, args[i]});
        }
        if (labels[i]) d.term.cases.push_back({*labels[i], t});
        else d.term.target = t;
      }
    };

    if (w.jumpTo) {
      jump(w.jumpTo, w.jumpArgs);
      prog.defs[w.def] = std::move(d);
      return;
    }

    auto emit = [&](Opc o, unsigned width, Operand a, Operand b) {
      d.body.push_back({.kind = Instr::Op, .op = o, .width = width, .in = {a, b}, .out = {d.nextId}});
      return d.nextId++;
    };
    // A block reached only by one plain jump continues in the same net.
    for (Block *cur = w.block, *next = nullptr; cur; cur = std::exchange(next, nullptr))
    for (Operation &op : *cur) {
      if (isa<L::Trap>(op)) { // nothing after it may run
        d.term.kind = Term::Trap;
        break;
      }
      if (op.getName().getDialectNamespace() == "inet") {
        StringRef what = op.getName().stripDialect();
        if (what == "op") {
          auto attr = [&](StringRef name) { return op.getAttrOfType<IntegerAttr>(name).getInt(); };
          env[op.getResult(0)] = emit(Opc(attr("op")), attr("width"), use(op.getOperand(0)),
                                      op.getNumOperands() == 2 ? use(op.getOperand(1)) : Operand::cst(attr("right")));
          continue;
        }
        if (what == "index") {
          env[op.getResult(0)] = emit(Opc::Index, 64, use(op.getOperand(0)), use(op.getOperand(1)));
          continue;
        }
        Instr i{.kind = what == "new" ? Instr::New : what == "read" ? Instr::Read : what == "write" ? Instr::Write
                        : what == "copy" ? Instr::Dup : Instr::Call, .in = {}, .out = {}};
        if (auto n = op.getAttrOfType<IntegerAttr>("size")) // an untouched tree grows to any size
          i.size = n.getInt() < (1 << 28) || op.getAttr("fill") ? n.getInt() : i.kind == Instr::New ? 1 : 0;
        if (auto n = op.getAttrOfType<IntegerAttr>("levels")) i.levels = n.getInt();
        i.move = op.hasAttr("move");
        if (auto f = op.getAttrOfType<FlatSymbolRefAttr>("callee")) i.callee = defOfFn(module.lookupSymbol<L::LLVMFuncOp>(f.getValue()));
        if (auto f = op.getAttrOfType<IntegerAttr>("fill")) i.fill = f.getInt() ? Ones : Zeros;
        if (auto vs = op.getAttrOfType<DenseI64ArrayAttr>("values"))
          for (int64_t v : vs.asArrayRef()) i.in.push_back(Operand::cst(v));
        for (Value v : op.getOperands()) i.in.push_back(use(v));
        for (Value r : op.getResults()) i.out.push_back(def(r));
        if (i.kind == Instr::Call) pad(i.in);
        if (i.out.empty()) i.out.push_back(d.nextId++); // a void call returns a dummy number
        d.body.push_back(std::move(i));
        continue;
      }
      auto bin = [&](Opc o) {
        env[op.getResult(0)] = emit(o, widthOf(op.getOperand(0)), use(op.getOperand(0)), use(op.getOperand(1)));
      };
      llvm::TypeSwitch<Operation *>(&op)
          .Case<L::ConstantOp, L::ZeroOp, L::UndefOp, L::PoisonOp, L::SExtOp, L::FreezeOp,
                L::NoAliasScopeDeclOp>([](auto) {})
          .Case([&](L::AddOp) { bin(Opc::Add); })
          .Case([&](L::SubOp) { bin(Opc::Sub); })
          .Case([&](L::MulOp) { bin(Opc::Mul); })
          .Case([&](L::SDivOp) { bin(Opc::SDiv); })
          .Case([&](L::UDivOp) { bin(Opc::UDiv); })
          .Case([&](L::SRemOp) { bin(Opc::SRem); })
          .Case([&](L::URemOp) { bin(Opc::URem); })
          .Case([&](L::AndOp) { bin(Opc::And); })
          .Case([&](L::OrOp) { bin(Opc::Or); })
          .Case([&](L::XOrOp) { bin(Opc::Xor); })
          .Case([&](L::ShlOp) { bin(Opc::Shl); })
          .Case([&](L::LShrOp) { bin(Opc::LShr); })
          .Case([&](L::AShrOp) { bin(Opc::AShr); })
          .Case([&](L::SMaxOp) { bin(Opc::SMax); })
          .Case([&](L::SMinOp) { bin(Opc::SMin); })
          .Case([&](L::UMaxOp) { bin(Opc::UMax); })
          .Case([&](L::UMinOp) { bin(Opc::UMin); })
          .Case([&](L::ICmpOp c) {
            switch (c.getPredicate()) {
            case L::ICmpPredicate::eq: return bin(Opc::Eq);
            case L::ICmpPredicate::ne: return bin(Opc::Ne);
            case L::ICmpPredicate::slt: return bin(Opc::SLt);
            case L::ICmpPredicate::sle: return bin(Opc::SLe);
            case L::ICmpPredicate::sgt: return bin(Opc::SGt);
            case L::ICmpPredicate::sge: return bin(Opc::SGe);
            case L::ICmpPredicate::ult: return bin(Opc::ULt);
            case L::ICmpPredicate::ule: return bin(Opc::ULe);
            case L::ICmpPredicate::ugt: return bin(Opc::UGt);
            case L::ICmpPredicate::uge: return bin(Opc::UGe);
            }
          })
          .Case([&](L::AbsOp) { // max(x, 0 - x)
            Value x = op.getOperand(0);
            int neg = emit(Opc::Sub, widthOf(x), Operand::cst(0), use(x));
            env[op.getResult(0)] = emit(Opc::SMax, widthOf(x), use(x), Operand::val(neg));
          })
          .Case([&](L::ZExtOp) {
            Value x = op.getOperand(0);
            env[op.getResult(0)] = emit(Opc::And, 64, use(x), Operand::cst((int64_t)zeroExt(-1, widthOf(x))));
          })
          .Case([&](L::TruncOp) {
            env[op.getResult(0)] = emit(Opc::And, widthOf(op.getResult(0)), use(op.getOperand(0)), Operand::cst(-1));
          })
          .Case([&](L::SelectOp s) {
            d.body.push_back({.kind = Instr::Select,
                              .in = {use(s.getCondition()), use(s.getTrueValue()), use(s.getFalseValue())},
                              .out = {def(s.getRes())}});
          })
          .Case([&](L::ReturnOp r) {
            d.term.kind = Term::Return;
            for (Value v : r->getOperands()) d.term.args.push_back(use(v));
            pad(d.term.args);
          })
          .Case([&](L::UnreachableOp) { d.term.kind = Term::Trap; })
          .Case([&](L::BrOp b) { 
            if (oneEdge(b.getDest())) next = b.getDest();
            else jump(b.getDest(), b.getDestOperands());
          })
          .Case([&](L::CondBrOp b) { branch(b, b.getCondition(), {std::nullopt, 0}); })
          .Case([&](L::SwitchOp s) {
            std::vector<std::optional<int64_t>> labels{std::nullopt}; // the default is successor 0
            if (auto vals = s.getCaseValues())
              for (const APInt &v : vals->getValues<APInt>()) labels.push_back(v.getSExtValue());
            branch(s, s.getValue(), labels);
          })
          .Default([&](Operation *) { fatal("internal: unhandled operation passed the subset check"); });
    }
    prog.defs[w.def] = std::move(d);
  }

  L::LLVMFuncOp findEntry(const std::string &name) {
    std::vector<L::LLVMFuncOp> hits;
    std::string known;
    for (auto f : module.getOps<L::LLVMFuncOp>()) {
      if (f.isExternal()) continue;
      if (f.getName() == name) return f;
      if (llvm::demangle(f.getName().str()).find(")::") != std::string::npos) continue; // a lambda or local class inside
      if (sourceName(f.getName()) == name) hits.push_back(f);
      known += " " + sourceName(f.getName());
    }
    if (hits.empty()) fatal("no function named '" + name + "'; found:" + known);
    if (hits.size() > 1) fatal("'" + name + "' is overloaded; pass its mangled name instead");
    return hits[0];
  }

  Program run(const std::string &name) {
    L::LLVMFuncOp f = findEntry(name);
    prog.entry = defOfFn(f);
    for (BlockArgument a : f.getArguments()) prog.argWidths.push_back(widthOf(a));
    prog.argFloats.resize(prog.argWidths.size());
    if (auto k = f->getAttrOfType<DenseBoolArrayAttr>("inet.float_args"))
      prog.argFloats.assign(k.asArrayRef().begin(), k.asArrayRef().end());
    prog.retFloat = f->hasAttr("inet.float_result");
    if (auto t = dyn_cast<IntegerType>(f.getFunctionType().getReturnType())) prog.retWidth = t.getWidth();
    while (!work.empty()) {
      Work w = std::move(work.back());
      work.pop_back();
      compile(std::move(w));
    }
    return std::move(prog);
  }
};

} // namespace

void prepareModule(ModuleOp module, const std::string &entry) {
  Lower l;
  l.module = module;
  l.check(l.findEntry(entry));
}

Program lowerModule(ModuleOp module, const std::string &entry) {
  Lower l;
  l.module = module;
  return l.run(entry);
}
