// Floating point as plain bits: a double is the 64-bit integer with the same bits, a float
// the 32-bit one. Every operation on them becomes an inet.op that knows what the bits
// mean, so that the passes after this one, and the net, only ever see integers.
#include "ir.h"
#include "lower.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/ADT/TypeSwitch.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/AttrTypeSubElements.h"
#include "mlir/IR/Builders.h"
#include <optional>

using namespace mlir;
namespace L = mlir::LLVM;

namespace {

bool isFloat(Type t) { return t.isF32() || t.isF64(); }

Type bitsType(Type t) {
  if (isFloat(t)) return IntegerType::get(t.getContext(), t.getIntOrFloatBitWidth());
  if (auto a = dyn_cast<L::LLVMArrayType>(t)) return L::LLVMArrayType::get(bitsType(a.getElementType()), a.getNumElements());
  if (auto s = dyn_cast<L::LLVMStructType>(t); s && !s.isOpaque()) {
    SmallVector<Type> body;
    for (Type e : s.getBody()) body.push_back(bitsType(e));
    if (ArrayRef<Type>(body) != s.getBody()) return L::LLVMStructType::getLiteral(t.getContext(), body, s.isPacked());
  }
  if (auto f = dyn_cast<L::LLVMFunctionType>(t)) {
    SmallVector<Type> in;
    for (Type e : f.getParams()) in.push_back(bitsType(e));
    return L::LLVMFunctionType::get(bitsType(f.getReturnType()), in, f.isVarArg());
  }
  return t;
}

Attribute bitsAttr(Attribute a) {
  if (auto f = dyn_cast<FloatAttr>(a); f && isFloat(f.getType()))
    return IntegerAttr::get(bitsType(f.getType()), f.getValue().bitcastToAPInt());
  if (auto d = dyn_cast<DenseFPElementsAttr>(a); d && isFloat(d.getElementType()))
    return d.mapValues(bitsType(d.getElementType()), [](const APFloat &x) { return x.bitcastToAPInt(); });
  return a;
}

// Library functions that are not LLVM operations.
struct Known { Opc op; int64_t right; };
std::optional<Known> libraryFunction(StringRef name, bool single) {
  if (single && !name.consume_back("f")) return {};
  auto math = [](MathFn f) { return std::optional<Known>({Opc::FMath, (int64_t)f}); };
  return llvm::StringSwitch<std::optional<Known>>(name)
#define F(name) .Case(#name, math(MathFn::name))
      INET_MATH(F)
#undef F
      .Case("pow", Known{Opc::FPow, 0}).Case("atan2", Known{Opc::FAtan2, 0}).Case("hypot", Known{Opc::FHypot, 0})
      .Case("fmod", Known{Opc::FRem, 0}).Case("fmin", Known{Opc::FMin, 0}).Case("fmax", Known{Opc::FMax, 0})
      .Case("copysign", Known{Opc::FCopySign, 0})
      .Default(std::nullopt);
}

struct Floats {
  OpBuilder b;

  Value make(Operation *at, Opc o, unsigned width, ValueRange in, Type out, int64_t right = 0) {
    OperationState st(at->getLoc(), "inet.op");
    st.addOperands(in);
    st.addTypes(out);
    st.addAttribute("op", b.getI64IntegerAttr((int64_t)o));
    st.addAttribute("width", b.getI64IntegerAttr(width));
    if (in.size() == 1) st.addAttribute("right", b.getI64IntegerAttr(right));
    return b.create(st)->getResult(0);
  }

