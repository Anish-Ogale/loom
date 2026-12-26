// Loom positive conformance test: exclusive references: (in, out) wire pairs and multiple returns
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §5.1 (exclusive T& parameter mapping); 00_LANGUAGE_SPEC.md §6.1 (multiple returns merged into explicit output wires); 01_ARCHITECTURE.md §5.3 (RefToWirePair)
void incr(int& x) {
  x = x + 1;
}

int multi_return(int& out, bool c) {
  if (c) {
    out = 1;
    return 10;
  }
  out = 2;
  return 20;
}

int references_demo() {
  int v = 5;
  incr(v);  // (in, out) wire pair; v resumes as the unique new owner

  int w = 0;
  int r = multi_return(w, true);  // output defined on every normal return path

  return v + w + r;
}
