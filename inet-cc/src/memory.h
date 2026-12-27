#pragma once
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/BuiltinOps.h"
#include <functional>

using Reject = std::function<void(mlir::Operation *, const llvm::Twine &)>;

// Removes memory from `entry` and every function it calls.
//
// Each local object is split into regions. A single number becomes an ordinary
// SSA value. An array becomes a value of type !inet.tree; every read and write
// takes the current tree and returns the next one:
//   inet.new                  -> tree
//   inet.read  tree, i        -> value, tree
//   inet.write tree, i, value -> tree
//   inet.copy  tree           -> tree, tree
//   inet.index i, n           -> i, after checking i < n
// Blocks with several predecessors receive the current values as arguments
// (their phis). Pointers become i64 element indices.
//
// A function that takes pointers is compiled once for each layout it is called
// with. It receives the regions of the objects behind them and returns their new
// values after its own result: inet.call @f(args, regions) -> result, regions.
//
// `checkFn` runs on every function before it is changed. If it or this pass
// calls `reject`, `failed` must become true and nothing is rewritten.
void lowerMemory(mlir::ModuleOp module, mlir::LLVM::LLVMFuncOp entry,
                 const std::function<void(mlir::LLVM::LLVMFuncOp)> &checkFn, const Reject &reject, const bool &failed);

// Functions that the headers in include/ declare and the compiler implements.
bool isBuiltin(llvm::StringRef name);
