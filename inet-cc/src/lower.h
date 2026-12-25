#pragma once
#include "ir.h"
#include "mlir/IR/BuiltinOps.h"

// Pass 1: check the subset, then turn local arrays into tree values (memory.h).
// `entry` is a plain C++ function name such as "fib", or a mangled symbol.
void prepareModule(mlir::ModuleOp module, const std::string &entry);

// Pass 2: close the blocks. The module must have been prepared.
Program lowerModule(mlir::ModuleOp module, const std::string &entry);
