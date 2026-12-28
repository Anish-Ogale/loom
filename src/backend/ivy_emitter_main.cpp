//===- ivy_emitter_main.cpp - Loom Ivy emitter CLI -----------------------===//
//
// Loom Phase 3 (Stage B), 2026-12-27.
// Usage:
//   loom-ivy-emitter <file.netir> -o <out.iv> [--entry <mangled-name>]
//                    [--entry-args v1,v2,...]
// Exit 0 = emitted. Exit 1 = clean-reject (diagnostic on stderr).
// Exit 2 = usage error / file not found / parse failure.
//
// The emitted .iv must be parsed by the pinned upstream Ivy parser and
// executed by the pinned IVM (VineLang/vine @ cf0c325); textual output
// alone is never sufficient (architecture §7.2).
//
//===----------------------------------------------------------------------===//

#include "IvyEmitter.h"
#include "NetIR.h"

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

int main(int argc, char **argv) {
  std::string Input, Output, Entry, EntryArgsStr;
  for (int I = 1; I < argc; ++I) {
    std::string A = argv[I];
    if (A == "-o" && I + 1 < argc) {
      Output = argv[++I];
    } else if (A == "--entry" && I + 1 < argc) {
      Entry = argv[++I];
    } else if (A == "--entry-args" && I + 1 < argc) {
      EntryArgsStr = argv[++I];
    } else if (A == "--help") {
      std::cout << "usage: loom-ivy-emitter <file.netir> -o <out.iv> "
                   "[--entry <mangled>] [--entry-args v1,v2,...]\n";
      return 0;
    } else if (Input.empty()) {
      Input = A;
    } else {
      std::cerr << "usage: loom-ivy-emitter <file.netir> -o <out.iv> "
                   "[--entry <mangled>] [--entry-args v1,v2,...]\n";
      return 2;
    }
  }
  if (Input.empty() || Output.empty()) {
    std::cerr << "usage: loom-ivy-emitter <file.netir> -o <out.iv> "
                 "[--entry <mangled>] [--entry-args v1,v2,...]\n";
    return 2;
  }

  std::ifstream In(Input);
  if (!In) {
    std::cerr << "error: cannot open " << Input << "\n";
    return 2;
  }
  std::ostringstream SS;
  SS << In.rdbuf();
  const std::string Text = SS.str();

  loom::middleend::NetModule M;
  std::string ParseErr;
  if (!loom::middleend::NetModule::parse(Text, M, ParseErr)) {
    std::cerr << "error: net IR parse failed: " << ParseErr << "\n";
    return 2;
  }

  loom::backend::IvyEmitterOptions Opts;
  Opts.EntryFunction = Entry;
  if (!EntryArgsStr.empty()) {
    std::stringstream ArgsSS(EntryArgsStr);
    std::string Item;
    while (std::getline(ArgsSS, Item, ',')) {
      if (Item.empty()) {
        std::cerr << "error: empty entry arg\n";
        return 2;
      }
      char *End = nullptr;
      errno = 0;
      const unsigned long long V = std::strtoull(Item.c_str(), &End, 0);
      if (End == Item.c_str() || *End != '\0') {
        std::cerr << "error: invalid entry arg '" << Item << "'\n";
        return 2;
      }
      // Watchdog round-3 R3-1: strtoull clamps out-of-range values to
      // ULLONG_MAX with errno=ERANGE instead of failing; without this check
      // a >64-bit arg would be silently clamped (loud for n32/bool/f32 params
      // via LOOM-BE-065, but silent for f64 params, which accept any 64-bit
      // pattern by design). Reject instead.
      if (errno == ERANGE) {
        std::cerr << "error: entry arg '" << Item << "' out of 64-bit range\n";
        return 2;
      }
      Opts.EntryArgs.push_back(static_cast<std::uint64_t>(V));
    }
  }

  loom::backend::IvyEmitterResult R = loom::backend::emitIvyModule(M, Opts);
  if (!R.Success) {
    std::cerr << R.Error << "\n";
    std::cerr << "EMIT FAILED\n";
    return 1;
  }

  std::ofstream Out(Output);
  if (!Out) {
    std::cerr << "error: cannot write " << Output << "\n";
    return 2;
  }
  Out << R.Ivy;
  std::cout << "EMITTED " << Output << " (" << R.Ivy.size() << " bytes)\n";
  return 0;
}
