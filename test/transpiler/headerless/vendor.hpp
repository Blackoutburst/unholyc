// A C++ library header whose namespace shares a name with a UHC function
// (like `namespace __begin` in libc++-style ranges headers).
#pragma once
namespace tick { inline int one() { return 1; } }
