#include "postprover/translation.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <utility>

namespace postprover {
namespace {

std::string ConvertTo_Trimmed(const std::string& text) {
  std::size_t begin = 0;
  while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
  std::size_t end = text.size();
  while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
  return text.substr(begin, end - begin);
}

bool Is_Comment(const std::string& line) {
  return !line.empty() && (line.front() == ';' || line.front() == '#');
}

std::string Unescape_IniValue(const std::string& value) {
  std::string out;
  out.reserve(value.size());
  for (std::size_t index = 0; index < value.size(); ++index) {
    if (value[index] != '\\' || index + 1 >= value.size()) {
      out.push_back(value[index]);
      continue;
    }
    const char next = value[++index];
    switch (next) {
      case 'n': out.push_back('\n'); break;
      case 'r': out.push_back('\r'); break;
      case 't': out.push_back('\t'); break;
      case '\\': out.push_back('\\'); break;
      default:
        out.push_back('\\');
        out.push_back(next);
        break;
    }
  }
  return out;
}

bool Read_File(const std::filesystem::path& path, std::string& text, std::string& error) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream.is_open()) {
    error = "cannot read locale file '" + path.u8string() + "'";
    return false;
  }
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  text = buffer.str();
  return true;
}

bool Load_Ini(const std::filesystem::path& path, std::map<std::string, std::string>& messages,
              std::string& error) {
  std::string text;
  if (!Read_File(path, text, error)) return false;

  std::string section;
  std::istringstream stream(text);
  std::string line;
  bool first = true;
  while (std::getline(stream, line)) {
    if (first) {
      first = false;
      if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
          static_cast<unsigned char>(line[1]) == 0xBB &&
          static_cast<unsigned char>(line[2]) == 0xBF) {
        line.erase(0, 3);
      }
    }
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const std::string trimmed = ConvertTo_Trimmed(line);
    if (trimmed.empty() || Is_Comment(trimmed)) continue;

    if (trimmed.front() == '[' && trimmed.back() == ']') {
      section = ConvertTo_Trimmed(trimmed.substr(1, trimmed.size() - 2));
      continue;
    }

    const std::size_t equals = trimmed.find('=');
    if (equals == std::string::npos) {
      error = "malformed locale entry in '" + path.u8string() + "': " + trimmed;
      return false;
    }
    const std::string key = ConvertTo_Trimmed(trimmed.substr(0, equals));
    if (key.empty()) {
      error = "empty message key in '" + path.u8string() + "'";
      return false;
    }
    const std::string value = Unescape_IniValue(ConvertTo_Trimmed(trimmed.substr(equals + 1)));
    messages[section.empty() ? key : section + "." + key] = value;
  }
  return true;
}

std::string Format_Message(const std::string& text, const std::vector<std::string>& args,
                           bool htmlEscape) {
  std::string out;
  out.reserve(text.size() + 16);
  std::size_t argument = 0;
  for (std::size_t index = 0; index < text.size(); ++index) {
    if (text[index] == '%' && index + 1 < text.size()) {
      const char code = text[index + 1];
      if (code == '%') {
        out.push_back('%');
        ++index;
        continue;
      }
      if (code == 's' || code == 'd' || code == 'u' || code == 'f') {
        if (argument < args.size()) {
          const std::string& value = args[argument++];
          if (htmlEscape) {
            for (char c : value) {
              switch (c) {
                case '&': out += "&amp;"; break;
                case '<': out += "&lt;"; break;
                case '>': out += "&gt;"; break;
                case '"': out += "&quot;"; break;
                case '\'': out += "&#39;"; break;
                default: out.push_back(c); break;
              }
            }
          } else {
            out += value;
          }
        }
        ++index;
        continue;
      }
    }
    out.push_back(text[index]);
  }
  return out;
}

}  // namespace

std::string Escape_MessageArgument(const std::string& value) {
  std::string out;
  out.reserve(value.size());
  for (char c : value) {
    switch (c) {
      case '\\': out += "\\\\"; break;
      case '~': out += "\\~"; break;
      case '}': out += "\\}"; break;
      default: out.push_back(c); break;
    }
  }
  return out;
}

std::string Unescape_MessageArgument(const std::string& value) {
  std::string out;
  out.reserve(value.size());
  for (std::size_t index = 0; index < value.size(); ++index) {
    if (value[index] == '\\' && index + 1 < value.size()) {
      out.push_back(value[++index]);
    } else {
      out.push_back(value[index]);
    }
  }
  return out;
}

std::string Message(const std::string& key) { return "{{" + key + "}}"; }

std::string Message(const std::string& key, const std::vector<std::string>& args) {
  std::string out = "{{" + key;
  for (const auto& argument : args) out += "~" + Escape_MessageArgument(argument);
  out += "}}";
  return out;
}

