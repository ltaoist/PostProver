#pragma once

// Source locations, diagnostics and severity shared by the whole framework.

#include <cstdint>
#include <string>

namespace postprover {

struct SourcePosition {
  std::uint32_t offset = 0;
  std::uint32_t line = 1;
  std::uint32_t column = 1;
};

struct SourceSpan {
  SourcePosition begin;
  SourcePosition end;
};

enum class Severity { Note, Warning, Error };

inline const char* Get_SeverityName(Severity severity) {
  switch (severity) {
    case Severity::Note: return "note";
    case Severity::Warning: return "warning";
    case Severity::Error: return "error";
  }
  return "error";
}

struct Diagnostic {
  Severity severity = Severity::Error;
  std::string code;
  std::string message;
  std::string file;
  SourceSpan span;
};

}  // namespace postprover
