// Loom frontend rejection test: user new/delete expressions
// Ticket T-303 (consolidated verification). Derived solely from
// docs/00_LANGUAGE_SPEC.md §3.2 (raw pointer types; allocation through
// approved construction only — user-visible new/delete are forbidden) and
// §6.6 (allocation lowers to net structure, not user-visible malloc).
// Mode: REJECT - this translation unit MUST NOT compile under Loom.
// Required diagnostics are marked inline (@expect) and recorded with exact
// 1-based line:column locations in manifest.json (normative).
int f() {
  int* p = new int(5);  // @expect LOOM-TYPE-001 primary 10:3; LOOM-TYPE-016 primary 10:12
  int v = *p;
  delete p;             // @expect LOOM-TYPE-017 primary 12:3
  return v;
}
