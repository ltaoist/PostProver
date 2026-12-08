#pragma once

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace testfw {

using TestFunction = void (*)();

struct TestCase {
  const char* name;
  TestFunction function;
};

inline std::vector<TestCase>& tests() {
  static std::vector<TestCase> registry;
  return registry;
}

inline int& failures() {
  static int count = 0;
  return count;
}

struct Registrar {
  Registrar(const char* name, TestFunction function) { tests().push_back(TestCase{name, function}); }
};

inline void fail(const char* expression, const char* file, int line, const std::string& detail = {}) {
  ++failures();
  std::cerr << file << ':' << line << ": check failed: " << expression;
  if (!detail.empty()) std::cerr << " (" << detail << ')';
  std::cerr << '\n';
}

template <typename A, typename B>
void checkEqual(const A& left, const B& right, const char* leftText, const char* rightText,
                const char* file, int line) {
  if (left == right) return;
  std::ostringstream detail;
  detail << leftText << " == " << rightText << " (left=" << left << ", right=" << right << ')';
  fail(leftText, file, line, detail.str());
}

}  // namespace testfw

#define TEST(name)                                                    \
  static void name();                                                  \
  static testfw::Registrar test_registrar_##name(#name, &name);       \
  static void name()

#define CHECK(condition)                                              \
  do {                                                                \
    if (!(condition)) testfw::fail(#condition, __FILE__, __LINE__);   \
  } while (false)

#define CHECK_EQ(left, right)                                         \
  testfw::checkEqual((left), (right), #left, #right, __FILE__, __LINE__)
