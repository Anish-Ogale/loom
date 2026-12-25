#pragma once
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/BuiltinOps.h"
#include <functional>

using Reject = std::function<void(mlir::Operation *, const llvm::Twine &)>;

// Reports every use of memory in `f` that memoryToTrees() cannot convert.
void checkMemory(mlir::ModuleOp module, mlir::LLVM::LLVMFuncOp f, const Reject &reject);

// Turns each local array into a value of type !inet.tree. Every read and write
// takes the current tree and returns the next one, and blocks with several
// predecessors receive the tree as an argument (its phi):
//   inet.new                  -> tree
//   inet.read  tree, i        -> value, tree
//   inet.write tree, i, value -> tree
// Pointers become i64 element indices. checkMemory() must have accepted `f`.
void memoryToTrees(mlir::ModuleOp module, mlir::LLVM::LLVMFuncOp f);
