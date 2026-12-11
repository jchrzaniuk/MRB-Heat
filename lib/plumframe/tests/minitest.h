// Najprostszy runner testów: TEST(nazwa) { CHECK(...); } + RUN_ALL() w main().
#ifndef PLUMFRAME_MINITEST_H
#define PLUMFRAME_MINITEST_H

#include <cstdio>
#include <string>
#include <vector>

namespace minitest {
struct Case { const char* name; void (*fn)(); };
inline std::vector<Case>& cases() { static std::vector<Case> c; return c; }
inline int& failures() { static int f = 0; return f; }
struct Reg { Reg(const char* n, void (*f)()) { cases().push_back({n, f}); } };
inline int run_all() {
  for (const Case& c : cases()) {
    int before = failures();
    c.fn();
    std::printf("[%s] %s\n", failures() == before ? " ok " : "FAIL", c.name);
  }
  std::printf("%zu testów, %d niepowodzeń\n", cases().size(), failures());
  return failures() == 0 ? 0 : 1;
}
}  // namespace minitest

#define TEST(name) \
  static void name(); \
  static minitest::Reg reg_##name(#name, name); \
  static void name()

#define CHECK(cond) \
  do { if (!(cond)) { ++minitest::failures(); std::printf("  %s:%d: CHECK(%s)\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_EQ(a, b) \
  do { auto va_ = (a); auto vb_ = (b); if (!(va_ == vb_)) { ++minitest::failures(); \
    std::printf("  %s:%d: CHECK_EQ(%s, %s): %lld != %lld\n", __FILE__, __LINE__, #a, #b, \
                static_cast<long long>(va_), static_cast<long long>(vb_)); } } while (0)

#endif
