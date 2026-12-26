// Loom positive conformance test: structured control flow: branches, all loops, break/continue, switch, recursion
// Ticket T-204 (Lane D, test_author). Derived solely from
// docs/00_LANGUAGE_SPEC.md and docs/03_TESTING_AND_BENCHMARKS.md; blind to src/ drafts.
// Mode: ACCEPT - this translation unit MUST compile under Loom with zero Loom
// diagnostics, reach LLVM IR generation, and parse as clean C++20 under clangd
// (docs/03_TESTING_AND_BENCHMARKS.md §3.4). See manifest.json and README.md.
// Spec: 00_LANGUAGE_SPEC.md §6.4 (structured if/switch/for/while/do/return/break/continue); 00_LANGUAGE_SPEC.md §6.7 (recursion allowed); 00_LANGUAGE_SPEC.md §6.1 (multiple returns)
int factorial(int n) {
  if (n <= 1) {
    return 1;
  }
  return n * factorial(n - 1);  // recursion is allowed (spec §6.7)
}

int control_demo(int x) {
  int total = 0;

  // if / else if / else with multiple returns
  if (x < 0) {
    return -1;
  } else if (x == 0) {
    return 0;
  }

  // for loop with break and continue
  for (int i = 0; i < 10; ++i) {
    if (i == 3) {
      continue;
    }
    if (i == 8) {
      break;
    }
    total += i;
  }

  // while loop
  int w = x;
  while (w > 0) {
    total += w;
    w = w - 1;
  }

  // do-while loop
  int d = 0;
  do {
    d = d + 1;
  } while (d < 3);

  // switch
  switch (x) {
    case 1:
      total += 100;
      break;
    case 2:
      total += 200;
      break;
    default:
      total += 1;
      break;
  }

  // conditional operator and short-circuit operators
  int c = (x > 5) ? factorial(3) : 0;
  bool b = (x > 0) && (c > 0);
  bool o = (x < 0) || (c > 0);

  return total + d + c + (b ? 1 : 0) + (o ? 1 : 0);
}