  // The replacement for `op`, or null to leave it (and have it refused later, if it is used).
  Value convert(Operation *op) {
    if (op->getNumResults() != 1 || op->getNumOperands() < 1) return {};
    Type out = op->getResult(0).getType(), in = op->getOperand(0).getType();
    if (!isFloat(in) && !isFloat(out)) return {};
    unsigned w = in.isIntOrFloat() ? in.getIntOrFloatBitWidth() : 0;
    auto same = [&](Opc o, int64_t right = 0) { return make(op, o, w, op->getOperands(), out, right); };
    auto math = [&](MathFn f) { return same(Opc::FMath, (int64_t)f); };
    auto toInt = [&](Value x, Opc o) -> Value {
      if (!out.isInteger() || out.getIntOrFloatBitWidth() > 64) return {};
      return make(op, o, w, x, out, out.getIntOrFloatBitWidth());
    };
    auto rounded = [&](MathFn f) { return toInt(make(op, Opc::FMath, w, op->getOperand(0), in, (int64_t)f), Opc::FToS); };
    if (isFloat(in)) {
      if (auto c = dyn_cast<L::CallOp>(op)) {
        if (!c.getCallee() || out != in) return {};
        auto callee = SymbolTable::lookupNearestSymbolFrom<L::LLVMFuncOp>(op, c.getCalleeAttr());
        auto k = libraryFunction(*c.getCallee(), in.isF32());
        if (!k || !callee || !callee.isExternal() || op->getNumOperands() != (k->op == Opc::FMath ? 1 : 2)) return {};
        return same(k->op, k->right);
      }
      return llvm::TypeSwitch<Operation *, Value>(op)
          .Case([&](L::FAddOp) { return same(Opc::FAdd); })
          .Case([&](L::FSubOp) { return same(Opc::FSub); })
          .Case([&](L::FMulOp) { return same(Opc::FMul); })
          .Case([&](L::FDivOp) { return same(Opc::FDiv); })
          .Case([&](L::FRemOp) { return same(Opc::FRem); })
          .Case([&](L::PowOp) { return same(Opc::FPow); })
          .Case([&](L::ATan2Op) { return same(Opc::FAtan2); })
          .Case([&](L::MinNumOp) { return same(Opc::FMin); })
          .Case([&](L::MaxNumOp) { return same(Opc::FMax); })
          .Case([&](L::CopySignOp) { return same(Opc::FCopySign); })
          // The sign is the highest bit.
          .Case([&](L::FNegOp) { return same(Opc::Xor, canon(1ull << (w - 1), w)); })
          .Case([&](L::FAbsOp) { return same(Opc::And, (int64_t)((1ull << (w - 1)) - 1)); })
          .Case([&](L::SqrtOp) { return math(MathFn::sqrt); })
          .Case([&](L::FFloorOp) { return math(MathFn::floor); })
          .Case([&](L::FCeilOp) { return math(MathFn::ceil); })
          .Case([&](L::FTruncOp) { return math(MathFn::trunc); })
          .Case([&](L::RoundOp) { return math(MathFn::round); })
          .Case([&](L::RintOp) { return math(MathFn::rint); })
          .Case([&](L::NearbyintOp) { return math(MathFn::rint); })
          .Case([&](L::RoundEvenOp) { return math(MathFn::rint); }) // nobody changes the rounding mode
          .Case([&](L::SinOp) { return math(MathFn::sin); })
          .Case([&](L::CosOp) { return math(MathFn::cos); })
          .Case([&](L::TanOp) { return math(MathFn::tan); })
          .Case([&](L::ASinOp) { return math(MathFn::asin); })
          .Case([&](L::ACosOp) { return math(MathFn::acos); })
          .Case([&](L::ATanOp) { return math(MathFn::atan); })
          .Case([&](L::SinhOp) { return math(MathFn::sinh); })
          .Case([&](L::CoshOp) { return math(MathFn::cosh); })
          .Case([&](L::TanhOp) { return math(MathFn::tanh); })
          .Case([&](L::ExpOp) { return math(MathFn::exp); })
          .Case([&](L::Exp2Op) { return math(MathFn::exp2); })
          .Case([&](L::LogOp) { return math(MathFn::log); })
          .Case([&](L::Log2Op) { return math(MathFn::log2); })
          .Case([&](L::Log10Op) { return math(MathFn::log10); })
          .Case<L::LroundOp, L::LlroundOp>([&](auto) { return rounded(MathFn::round); })
          .Case<L::LrintOp, L::LlrintOp>([&](auto) { return rounded(MathFn::rint); })
          .Case([&](L::IsFPClass c) { return same(Opc::FClass, c.getBit()); })
          .Case([&](L::FPExtOp) { return isFloat(out) ? same(Opc::FExt) : Value(); })
          .Case([&](L::FPTruncOp) { return isFloat(out) ? same(Opc::FTrunc) : Value(); })
          .Case([&](L::FPToSIOp) { return toInt(op->getOperand(0), Opc::FToS); })
          .Case([&](L::FPToUIOp) { return toInt(op->getOperand(0), Opc::FToU); })
          .Case([&](L::BitcastOp) { return out.isInteger(w) ? op->getOperand(0) : Value(); })
          .Case([&](L::FCmpOp c) -> Value {
            switch (c.getPredicate()) {
            case L::FCmpPredicate::oeq: return same(Opc::FEq);
            case L::FCmpPredicate::une: return same(Opc::FNe);
            case L::FCmpPredicate::olt: return same(Opc::FLt);
            case L::FCmpPredicate::ole: return same(Opc::FLe);
            case L::FCmpPredicate::ogt: return same(Opc::FGt);
            case L::FCmpPredicate::oge: return same(Opc::FGe);
            case L::FCmpPredicate::ult: return same(Opc::FULt);
            case L::FCmpPredicate::ule: return same(Opc::FULe);
            case L::FCmpPredicate::ugt: return same(Opc::FUGt);
            case L::FCmpPredicate::uge: return same(Opc::FUGe);
            case L::FCmpPredicate::one: return same(Opc::FONe);
            case L::FCmpPredicate::ueq: return same(Opc::FUEq);
            case L::FCmpPredicate::ord: return same(Opc::FOrd);
            case L::FCmpPredicate::uno: return same(Opc::FUno);
            default: return {};
            }
          })
          .Default([](Operation *) { return Value(); });
    }
    if (!in.isInteger() || w > 64) return {};
    unsigned to = out.getIntOrFloatBitWidth();
    Value x = op->getOperand(0);
    if (isa<L::BitcastOp>(op)) return x;
    if (isa<L::SIToFPOp>(op)) return make(op, Opc::SToF, to, x, out);
    if (!isa<L::UIToFPOp>(op)) return {};
    if (w < 64) x = make(op, Opc::And, 64, x, b.getI64Type(), (int64_t)((1ull << w) - 1));
    return make(op, Opc::UToF, to, x, out);
  }
};

} // namespace

