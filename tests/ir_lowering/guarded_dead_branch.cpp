// Loom positive conformance test: guarded evaluation: dead branches, trapping arms, short-circuiting
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §6.8 (guarded evaluation); 01_ARCHITECTURE.md §5.8 (evaluation-order and guarded-evaluation invariant); 03_TESTING_AND_BENCHMARKS.md §5.2 (dead-branch and short-circuit divergence class)
#include <variant>

// Guarded-evaluation positive tests (spec §6.8; architecture §5.8).
// Every function here MUST be accepted; the untaken arms must remain
// guarded through cleanup, lowering, and emission. Phase 3 runs these
// as differential tests against native C++20 with timeouts.

int diverge() {
  return diverge();  // nonterminating recursion is allowed (spec §2.6, §6.7)
}

int dead_recursion(bool c) {
  return c ? 1 : diverge();  // recursive arm untaken when c == true
}

int guarded_division(bool c) {
  int z = 0;
  return c ? 42 : 10 / z;  // division by zero in the untaken arm
}

int guarded_modulo(bool c) {
  int z = 0;
  return c ? 42 : 10 % z;
}

bool short_circuit_and(bool c) {
  int z = 0;
  return c && (10 / z > 1);  // right operand would trap if eagerly evaluated
}

bool short_circuit_or(bool c) {
  int z = 0;
  return c || (10 / z > 1);
}

int switch_guard(int x) {
  int z = 0;
  switch (x) {
    case 0:
      return 1;
    case 1:
      return 2;
    default:
      return 10 / z;  // trapping arm remains guarded by the switch
  }
}

struct GuardVisitor {
  int operator()(int v) { return v; }
  int operator()(double d) { return diverge(); }  // diverging arm, evaluated only if active
};

int visit_guard(std::variant<int, double>& v) {
  return std::visit(GuardVisitor{}, v);
}
