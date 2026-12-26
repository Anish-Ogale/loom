// Loom positive conformance test: aggregates: nested structs, copy, field mutation
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §3.1 (aggregates); 00_LANGUAGE_SPEC.md §4.2.3 (compiler-generated aggregate copies duplicate each field)
struct Inner {
  int x;
  double y;
};

struct Outer {
  Inner in;
  bool flag;
  char c;
};

int aggregates() {
  Outer o{Inner{1, 2.5}, true, 'a'};
  Outer p = o;  // compiler-generated aggregate copy: field-wise duplication

  p.in.x = 10;  // mutation through an owned local (spec §5.2)

  return o.in.x + p.in.x + static_cast<int>(o.in.y) + (o.flag ? 1 : 0) + p.c;
}