bool Parse_MessageToken(const std::string& text, std::size_t offset, MessageToken& out) {
  if (offset + 1 >= text.size() || text[offset] != '{' || text[offset + 1] != '{') return false;

  std::size_t close = std::string::npos;
  for (std::size_t index = offset + 2; index + 1 < text.size(); ++index) {
    if (text[index] == '\\') {
      ++index;
      continue;
    }
    if (text[index] == '}' && text[index + 1] == '}') {
      close = index;
      break;
    }
  }
  if (close == std::string::npos) return false;

  const std::string body = text.substr(offset + 2, close - offset - 2);
  out.key.clear();
  out.args.clear();
  out.begin = offset;
  out.end = close + 2;

  std::vector<std::string> fields;
  std::string field;
  for (std::size_t index = 0; index < body.size(); ++index) {
    const char c = body[index];
    if (c == '\\' && index + 1 < body.size()) {
      field.push_back(c);
      field.push_back(body[++index]);
      continue;
    }
    if (c == '~') {
      fields.push_back(field);
      field.clear();
      continue;
    }
    field.push_back(c);
  }
  fields.push_back(field);

  out.key = Unescape_MessageArgument(fields.front());
  for (std::size_t index = 1; index < fields.size(); ++index) {
    out.args.push_back(Unescape_MessageArgument(fields[index]));
  }
  return !out.key.empty();
}

std::string Resolve_MessageText(const std::string& text, const Translator& translator) {
  std::string out;
  out.reserve(text.size());
  std::size_t index = 0;
  while (index < text.size()) {
    MessageToken token;
    if (text[index] == '{' && Parse_MessageToken(text, index, token)) {
      out += translator.Tr(token.key, token.args);
      index = token.end;
      continue;
    }
    out.push_back(text[index]);
    ++index;
  }
  return out;
}

Translator::Translator(std::string language, std::map<std::string, std::string> messages,
                       std::map<std::string, std::string> fallback)
    : language_(std::move(language)),
      messages_(std::move(messages)),
      fallback_(std::move(fallback)) {}

bool Translator::Test_HasKey(const std::string& key) const {
  return messages_.find(key) != messages_.end() || fallback_.find(key) != fallback_.end();
}

std::string Translator::Tr(const std::string& key,
                           const std::vector<std::string>& args) const {
  auto found = messages_.find(key);
  if (found != messages_.end()) return Format_Message(found->second, args, false);
  auto fallback = fallback_.find(key);
  if (fallback != fallback_.end()) return Format_Message(fallback->second, args, false);
  return key;
}

std::string Translator::Tr_Html(const std::string& key,
                                const std::vector<std::string>& args) const {
  auto found = messages_.find(key);
  if (found != messages_.end()) return Format_Message(found->second, args, true);
  auto fallback = fallback_.find(key);
  if (fallback != fallback_.end()) return Format_Message(fallback->second, args, true);
  return key;
}

std::shared_ptr<TranslationSet> TranslationSet::Load(const std::filesystem::path& directory,
                                                     const std::vector<std::string>& languages,
                                                     std::string& error) {
  auto set = std::shared_ptr<TranslationSet>(new TranslationSet());
  set->defaultLanguage_ = languages.empty() ? "en-US" : languages.front();

  std::map<std::string, std::string> fallback;
  if (!Load_Ini(directory / "locale_en-US.ini", fallback, error)) return nullptr;

  std::vector<std::string> requested;
  for (const auto& language : languages) {
    if (language.empty()) continue;
    if (std::find(requested.begin(), requested.end(), language) == requested.end()) {
      requested.push_back(language);
    }
  }
  if (requested.empty()) requested.push_back("en-US");

  std::vector<std::string> load = requested;
  if (std::find(load.begin(), load.end(), "en-US") == load.end()) load.push_back("en-US");

  std::map<std::string, std::map<std::string, std::string>> messages;
  messages["en-US"] = fallback;
  for (const auto& language : load) {
    if (language == "en-US") continue;
    std::map<std::string, std::string> table;
    if (!Load_Ini(directory / ("locale_" + language + ".ini"), table, error)) return nullptr;
    messages[language] = std::move(table);
  }

  // Only the requested languages are user-visible; en-US is still registered
  // as a translator so the renderer and the embedded JavaScript can fall back
  // to it without adding an extra report language.
  set->languages_ = requested;
  for (const auto& language : load) {
    set->translators_.emplace(
        language, Translator(language, messages[language],
                             language == "en-US" ? std::map<std::string, std::string>() : fallback));
  }
  return set;
}

const Translator& TranslationSet::Get_Translator(const std::string& language) const {
  auto found = translators_.find(language);
  if (found != translators_.end()) return found->second;
  found = translators_.find(defaultLanguage_);
  if (found != translators_.end()) return found->second;
  static const Translator empty;
  return empty;
}

}  // namespace postprover
