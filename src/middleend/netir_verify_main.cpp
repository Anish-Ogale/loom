//===- netir_verify_main.cpp - Net IR verifier CLI -----------------------===//
//
// Loom Phase 2, ticket T-404 (Lane C, 2026-12-25).
// Usage: netir-verify <file.netir>
// Exit 0 = valid. Exit 1 = invalid (diagnostics on stderr).
// Exit 2 = usage error / file not found.
//
//===----------------------------------------------------------------------===//

#include "NetIRVerifier.h"

#include <fstream>
#include <iostream>
#include <sstream>

int main(int argc, char **argv) {
  if (argc != 2) {
    std::cerr << "usage: netir-verify <file.netir>\n";
    return 2;
  }
  std::ifstream In(argv[1]);
  if (!In) {
    std::cerr << "error: cannot open " << argv[1] << "\n";
    return 2;
  }
  std::ostringstream SS;
  SS << In.rdbuf();
  std::string Text = SS.str();

  loom::middleend::VerifierResult R =
      loom::middleend::verifyNetIRText(Text);
  if (R.Valid) {
    std::cout << "VALID\n";
    return 0;
  }
  for (const auto &D : R.Diags)
    std::cerr << D.str() << "\n";
  std::cerr << "INVALID\n";
  return 1;
}
