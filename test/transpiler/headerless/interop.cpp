// C++ side of the headerless test: includes the generated header of b_util.uhc.
#include "b_util.hh"

extern "C" int cppSquare(int x) { return x * x; }

int cppUsesUhc() { return Util::twice(5) + Util::thrice(1); }
