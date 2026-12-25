int table[4];
int readsArray(int i) { return table[i]; }
int usesFloat(int x) { return (int)(x * 0.5); }
int viaPointer(int *p) { return *p; }
int divides(int a, int b) { return a / b; }

int outOfRange(int i) { int a[4] = {1, 2, 3, 4}; return a[i]; }
int writeOutOfRange(int i) { int a[4] = {1, 2, 3, 4}; a[i] = 1; return a[0]; }
int readsUnset(int i) { int a[4]; a[1] = 5; return a[i]; }
int staleInLoop(int n) { int s = 0; for (int i = 0; i < n; i++) { int a[2]; if (i == 0) a[n % 2] = 1; s += a[n % 2]; } return s; }
int floatArray(int i) { float a[4] = {}; a[i] = 1; return a[0] > 0; }
int runtimeSize(int n) { int a[n]; a[0] = 1; return a[0]; }
int twoArrays(int c) { int a[2] = {1, 2}, b[2] = {3, 4}; int *p = c ? a : b; return p[1]; }
int copies(int n) { struct S { int v[8]; } a = {}, b; a.v[n] = 1; b = a; a.v[n] = 2; return b.v[n]; }
int otherType(int n) { int a[2] = {n, n}; return *(short *)&a[n]; }
__attribute__((noinline)) static int first(int *a) { return a[0]; }
int passes(int n) { int a[2] = {n, n}; return first(a); }
