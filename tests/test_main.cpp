#include <iostream>

#include "test_framework.h"

int main() {
  int failedTests = 0;
  for (const auto& test : testfw::tests()) {
    const int before = testfw::failures();
    test.function();
    const int after = testfw::failures();
    if (after != before) {
      ++failedTests;
      std::cout << "[FAIL] " << test.name << '\n';
    } else {
      std::cout << "[ OK ] " << test.name << '\n';
    }
  }
  std::cout << (failedTests == 0 ? "All tests passed" : "Some tests failed") << " ("
            << testfw::tests().size() << " tests, " << testfw::failures() << " checks failed)\n";
  return failedTests == 0 ? 0 : 1;
}