void floatsToBits(ModuleOp module) {
  Floats f{OpBuilder(module.getContext())};
  for (auto fn : module.getOps<L::LLVMFuncOp>()) { // main.cpp reads and prints numbers as declared
    SmallVector<bool> args;
    for (Type t : fn.getFunctionType().getParams()) args.push_back(isFloat(t));
    fn->setAttr("inet.float_args", f.b.getDenseBoolArrayAttr(args));
    if (isFloat(fn.getFunctionType().getReturnType())) fn->setAttr("inet.float_result", f.b.getUnitAttr());
  }
  SmallVector<Operation *> ops;
  module.walk([&](Operation *op) { ops.push_back(op); });
  for (Operation *op : ops) {
    f.b.setInsertionPoint(op);
    if (Value v = f.convert(op)) {
      op->getResult(0).replaceAllUsesWith(v);
      op->erase();
    }
  }
  AttrTypeReplacer r;
  r.addReplacement([](Type t) -> std::optional<std::pair<Type, WalkResult>> {
    if (!isFloat(t) && !isa<L::LLVMArrayType, L::LLVMStructType, L::LLVMFunctionType>(t)) return {};
    return std::pair(bitsType(t), WalkResult::skip());
  });
  r.addReplacement([](Attribute a) -> std::optional<std::pair<Attribute, WalkResult>> {
    if (!isa<FloatAttr, DenseFPElementsAttr>(a)) return {};
    return std::pair(bitsAttr(a), WalkResult::skip());
  });
  // Not the module itself: its data layout also describes float types.
  for (Operation &op : module.getOps()) r.recursivelyReplaceElementsIn(&op, true, false, true);
}
