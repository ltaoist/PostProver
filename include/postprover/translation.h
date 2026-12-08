#pragma once

// Lightweight INI based translation support.
//
// Evaluators and the core runtime never need to know which language a report
// will use.  They write message tokens into report titles / content:
//
//   {{proof_chain.overview.declarations~12}}
//
// and the report renderer expands them for the requested language(s).  A token
// separator of `~` is used instead of `|` because report content is Markdown
// and `|` is the table column separator.
//
// Language files live in res/locale/locale_<language>.ini and use [sections]
// plus `key = value` entries.  `%s`, `%d`, `%u` and `%f` are replaced by the
// token arguments in order, `%%` becomes a literal percent sign.  Missing keys
// fall back to en-US and finally to the key itself.

#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace postprover {

class Translator;

struct MessageToken {
  std::string key;
  std::vector<std::string> args;
  std::size_t begin = 0;
  std::size_t end = 0;  // one past the closing "}}"
};

// Builds a message token.  Arguments are escaped so they can contain `~`, `}`
// and backslashes.
std::string Message(const std::string& key);
std::string Message(const std::string& key, const std::vector<std::string>& args);

bool Parse_MessageToken(const std::string& text, std::size_t offset, MessageToken& out);
std::string Escape_MessageArgument(const std::string& value);
std::string Unescape_MessageArgument(const std::string& value);

// Expands every token in `text` using `translator`.  Non-token text (including
// Markdown) is copied verbatim.  Used for JSON, Markdown and plain titles.
std::string Resolve_MessageText(const std::string& text, const Translator& translator);

class Translator {
 public:
  Translator() = default;
  Translator(std::string language, std::map<std::string, std::string> messages,
             std::map<std::string, std::string> fallback = {});

  const std::string& Get_Language() const { return language_; }
  const std::map<std::string, std::string>& Get_Messages() const { return messages_; }

  bool Test_HasKey(const std::string& key) const;
  std::string Tr(const std::string& key, const std::vector<std::string>& args = {}) const;
  // Same as Tr() but HTML-escapes every argument before substitution.
  std::string Tr_Html(const std::string& key, const std::vector<std::string>& args = {}) const;

 private:
  std::string language_;
  std::map<std::string, std::string> messages_;
  std::map<std::string, std::string> fallback_;
};

class TranslationSet {
 public:
  // Loads en-US as the fallback plus every requested language.  The first
  // language is the default.  Returns nullptr and fills `error` when a locale
  // file cannot be read or parsed.
  static std::shared_ptr<TranslationSet> Load(const std::filesystem::path& directory,
                                              const std::vector<std::string>& languages,
                                              std::string& error);

  const std::vector<std::string>& Get_Languages() const { return languages_; }
  const std::string& Get_DefaultLanguage() const { return defaultLanguage_; }
  const Translator& Get_Translator(const std::string& language) const;

 private:
  TranslationSet() = default;

  std::vector<std::string> languages_;
  std::string defaultLanguage_;
  std::map<std::string, Translator> translators_;
};

}  // namespace postprover
