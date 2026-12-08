#include "core/report_writer.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

namespace postprover {
namespace {

std::string ConvertTo_Lowercase(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

bool Test_StartsWith(const std::string& text, const std::string& prefix) {
  return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

std::string ConvertTo_Trimmed(const std::string& text) {
  std::size_t begin = 0;
  while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
  std::size_t end = text.size();
  while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
  return text.substr(begin, end - begin);
}

std::vector<std::string> Split_Lines(const std::string& text) {
  std::vector<std::string> lines;
  std::size_t begin = 0;
  while (begin <= text.size()) {
    std::size_t end = text.find('\n', begin);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(begin, end - begin);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    lines.push_back(std::move(line));
    if (end == text.size()) break;
    begin = end + 1;
  }
  return lines;
}

std::string Escape_Html(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (char c : text) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      default: out.push_back(c);
    }
  }
  return out;
}

std::string Get_Label(const Translator* translator, const char* key, const char* fallback) {
  return Escape_Html(translator != nullptr ? translator->Tr(key) : std::string(fallback));
}

std::string Escape_Json(const std::string& text) {
  std::string out;
  out.reserve(text.size() + 8);
  for (unsigned char c : text) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      default:
        if (c < 0x20) {
          static const char* digits = "0123456789abcdef";
          out += "\\u00";
          out.push_back(digits[(c >> 4) & 0xF]);
          out.push_back(digits[c & 0xF]);
        } else {
          out.push_back(static_cast<char>(c));
        }
    }
  }
  return out;
}

std::string Escape_JsonScript(const std::string& text) {
  const std::string json = Escape_Json(text);
  std::string out;
  out.reserve(json.size() + 8);
  for (std::size_t index = 0; index < json.size(); ++index) {
    if (json[index] == '<' && index + 1 < json.size() && json[index + 1] == '/') {
      out += "<\\/";
      ++index;
      continue;
    }
    out.push_back(json[index]);
  }
  return out;
}

void Write_I18nScript(std::ostringstream& out, const TranslationSet* translations,
                      const std::string& defaultLanguage) {
  if (translations == nullptr) return;
  out << "<script>\nwindow.PostProverI18n = (function () {\n";
  out << "  var defaultLanguage = \"" << Escape_JsonScript(defaultLanguage) << "\";\n";
  std::vector<std::string> scriptLanguages = translations->Get_Languages();
  if (std::find(scriptLanguages.begin(), scriptLanguages.end(), "en-US") ==
      scriptLanguages.end()) {
    scriptLanguages.push_back("en-US");
  }
  out << "  var messages = {";
  for (const auto& language : scriptLanguages) {
    out << "\"" << Escape_JsonScript(language) << "\":{";
    const auto& table = translations->Get_Translator(language).Get_Messages();
    for (const auto& entry : table) {
      out << "\"" << Escape_JsonScript(entry.first) << "\":\"" << Escape_JsonScript(entry.second)
          << "\",";
    }
    out << "},";
  }
  out << "};\n"
         "  var current = defaultLanguage;\n"
         "  var changeHandlers = [];\n"
         "  function onChange(handler) { changeHandlers.push(handler); }\n"
         "  function escapeHtml(text) {\n"
         "    return String(text).replace(/&/g, '&amp;').replace(/</g, '&lt;')\n"
         "      .replace(/>/g, '&gt;').replace(/\"/g, '&quot;');\n"
         "  }\n"
         "  function renderInline(text) {\n"
         "    var value = escapeHtml(String(text));\n"
         "    value = value.replace(/`([^`]+)`/g, '<code>$1</code>');\n"
         "    value = value.replace(/\\*\\*([^*]+)\\*\\*/g, '<strong>$1</strong>');\n"
         "    value = value.replace(/\\*([^*]+)\\*/g, '<em>$1</em>');\n"
         "    value = value.replace(/\\[([^\\]]+)\\]\\(([^)]+)\\)/g, '<a href=\"$2\">$1</a>');\n"
         "    return value;\n"
         "  }\n"
         "  function tr(key, args) {\n"
         "    var table = messages[current] || {};\n"
         "    var text = table[key];\n"
         "    if (text === undefined) text = (messages['en-US'] || {})[key];\n"
         "    if (text === undefined) text = (messages[defaultLanguage] || {})[key];\n"
         "    if (text === undefined) return key;\n"
         "    args = args || [];\n"
         "    var index = 0;\n"
         "    return String(text).replace(/%%/g, '\\u0000').replace(/%[sdu]/g, function () {\n"
         "      return index < args.length ? String(args[index++]) : '';\n"
         "    }).replace(/\\u0000/g, '%');\n"
         "  }\n"
         "  function withLang(href, lang) {\n"
         "    if (!href || href.charAt(0) === '#' || /^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(href)) {\n"
         "      return href;\n"
         "    }\n"
         "    var hash = '';\n"
         "    var hashAt = href.indexOf('#');\n"
         "    if (hashAt >= 0) { hash = href.slice(hashAt); href = href.slice(0, hashAt); }\n"
         "    var search = '';\n"
         "    var queryAt = href.indexOf('?');\n"
         "    if (queryAt >= 0) { search = href.slice(queryAt + 1); href = href.slice(0, queryAt); }\n"
         "    var parts = search ? search.split('&').filter(function (part) {\n"
         "      return part && part.indexOf('lang=') !== 0;\n"
         "    }) : [];\n"
         "    parts.push('lang=' + encodeURIComponent(lang));\n"
         "    return href + '?' + parts.join('&') + hash;\n"
         "  }\n"
         "  function updateLinks() {\n"
         "    document.querySelectorAll('a[href]').forEach(function (link) {\n"
         "      var href = link.getAttribute('href');\n"
         "      if (!href || href.charAt(0) === '#' ||\n"
         "          /^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(href)) return;\n"
         "      link.setAttribute('href', withLang(href, current));\n"
         "    });\n"
         "  }\n"
         "  function updateTitle() {\n"
         "    var body = document.body;\n"
         "    if (!body) return;\n"
         "    var task = body.getAttribute('data-pp-task') || '';\n"
         "    var key = body.getAttribute('data-pp-node-title-key') || '';\n"
         "    var plain = body.getAttribute('data-pp-node-title') || '';\n"
         "    var node = key ? tr(key) : plain;\n"
         "    document.title = (!node || node === task) ? task : tr('html.page_title', [node, task]);\n"
         "  }\n"
         "  function apply(lang) {\n"
         "    if (!messages[lang]) lang = defaultLanguage;\n"
         "    current = lang;\n"
         "    document.documentElement.lang = lang;\n"
         "    document.querySelectorAll('[data-i18n]').forEach(function (element) {\n"
         "      var key = element.getAttribute('data-i18n');\n"
         "      var args = [];\n"
         "      try { args = JSON.parse(element.getAttribute('data-args') || '[]'); } catch (e) {}\n"
         "      element.innerHTML = renderInline(tr(key, args));\n"
         "    });\n"
         "    document.querySelectorAll('[data-i18n-title]').forEach(function (element) {\n"
         "      var key = element.getAttribute('data-i18n-title');\n"
         "      var args = [];\n"
         "      try { args = JSON.parse(element.getAttribute('data-args-title') || '[]'); }\n"
         "      catch (e) {}\n"
         "      element.title = tr(key, args);\n"
         "    });\n"
         "    var selector = document.getElementById('pp-lang');\n"
         "    if (selector) {\n"
         "      for (var i = 0; i < selector.options.length; ++i) {\n"
         "        var code = selector.options[i].value;\n"
         "        selector.options[i].textContent = tr('language.' + code);\n"
         "      }\n"
         "      selector.value = lang;\n"
         "    }\n"
         "    updateLinks();\n"
         "    updateTitle();\n"
         "    for (var handler = 0; handler < changeHandlers.length; ++handler) {\n"
         "      try { changeHandlers[handler](current); } catch (e) {}\n"
         "    }\n"
         "  }\n"
         "  function fromLocation() {\n"
         "    var match = /[?&]lang=([^&]+)/.exec(location.search);\n"
         "    if (match) { try { return decodeURIComponent(match[1]); } catch (e) {} }\n"
         "    return defaultLanguage;\n"
         "  }\n"
         "  return { messages: messages, defaultLanguage: defaultLanguage, tr: tr,\n"
         "    renderInline: renderInline, apply: apply, onChange: onChange,\n"
         "    fromLocation: fromLocation };\n"
         "})();\n</script>\n";
}

// Nodes whose name starts with '_' are data nodes: they carry payloads for the
// HTML export but produce no page and are not listed in the table of contents.
bool Is_Hidden_Node(const std::string& name) {
  return !name.empty() && name.front() == '_';
}

// Drops ```code-file blocks from report text.  They are transport-only fences
// consumed by the HTML exporter.
std::string Strip_Code_Files(const std::string& content) {
  std::istringstream input(content);
  std::ostringstream out;
  std::string line;
  bool inside = false;
  while (std::getline(input, line)) {
    const std::string trimmed = ConvertTo_Trimmed(line);
    if (!inside && Test_StartsWith(trimmed, "```")) {
      if (ConvertTo_Trimmed(trimmed.substr(3)) == "code-file") {
        inside = true;
        continue;
      }
    }
    if (inside) {
      if (trimmed == "```") inside = false;
      continue;
    }
    out << line << '\n';
  }
  return out.str();
}

bool Decode_Base64(const std::string& text, std::string& out) {
  auto value = [](unsigned char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  out.clear();
  int buffer = 0;
  int bits = 0;
  for (unsigned char c : text) {
    if (c == '=' || c == '\r' || c == '\n') continue;
    const int digit = value(c);
    if (digit < 0) return false;
    buffer = (buffer << 6) | digit;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<char>((buffer >> bits) & 0xFF));
    }
  }
  return true;
}

struct CodeAsset {
  std::string file;
  long line = 0;
  std::string text;
};

void Collect_Code_Assets_From(const std::string& content,
                              std::map<std::string, CodeAsset>& assets) {
  std::istringstream input(content);
  std::string line;
  bool inside = false;
  std::string id;
  std::string file;
  std::string encoded;
  long lineNumber = 0;
  while (std::getline(input, line)) {
    const std::string trimmed = ConvertTo_Trimmed(line);
    if (!inside) {
      if (Test_StartsWith(trimmed, "```") &&
          ConvertTo_Trimmed(trimmed.substr(3)) == "code-file") {
        inside = true;
        id.clear();
        file.clear();
        encoded.clear();
        lineNumber = 0;
      }
      continue;
    }
    if (trimmed == "```") {
      if (!id.empty() && !encoded.empty()) {
        CodeAsset asset;
        asset.file = file;
        asset.line = lineNumber;
        if (Decode_Base64(encoded, asset.text)) assets[id] = std::move(asset);
      }
      inside = false;
      continue;
    }
    const std::size_t space = trimmed.find(' ');
    if (space == std::string::npos) continue;
    const std::string key = trimmed.substr(0, space);
    const std::string value = trimmed.substr(space + 1);
    if (key == "id") id = value;
    else if (key == "file") file = value;
    else if (key == "line") lineNumber = std::atol(value.c_str());
    else if (key == "text") encoded = value;
  }
}

void Collect_Code_Assets(const ReportTree& tree, ReportNodeId node,
                         std::map<std::string, CodeAsset>& assets) {
  Collect_Code_Assets_From(tree.Get_Content(node), assets);
  for (ReportNodeId child : tree.Get_Children(node)) {
    Collect_Code_Assets(tree, child, assets);
  }
}

void Render_Inline_Into(std::string& out, const std::string& text, int depth,
                        const Translator* translator);

std::string Build_Args_Json(const std::vector<std::string>& args) {
  std::string out = "[";
  for (std::size_t index = 0; index < args.size(); ++index) {
    if (index != 0) out.push_back(',');
    out += "\"" + Escape_Json(args[index]) + "\"";
  }
  out += "]";
  return out;
}

void Render_Inlines_Join(std::string& out, const std::vector<std::string>& pieces, int depth,
                         const Translator* translator) {
  for (std::size_t i = 0; i < pieces.size(); ++i) {
    if (i != 0) out.push_back(' ');
    Render_Inline_Into(out, pieces[i], depth, translator);
  }
}

void Render_Inline_Into(std::string& out, const std::string& text, int depth,
                        const Translator* translator) {
  if (depth > 8) {
    out += Escape_Html(text);
    return;
  }
  const std::size_t size = text.size();
  std::size_t i = 0;
  while (i < size) {
    const char c = text[i];
    if (c == '{') {
      MessageToken token;
      if (Parse_MessageToken(text, i, token)) {
        out += "<span data-i18n=\"" + Escape_Html(token.key) + "\"";
        if (!token.args.empty()) {
          out += " data-args=\"" + Escape_Html(Build_Args_Json(token.args)) + "\"";
        }
        out += ">";
        const std::string translated =
            translator != nullptr ? translator->Tr(token.key, token.args) : token.key;
        Render_Inline_Into(out, translated, depth + 1, nullptr);
        out += "</span>";
        i = token.end;
        continue;
      }
    }
    if (c == '`') {
      const std::size_t close = text.find('`', i + 1);
      if (close != std::string::npos) {
        out += "<code>";
        out += Escape_Html(text.substr(i + 1, close - i - 1));
        out += "</code>";
        i = close + 1;
        continue;
      }
    } else if (c == '*' && i + 1 < size && text[i + 1] == '*') {
      const std::size_t close = text.find("**", i + 2);
      if (close != std::string::npos) {
        out += "<strong>";
        Render_Inline_Into(out, text.substr(i + 2, close - i - 2), depth + 1, translator);
        out += "</strong>";
        i = close + 2;
        continue;
      }
    } else if (c == '*') {
      const std::size_t close = text.find('*', i + 1);
      if (close != std::string::npos) {
        out += "<em>";
        Render_Inline_Into(out, text.substr(i + 1, close - i - 1), depth + 1, translator);
        out += "</em>";
        i = close + 1;
        continue;
      }
    } else if (c == '[') {
      const std::size_t middle = text.find("](", i + 1);
      if (middle != std::string::npos) {
        const std::size_t close = text.find(')', middle + 2);
        if (close != std::string::npos) {
          out += "<a href=\"";
          out += Escape_Html(text.substr(middle + 2, close - middle - 2));
          out += "\">";
          Render_Inline_Into(out, text.substr(i + 1, middle - i - 1), depth + 1, translator);
          out += "</a>";
          i = close + 1;
          continue;
        }
      }
    }
    const std::string single(1, c);
    out += Escape_Html(single);
    ++i;
  }
}

std::string Render_Inline(const std::string& text, const Translator* translator = nullptr) {
  std::string out;
  out.reserve(text.size());
  Render_Inline_Into(out, text, 0, translator);
  return out;
}

int Get_HeadingLevel(const std::string& line) {
  int level = 0;
  while (level < static_cast<int>(line.size()) && level < 6 && line[level] == '#') ++level;
  if (level == 0) return 0;
  if (level >= static_cast<int>(line.size()) || line[level] != ' ') return 0;
  return level;
}

bool Test_Bullet(const std::string& line) {
  return Test_StartsWith(line, "- ") || Test_StartsWith(line, "* ");
}

bool Test_Ordered(const std::string& line) {
  std::size_t digits = 0;
  while (digits < line.size() && std::isdigit(static_cast<unsigned char>(line[digits]))) ++digits;
  if (digits == 0 || digits + 1 >= line.size()) return false;
  return line[digits] == '.' && line[digits + 1] == ' ';
}

std::vector<std::string> Split_TableRow(const std::string& line) {
  std::string text = ConvertTo_Trimmed(line);
  if (!text.empty() && text.front() == '|') text.erase(text.begin());
  if (!text.empty() && text.back() == '|') text.pop_back();
  std::vector<std::string> cells;
  std::size_t begin = 0;
  while (begin <= text.size()) {
    const std::size_t end = text.find('|', begin);
    const std::string cell = end == std::string::npos ? text.substr(begin)
                                                      : text.substr(begin, end - begin);
    cells.push_back(ConvertTo_Trimmed(cell));
    if (end == std::string::npos) break;
    begin = end + 1;
  }
  return cells;
}

bool Test_TableSeparator(const std::string& line) {
  const std::string text = ConvertTo_Trimmed(line);
  if (text.empty() || text.front() != '|') return false;
  bool hasDash = false;
  for (char c : text) {
    if (c == '-') {
      hasDash = true;
    } else if (c != '|' && c != ':' && c != ' ') {
      return false;
    }
  }
  return hasDash;
}

bool Test_TableStart(const std::vector<std::string>& lines, std::size_t index) {
  return index + 1 < lines.size() && Test_StartsWith(ConvertTo_Trimmed(lines[index]), "|") &&
         Test_TableSeparator(lines[index + 1]);
}

bool Test_BlockStart(const std::vector<std::string>& lines, std::size_t index) {
  const std::string trimmed = ConvertTo_Trimmed(lines[index]);
  if (trimmed.empty()) return true;
  if (Test_StartsWith(trimmed, "```")) return true;
  if (Get_HeadingLevel(trimmed) != 0) return true;
  if (Test_Bullet(trimmed) || Test_Ordered(trimmed)) return true;
  return Test_TableStart(lines, index);
}

void Render_Markdown_Into(std::string& out, const std::string& markdown,
                          const Translator* translator) {
  const std::vector<std::string> lines = Split_Lines(markdown);
  std::size_t index = 0;
  while (index < lines.size()) {
    const std::string trimmed = ConvertTo_Trimmed(lines[index]);
    if (trimmed.empty()) {
      ++index;
      continue;
    }
    if (Test_StartsWith(trimmed, "```")) {
      std::string language = ConvertTo_Trimmed(trimmed.substr(3));
      ++index;
      std::string code;
      while (index < lines.size() && !Test_StartsWith(ConvertTo_Trimmed(lines[index]), "```")) {
        code += lines[index];
        code.push_back('\n');
        ++index;
      }
      if (index < lines.size()) ++index;
      if (language == "sigma" || language == "diameter") {
        std::string payload = code;
        std::string escaped;
        escaped.reserve(payload.size());
        for (std::size_t position = 0; position < payload.size(); ++position) {
          if (payload[position] == '<' && position + 1 < payload.size() &&
              payload[position + 1] == '/') {
            escaped += "<\\/";
            ++position;
          } else {
            escaped.push_back(payload[position]);
          }
        }
        out += language == "sigma" ? "<div class=\"sigma-graph\">"
                                   : "<div class=\"diameter-view\">";
        out += "<script type=\"application/json\">";
        out += escaped;
        out += "</script></div>";
        continue;
      }
      if (language == "code-file") continue;
      out += "<pre><code";
      if (!language.empty()) out += " class=\"language-" + Escape_Html(language) + "\"";
      out += ">";
      out += Escape_Html(code);
      out += "</code></pre>";
      continue;
    }
    const int heading = Get_HeadingLevel(trimmed);
    if (heading != 0) {
      const int level = std::min(heading + 3, 6);
      const std::string title = ConvertTo_Trimmed(trimmed.substr(static_cast<std::size_t>(heading)));
      out += "<h" + std::to_string(level) + ">";
      out += Render_Inline(title, translator);
      out += "</h" + std::to_string(level) + ">";
      ++index;
      continue;
    }
    if (Test_TableStart(lines, index)) {
      const std::vector<std::string> header = Split_TableRow(lines[index]);
      index += 2;
      out += "<table><thead><tr>";
      for (const auto& cell : header) {
        out += "<th>";
        out += Render_Inline(cell, translator);
        out += "</th>";
      }
      out += "</tr></thead><tbody>";
      while (index < lines.size() && Test_StartsWith(ConvertTo_Trimmed(lines[index]), "|")) {
        const std::vector<std::string> cells = Split_TableRow(lines[index]);
        out += "<tr>";
        for (const auto& cell : cells) {
          out += "<td>";
          out += Render_Inline(cell, translator);
          out += "</td>";
        }
        out += "</tr>";
        ++index;
      }
      out += "</tbody></table>";
      continue;
    }
    if (Test_Bullet(trimmed)) {
      out += "<ul>";
      while (index < lines.size() && Test_Bullet(ConvertTo_Trimmed(lines[index]))) {
        out += "<li>";
        out += Render_Inline(ConvertTo_Trimmed(ConvertTo_Trimmed(lines[index]).substr(2)),
                              translator);
        out += "</li>";
        ++index;
      }
      out += "</ul>";
      continue;
    }
    if (Test_Ordered(trimmed)) {
      out += "<ol>";
      while (index < lines.size() && Test_Ordered(ConvertTo_Trimmed(lines[index]))) {
        const std::string item = ConvertTo_Trimmed(lines[index]);
        std::size_t start = 0;
        while (start < item.size() && std::isdigit(static_cast<unsigned char>(item[start]))) ++start;
        out += "<li>";
        out += Render_Inline(ConvertTo_Trimmed(item.substr(start + 2)), translator);
        out += "</li>";
        ++index;
      }
      out += "</ol>";
      continue;
    }
    std::vector<std::string> paragraph;
    while (index < lines.size() && !Test_BlockStart(lines, index)) {
      paragraph.push_back(ConvertTo_Trimmed(lines[index]));
      ++index;
    }
    if (paragraph.empty()) {
      ++index;
      continue;
    }
    out += "<p>";
    Render_Inlines_Join(out, paragraph, 0, translator);
    out += "</p>";
  }
}

std::string Render_Markdown(const std::string& markdown, const Translator* translator = nullptr) {
  std::string out;
  out.reserve(markdown.size());
  Render_Markdown_Into(out, markdown, translator);
  return out;
}

std::string Get_Node_Title(const ReportTree& tree, ReportNodeId node) {
  std::string title = tree.Get_Title(node);
  if (title.empty()) title = tree.Get_Name(node);
  return title;
}

void Write_Json_Node(std::ostringstream& out, const ReportTree& tree, ReportNodeId node,
                     int indent, const Translator* translator) {
  const std::string pad(static_cast<std::size_t>(indent), ' ');
  const std::string inner(static_cast<std::size_t>(indent + 2), ' ');
  const std::string title = translator != nullptr
                                ? Resolve_MessageText(tree.Get_Title(node), *translator)
                                : tree.Get_Title(node);
  std::string content = Strip_Code_Files(tree.Get_Content(node));
  if (translator != nullptr) content = Resolve_MessageText(content, *translator);
  out << pad << "{\n";
  out << inner << "\"name\": \"" << Escape_Json(tree.Get_Name(node)) << "\",\n";
  out << inner << "\"title\": \"" << Escape_Json(title) << "\",\n";
  out << inner << "\"content\": \"" << Escape_Json(content) << "\",\n";
  const std::vector<ReportNodeId> children = tree.Get_Children(node);
  out << inner << "\"children\": [";
  if (children.empty()) {
    out << "]\n";
  } else {
    out << '\n';
    for (std::size_t i = 0; i < children.size(); ++i) {
      Write_Json_Node(out, tree, children[i], indent + 4, translator);
      out << (i + 1 == children.size() ? "\n" : ",\n");
    }
    out << inner << "]\n";
  }
  out << pad << "}";
}

void Write_Markdown_Node(std::ostringstream& out, const ReportTree& tree, ReportNodeId node,
                         int depth, const Translator* translator) {
  const int level = std::min(depth + 1, 6);
  const std::string title = translator != nullptr
                                ? Resolve_MessageText(Get_Node_Title(tree, node), *translator)
                                : Get_Node_Title(tree, node);
  out << std::string(static_cast<std::size_t>(level), '#') << ' ' << title << "\n\n";
  std::string content = Strip_Code_Files(tree.Get_Content(node));
  if (translator != nullptr) content = Resolve_MessageText(content, *translator);
  if (!content.empty()) {
    out << content;
    if (content.back() != '\n') out << '\n';
    out << '\n';
  }
  for (ReportNodeId child : tree.Get_Children(node)) {
    Write_Markdown_Node(out, tree, child, depth + 1, translator);
  }
}

void Write_Html_Node(std::ostringstream& out, const ReportTree& tree, ReportNodeId node,
                     int depth, const Translator* translator) {
  const int level = std::min(depth + 1, 6);
  out << "<section class=\"report-node depth-" << depth << "\">\n";
  out << "<h" << level << ">" << Render_Inline(Get_Node_Title(tree, node), translator) << "</h"
      << level << ">\n";
  const std::string content = tree.Get_Content(node);
  if (!content.empty()) {
    out << "<div class=\"markdown\">" << Render_Markdown(content, translator) << "</div>\n";
  }
  for (ReportNodeId child : tree.Get_Children(node)) {
    Write_Html_Node(out, tree, child, depth + 1, translator);
  }
  out << "</section>\n";
}

void Write_LanguageSwitch(std::ostringstream& out, const TranslationSet* translations,
                          const std::string& language, const Translator* translator) {
  if (translations == nullptr || translations->Get_Languages().size() <= 1) return;
  out << "<div class=\"lang-switch\">";
  out << "<svg viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\" "
         "stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\">"
         "<circle cx=\"12\" cy=\"12\" r=\"9\"></circle>"
         "<path d=\"M3 12h18M12 3a15 15 0 0 1 0 18M12 3a15 15 0 0 0 0 18\"></path>"
         "</svg>";
  out << "<label class=\"lang-label\" for=\"pp-lang\" data-i18n=\"html.language\">"
      << Get_Label(translator, "html.language", "Language") << "</label>";
  out << "<select id=\"pp-lang\" onchange=\"window.PostProverI18n.apply(this.value)\">";
  for (const auto& code : translations->Get_Languages()) {
    out << "<option value=\"" << Escape_Html(code) << "\"";
    if (code == language) out << " selected";
    out << ">"
        << Escape_Html(translations->Get_Translator(code).Tr("language." + code))
        << "</option>";
  }
  out << "</select></div>";
}

std::string Get_HtmlHeader(const std::string& title, const Translator* translator,
                           const TranslationSet* translations) {
  const std::string language = translator != nullptr ? translator->Get_Language() : "en-US";
  std::ostringstream out;
  out << "<!DOCTYPE html>\n<html lang=\"" << Escape_Html(language) << "\">\n<head>\n"
         "<meta charset=\"utf-8\">\n";
  out << "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n";
  out << "<title>PostProver — " << Escape_Html(title) << "</title>\n";
  Write_I18nScript(out, translations,
                   translations != nullptr ? translations->Get_DefaultLanguage() : language);
  out << "<style>\n"
         ":root{--bg:#f5f7fa;--panel:#ffffff;--line:#e5e7eb;--ink:#1f2937;--muted:#6b7280;"
         "--accent:#2563eb;}\n"
         "*{box-sizing:border-box;}\n"
         "body{margin:0;background:var(--bg);color:var(--ink);font-family:-apple-system,"
         "BlinkMacSystemFont,'Segoe UI',Roboto,'Helvetica Neue',Arial,'Noto Sans SC',sans-serif;"
         "font-size:15px;line-height:1.6;}\n"
         "main{max-width:1100px;margin:0 auto;padding:32px 20px 64px;}\n"
         "section.report-node{background:var(--panel);border:1px solid var(--line);"
         "border-radius:10px;padding:18px 20px;margin:18px 0;}\n"
         "section.depth-0{border:none;background:transparent;padding:0;margin:0;}\n"
         "section.depth-1{margin:0 0 18px;}\n"
         "h1{font-size:28px;margin:0 0 10px;letter-spacing:-0.01em;}\n"
         "h2{font-size:21px;margin:0 0 10px;}\n"
         "h3{font-size:18px;margin:14px 0 8px;}\n"
         "h4,h5,h6{font-size:15px;margin:12px 0 6px;color:var(--muted);"
         "text-transform:uppercase;letter-spacing:.04em;}\n"
         ".markdown p{margin:8px 0;}\n"
         ".markdown table{width:100%;border-collapse:collapse;margin:10px 0;font-size:14px;}\n"
         ".markdown th,.markdown td{padding:6px 9px;border-top:1px solid #eef2f7;"
         "text-align:left;vertical-align:top;word-break:break-word;}\n"
         ".markdown thead th{background:#f8fafc;border-top:none;font-weight:600;}\n"
         ".markdown code{background:#eef2ff;border-radius:4px;padding:1px 4px;font-size:13px;}\n"
         ".markdown pre{background:#0f172a;color:#e2e8f0;padding:12px 14px;border-radius:8px;"
         "overflow:auto;font-size:13px;}\n"
         ".markdown pre code{background:transparent;color:inherit;padding:0;}\n"
         ".markdown ul,.markdown ol{margin:8px 0;padding-left:22px;}\n"
         "footer{margin-top:30px;color:#9ca3af;font-size:12px;}\n"
         ".topbar{display:flex;align-items:center;justify-content:space-between;gap:12px;"
         "flex-wrap:wrap;margin:0 0 16px;}\n"
         ".lang-switch{display:inline-flex;align-items:center;gap:6px;font-size:12px;"
         "color:var(--muted);border:1px solid var(--line);border-radius:999px;"
         "background:var(--panel);padding:3px 8px 3px 10px;}\n"
         ".lang-switch svg{width:14px;height:14px;flex:0 0 auto;}\n"
         ".lang-switch select{font:inherit;border:0;background:transparent;color:var(--ink);"
         "padding:2px 4px;cursor:pointer;outline:none;}\n"
         ".lang-switch select:focus-visible{outline:2px solid var(--accent);outline-offset:2px;"
         "border-radius:6px;}\n"
         "@media(max-width:860px){.lang-label{display:none;}}\n"
         "</style>\n</head>\n<body data-pp-task=\"" +
      Escape_Html(title) + "\" data-pp-node-title=\"" + Escape_Html(title) + "\">\n<main>\n";
  if (translations != nullptr && translations->Get_Languages().size() > 1) {
    out << "<div class=\"topbar\"><span></span>";
    Write_LanguageSwitch(out, translations, language, translator);
    out << "</div>\n";
  }
  return out.str();
}

// ---------------------------------------------------------------------------
// Multi-page HTML (one page per report node)
// ---------------------------------------------------------------------------

std::string Get_HtmlStyle() {
  return
      ":root{--bg:#f5f7fa;--panel:#ffffff;--line:#e5e7eb;--ink:#1f2937;--muted:#6b7280;"
      "--accent:#2563eb;}\n"
      "*{box-sizing:border-box;}\n"
      "body{margin:0;background:var(--bg);color:var(--ink);font-family:-apple-system,"
      "BlinkMacSystemFont,'Segoe UI',Roboto,'Helvetica Neue',Arial,'Noto Sans SC',sans-serif;"
      "font-size:15px;line-height:1.6;}\n"
      ".layout{display:grid;grid-template-columns:290px minmax(0,1fr);min-height:100vh;}\n"
      "nav.toc{position:sticky;top:0;align-self:start;height:100vh;overflow:auto;"
      "background:var(--panel);border-right:1px solid var(--line);padding:20px 16px;"
      "font-size:14px;}\n"
      ".toc-title{font-weight:600;font-size:13px;text-transform:uppercase;letter-spacing:.06em;"
      "color:var(--muted);margin:0 0 10px;}\n"
      "nav.toc ul{list-style:none;margin:0;padding-left:14px;}\n"
      "nav.toc > ul{padding-left:0;}\n"
      "nav.toc li{margin:3px 0;}\n"
      "nav.toc a{color:var(--ink);text-decoration:none;}\n"
      "nav.toc a:hover{color:var(--accent);}\n"
      "nav.toc .current{font-weight:600;color:var(--accent);}\n"
      "main{padding:24px 24px 64px;max-width:none;}\n"
      ".nav{display:flex;gap:6px 16px;flex-wrap:wrap;font-size:13px;margin-bottom:20px;"
      "color:var(--muted);}\n"
      ".nav a{color:var(--accent);text-decoration:none;}\n"
      ".nav .disabled{color:#cbd5e1;}\n"
      ".topbar{display:flex;align-items:center;justify-content:space-between;gap:12px;"
      "flex-wrap:wrap;margin:0 0 14px;}\n"
      ".topbar .nav{flex:1 1 auto;margin:0;}\n"
      ".lang-switch{display:inline-flex;align-items:center;gap:6px;font-size:12px;"
      "color:var(--muted);border:1px solid var(--line);border-radius:999px;"
      "background:var(--panel);padding:3px 8px 3px 10px;}\n"
      ".lang-switch svg{width:14px;height:14px;flex:0 0 auto;}\n"
      ".lang-switch select{font:inherit;border:0;background:transparent;color:var(--ink);"
      "padding:2px 4px;cursor:pointer;outline:none;}\n"
      ".lang-switch select:focus-visible{outline:2px solid var(--accent);outline-offset:2px;"
      "border-radius:6px;}\n"
      ".breadcrumb{color:var(--muted);font-size:13px;margin-bottom:6px;}\n"
      ".breadcrumb a{color:var(--accent);text-decoration:none;}\n"
      "h1{font-size:28px;margin:0 0 14px;letter-spacing:-0.01em;}\n"
      "h2{font-size:21px;margin:22px 0 10px;}\n"
      "h3{font-size:18px;margin:18px 0 8px;}\n"
      "h4,h5,h6{font-size:15px;margin:14px 0 6px;color:var(--muted);"
      "text-transform:uppercase;letter-spacing:.04em;}\n"
      ".markdown p{margin:8px 0;}\n"
      ".markdown table{width:100%;border-collapse:collapse;margin:10px 0;font-size:14px;"
      "background:var(--panel);border:1px solid var(--line);border-radius:8px;overflow:hidden;}\n"
      ".markdown th,.markdown td{padding:6px 9px;border-top:1px solid #eef2f7;"
      "text-align:left;vertical-align:top;word-break:break-word;}\n"
      ".markdown thead th{background:#f8fafc;border-top:none;font-weight:600;}\n"
      ".markdown code{background:#eef2ff;border-radius:4px;padding:1px 4px;font-size:13px;}\n"
      ".markdown pre{background:#0f172a;color:#e2e8f0;padding:12px 14px;border-radius:8px;"
      "overflow:auto;font-size:13px;}\n"
      ".markdown pre code{background:transparent;color:inherit;padding:0;}\n"
      ".markdown ul,.markdown ol{margin:8px 0;padding-left:22px;}\n"
      ".markdown a{color:var(--accent);text-decoration:none;}\n"
      ".markdown a:hover{text-decoration:underline;}\n"
      ".sigma-view{display:flex;align-items:stretch;gap:0;margin:12px 0;}\n"
      ".sigma-stage{position:relative;flex:1 1 auto;min-width:0;display:flex;}\n"
      ".sigma-view.with-code .sigma-graph{border-top-right-radius:0;"
      "border-bottom-right-radius:0;border-right:0;}\n"
      ".sigma-graph{position:relative;height:86vh;min-height:560px;border:1px solid var(--line);"
      "border-radius:8px;background:#fff;margin:12px 0;}\n"
      ".sigma-view .sigma-graph{flex:1 1 auto;min-width:0;margin:0;}\n"
      ".sigma-tools{position:absolute;top:8px;right:8px;display:flex;gap:4px;z-index:10;}\n"
      ".sigma-tools button{width:28px;height:28px;padding:0;border:1px solid var(--line);"
      "border-radius:6px;background:#fff;color:var(--ink);font-size:15px;line-height:1;"
      "cursor:pointer;}\n"
      ".sigma-tools button:hover{background:#eef2ff;}\n"
      ".sigma-modes{position:absolute;top:8px;left:8px;display:flex;gap:4px;z-index:10;}\n"
      ".sigma-modes button{padding:3px 10px;border:1px solid var(--line);border-radius:6px;"
      "background:#fff;color:var(--ink);font-size:12px;line-height:1.5;cursor:pointer;}\n"
      ".sigma-modes button:hover{background:#eef2ff;}\n"
      ".sigma-modes button.active{background:#2563eb;border-color:#2563eb;color:#fff;}\n"
      ".sigma-code{display:none;flex:0 0 50%;max-width:none;height:86vh;min-height:560px;"
      "flex-direction:column;border:1px solid var(--line);border-radius:0 8px 8px 0;"
      "overflow:hidden;background:#0f172a;}\n"
      ".sigma-code-head{display:flex;flex:0 0 auto;align-items:center;gap:10px;padding:6px 10px;"
      "background:#1e293b;color:#e2e8f0;font-size:12px;}\n"
      ".sigma-code-head .file{color:#94a3b8;word-break:break-all;"
      "font-family:ui-monospace,SFMono-Regular,Consolas,monospace;}\n"
      ".sigma-code pre{flex:1 1 auto;min-height:0;margin:0;padding:10px 12px;overflow:auto;"
      "font-size:13px;line-height:1.5;color:#e2e8f0;}\n"
      ".sigma-code code{font-family:ui-monospace,SFMono-Regular,Consolas,monospace;}\n"
      ".tok-kw{color:#c792ea;}\n"
      ".tok-com{color:#64748b;font-style:italic;}\n"
      ".tok-str{color:#a5d6a7;}\n"
      ".tok-num{color:#f78c6c;}\n"
      ".tok-typ{color:#82aaff;}\n"
      ".sigma-info{position:absolute;left:8px;bottom:8px;max-width:52%;max-height:46%;"
      "overflow:auto;padding:8px 10px;border:1px solid var(--line);border-radius:8px;"
      "background:rgba(255,255,255,.95);box-shadow:0 2px 10px rgba(15,23,42,.08);"
      "font:12px/1.55 ui-monospace,SFMono-Regular,Consolas,monospace;display:none;z-index:10;}\n"
      ".sigma-info .t{font-weight:600;font-size:13px;margin-bottom:2px;word-break:break-all;}\n"
      ".sigma-info .k{color:var(--muted);font-size:11px;margin-top:6px;}\n"
      ".sigma-info .chip{display:inline-block;margin:2px 4px 0 0;padding:1px 6px;"
      "border-radius:10px;background:#eef2ff;color:#1d4ed8;cursor:pointer;"
      "word-break:break-all;}\n"
      ".sigma-info .chip:hover{background:#dbeafe;}\n"
      ".sigma-info .more{color:var(--muted);margin-left:2px;}\n"
      ".diameter-view{margin:12px 0;}\n"
      ".diameter-view .sigma-graph{height:560px;min-height:420px;}\n"
      ".diameter-view .sigma-code{height:560px;min-height:420px;}\n"
      ".diameter-head{display:flex;flex-wrap:wrap;align-items:center;gap:8px 12px;"
      "margin-bottom:8px;}\n"
      ".diameter-select{font:12px/1.5 ui-monospace,SFMono-Regular,Consolas,monospace;"
      "padding:3px 10px;border:1px solid var(--line);border-radius:6px;background:#fff;"
      "color:var(--ink);max-width:340px;cursor:pointer;}\n"
      ".diameter-stat{color:var(--muted);font:12px/1.55 ui-monospace,SFMono-Regular,Consolas,"
      "monospace;}\n"
      ".diameter-controls{display:flex;flex-wrap:wrap;align-items:center;gap:4px;"
      "margin-bottom:8px;}\n"
      ".diameter-controls button{padding:3px 10px;border:1px solid var(--line);border-radius:6px;"
      "background:#fff;color:var(--ink);font-size:12px;line-height:1.5;cursor:pointer;}\n"
      ".diameter-controls button:hover{background:#eef2ff;}\n"
      ".diameter-slider{flex:0 1 220px;min-width:120px;accent-color:var(--accent);}\n"
      ".diameter-step{white-space:nowrap;}\n"
      ".diameter-view .sigma-modes{display:none;}\n"
      ".children{margin-top:28px;border-top:1px solid var(--line);padding-top:16px;}\n"
      ".children h2{font-size:16px;margin:0 0 8px;color:var(--muted);"
      "text-transform:uppercase;letter-spacing:.05em;}\n"
      ".children ul{margin:0;padding-left:20px;}\n"
      "footer{margin-top:36px;color:#9ca3af;font-size:12px;}\n"
      "@media(max-width:820px){.layout{grid-template-columns:1fr;}"
      "nav.toc{position:static;height:auto;border-right:none;border-bottom:1px solid var(--line);}"
      "main{padding:20px;}}\n"
      "@media(max-width:860px){.sigma-view{flex-direction:column;}"
      ".sigma-view.with-code .sigma-graph{border-right:1px solid var(--line);border-radius:8px;}"
      ".sigma-code{flex:1 1 auto;height:52vh;max-width:none;border-radius:8px;}"
      ".lang-label{display:none;}.lang-switch{margin-left:auto;}}\n";
}

struct HtmlPage {
  ReportNodeId node = kInvalidReportNode;
  ReportNodeId parent = kInvalidReportNode;
  std::string file;
  std::size_t order = 0;
};

std::string ConvertTo_Slug(const std::string& name) {
  std::string out;
  out.reserve(name.size());
  for (unsigned char c : name) {
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
      out.push_back(static_cast<char>(c));
    } else if (c >= 'A' && c <= 'Z') {
      out.push_back(static_cast<char>(c - 'A' + 'a'));
    } else if (c == ' ' || c == '.' || c == '/' || c == '\\') {
      if (!out.empty() && out.back() != '-') out.push_back('-');
    }
  }
  while (!out.empty() && out.back() == '-') out.pop_back();
  return out.empty() ? std::string("node") : out;
}

void Collect_Pages(const ReportTree& tree, ReportNodeId node, ReportNodeId parent,
                   std::vector<HtmlPage>& pages, std::map<ReportNodeId, std::size_t>& index) {
  if (!Is_Hidden_Node(tree.Get_Name(node))) {
    HtmlPage page;
    page.node = node;
    page.parent = parent;
    page.order = pages.size();
    if (pages.empty()) {
      page.file = "index.html";
    } else {
      char prefix[32] = {};
      std::snprintf(prefix, sizeof(prefix), "%04zu-", page.order);
      page.file = std::string(prefix) + ConvertTo_Slug(tree.Get_Name(node)) + ".html";
    }
    index[node] = pages.size();
    pages.push_back(std::move(page));
  }
  for (ReportNodeId child : tree.Get_Children(node)) {
    Collect_Pages(tree, child, node, pages, index);
  }
}

void Write_Toc_List(std::ostringstream& out, const ReportTree& tree, ReportNodeId node,
                    ReportNodeId current, const std::vector<HtmlPage>& pages,
                    const std::map<ReportNodeId, std::size_t>& index,
                    const Translator* translator) {
  if (Is_Hidden_Node(tree.Get_Name(node))) {
    for (ReportNodeId child : tree.Get_Children(node)) {
      Write_Toc_List(out, tree, child, current, pages, index, translator);
    }
    return;
  }
  out << "<li>";
  const std::string title = Render_Inline(Get_Node_Title(tree, node), translator);
  if (node == current) {
    out << "<span class=\"current\">" << title << "</span>";
  } else {
    auto found = index.find(node);
    const std::string file = found != index.end() ? pages[found->second].file : "index.html";
    out << "<a href=\"" << Escape_Html(file) << "\">" << title << "</a>";
  }
  const std::vector<ReportNodeId> children = tree.Get_Children(node);
  if (!children.empty()) {
    out << "<ul>";
    for (ReportNodeId child : children) {
      Write_Toc_List(out, tree, child, current, pages, index, translator);
    }
    out << "</ul>";
  }
  out << "</li>";
}

void Write_Page_Navigation(std::ostringstream& out, const std::vector<HtmlPage>& pages,
                           std::size_t current, const Translator* translator) {
  out << "<div class=\"nav\">";
  out << "<a href=\"" << Escape_Html(pages[0].file) << "\" data-i18n=\"html.home\">"
      << Get_Label(translator, "html.home", "Home") << "</a>";
  if (current > 0) {
    out << "<a href=\"" << Escape_Html(pages[current - 1].file) << "\" data-i18n=\"html.prev\">"
        << Get_Label(translator, "html.prev", "Prev") << "</a>";
  } else {
    out << "<span class=\"disabled\" data-i18n=\"html.prev\">"
        << Get_Label(translator, "html.prev", "Prev") << "</span>";
  }
  const ReportNodeId parent = pages[current].parent;
  bool parentFound = false;
  if (parent != kInvalidReportNode) {
    for (const auto& page : pages) {
      if (page.node == parent) {
        out << "<a href=\"" << Escape_Html(page.file) << "\" data-i18n=\"html.up\">"
            << Get_Label(translator, "html.up", "Up") << "</a>";
        parentFound = true;
        break;
      }
    }
  }
  if (!parentFound) {
    out << "<span class=\"disabled\" data-i18n=\"html.up\">"
        << Get_Label(translator, "html.up", "Up") << "</span>";
  }
  if (current + 1 < pages.size()) {
    out << "<a href=\"" << Escape_Html(pages[current + 1].file) << "\" data-i18n=\"html.next\">"
        << Get_Label(translator, "html.next", "Next") << "</a>";
  } else {
    out << "<span class=\"disabled\" data-i18n=\"html.next\">"
        << Get_Label(translator, "html.next", "Next") << "</span>";
  }
  out << "</div>";
}

void Write_Breadcrumb(std::ostringstream& out, const ReportTree& tree,
                      const std::vector<HtmlPage>& pages,
                      const std::map<ReportNodeId, std::size_t>& index, std::size_t current,
                      const Translator* translator) {
  std::vector<std::size_t> chain;
  ReportNodeId node = pages[current].node;
  while (true) {
    auto found = index.find(node);
    if (found == index.end()) break;
    chain.push_back(found->second);
    if (found->second == 0) break;
    node = pages[found->second].parent;
    if (node == kInvalidReportNode) break;
  }
  out << "<div class=\"breadcrumb\">";
  for (std::size_t i = chain.size(); i-- > 0;) {
    const std::size_t position = chain[i];
    const std::string title = Render_Inline(Get_Node_Title(tree, pages[position].node), translator);
    if (position == current) {
      out << title;
    } else {
      out << "<a href=\"" << Escape_Html(pages[position].file) << "\">" << title << "</a> / ";
    }
  }
  out << "</div>";
}

std::string Render_Html_Page(const ReportTree& tree, const std::vector<HtmlPage>& pages,
                             const std::map<ReportNodeId, std::size_t>& index,
                             std::size_t current, bool hasSigma, const Translator* translator,
                             const TranslationSet* translations) {
  std::ostringstream out;
  const HtmlPage& page = pages[current];
  const std::string rawTitle = Get_Node_Title(tree, page.node);
  const std::string rawTaskTitle = Get_Node_Title(tree, tree.Get_Root());
  const std::string titleText = translator != nullptr
                                    ? Resolve_MessageText(rawTitle, *translator)
                                    : rawTitle;
  const std::string taskTitleText = translator != nullptr
                                        ? Resolve_MessageText(rawTaskTitle, *translator)
                                        : rawTaskTitle;
  const std::string pageTitle =
      current == 0 ? taskTitleText : titleText + " — " + taskTitleText;
  const std::string language = translator != nullptr ? translator->Get_Language() : "en-US";

  out << "<!DOCTYPE html>\n<html lang=\"" << Escape_Html(language) << "\">\n<head>\n"
         "<meta charset=\"utf-8\">\n";
  out << "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n";
  out << "<title>" << Escape_Html(pageTitle) << "</title>\n";
  out << "<link rel=\"stylesheet\" href=\"style.css\">\n";
  Write_I18nScript(out, translations, translations != nullptr
                                          ? translations->Get_DefaultLanguage()
                                          : language);
  if (hasSigma) {
    out << "<script src=\"graphology.umd.min.js\"></script>\n";
    out << "<script src=\"sigma.min.js\"></script>\n";
  }
  out << "<script>\n"
           "(function () {\n"
           "    var codeCache = {};\n"
           "    var codeWaiting = {};\n"
           "    function loadCode(id, callback) {\n"
           "      if (codeCache[id]) { callback(codeCache[id]); return; }\n"
           "      var ready = window.PostProverCode && window.PostProverCode[id];\n"
           "      if (ready) { codeCache[id] = ready; callback(ready); return; }\n"
           "      if (!codeWaiting[id]) {\n"
           "        codeWaiting[id] = [];\n"
           "        var script = document.createElement('script');\n"
           "        script.src = 'code/' + id + '.js';\n"
           "        script.onload = function () {\n"
           "          var entry = window.PostProverCode && window.PostProverCode[id];\n"
           "          if (entry) codeCache[id] = entry;\n"
           "          var list = codeWaiting[id] || [];\n"
           "          delete codeWaiting[id];\n"
           "          list.forEach(function (cb) { cb(entry || null); });\n"
           "        };\n"
           "        script.onerror = function () {\n"
           "          var list = codeWaiting[id] || [];\n"
           "          delete codeWaiting[id];\n"
           "          list.forEach(function (cb) { cb(null); });\n"
           "        };\n"
           "        document.head.appendChild(script);\n"
           "      }\n"
           "      codeWaiting[id].push(callback);\n"
           "    }\n"
           "    var KEYWORDS = { def: 1, theorem: 1, lemma: 1, axiom: 1, abbrev: 1,\n"
           "      instance: 1, structure: 1, class: 1, inductive: 1, opaque: 1, example: 1,\n"
           "      section: 1, namespace: 1, end: 1, open: 1, variable: 1, universe: 1,\n"
           "      noncomputable: 1, private: 1, protected: 1, partial: 1, unsafe: 1,\n"
           "      mutual: 1, where: 1, let: 1, in: 1, fun: 1, match: 1, with: 1, do: 1,\n"
           "      if: 1, then: 1, else: 1, by: 1, have: 1, show: 1, suffices: 1, from: 1,\n"
           "      calc: 1, simp: 1, rw: 1, induction: 1, cases: 1, exact: 1, apply: 1,\n"
           "      intro: 1, refine: 1, obtain: 1, rcases: 1, ext: 1, ring: 1, sorry: 1,\n"
           "      at: 1, using: 1, import: 1, deriving: 1, extends: 1, return: 1 };\n"
           "    function escapeHtml(text) {\n"
           "      return String(text).replace(/&/g, '&amp;').replace(/</g, '&lt;')\n"
           "        .replace(/>/g, '&gt;');\n"
           "    }\n"
           "    function T(key, args) {\n"
           "      return window.PostProverI18n ? window.PostProverI18n.tr(key, args) : key;\n"
           "    }\n"
           "    function highlightLean(source) {\n"
           "      var out = '', i = 0, n = source.length;\n"
           "      while (i < n) {\n"
           "        var c = source.charAt(i);\n"
           "        if (c === '/' && source.charAt(i + 1) === '-') {\n"
           "          var depth = 1, j = i + 2;\n"
           "          while (j < n && depth > 0) {\n"
           "            if (source.charAt(j) === '/' && source.charAt(j + 1) === '-') { ++depth; j += 2; }\n"
           "            else if (source.charAt(j) === '-' && source.charAt(j + 1) === '/') { --depth; j += 2; }\n"
           "            else ++j;\n"
           "          }\n"
           "          out += '<span class=\"tok-com\">' + escapeHtml(source.slice(i, j)) + '</span>';\n"
           "          i = j;\n"
           "          continue;\n"
           "        }\n"
           "        if (c === '-' && source.charAt(i + 1) === '-') {\n"
           "          var end = source.indexOf('\\n', i);\n"
           "          if (end < 0) end = n;\n"
           "          out += '<span class=\"tok-com\">' + escapeHtml(source.slice(i, end)) + '</span>';\n"
           "          i = end;\n"
           "          continue;\n"
           "        }\n"
           "        if (c === '\"') {\n"
           "          var j = i + 1;\n"
           "          while (j < n && source.charAt(j) !== '\"') {\n"
           "            if (source.charAt(j) === '\\\\') ++j;\n"
           "            ++j;\n"
           "          }\n"
           "          if (j < n) ++j;\n"
           "          out += '<span class=\"tok-str\">' + escapeHtml(source.slice(i, j)) + '</span>';\n"
           "          i = j;\n"
           "          continue;\n"
           "        }\n"
           "        if (c >= '0' && c <= '9') {\n"
           "          var j = i + 1;\n"
           "          while (j < n && /[0-9A-Za-z_.]/.test(source.charAt(j))) ++j;\n"
           "          out += '<span class=\"tok-num\">' + escapeHtml(source.slice(i, j)) + '</span>';\n"
           "          i = j;\n"
           "          continue;\n"
           "        }\n"
           "        if (/[A-Za-z_]/.test(c)) {\n"
           "          var j = i + 1;\n"
           "          while (j < n && /[A-Za-z0-9_'!?]/.test(source.charAt(j))) ++j;\n"
           "          var word = source.slice(i, j);\n"
           "          if (KEYWORDS[word]) out += '<span class=\"tok-kw\">' + word + '</span>';\n"
           "          else if (/^[A-Z]/.test(word)) {\n"
           "            out += '<span class=\"tok-typ\">' + word + '</span>';\n"
           "          } else out += escapeHtml(word);\n"
           "          i = j;\n"
           "          continue;\n"
           "        }\n"
           "        out += escapeHtml(c);\n"
           "        ++i;\n"
           "      }\n"
           "      return out;\n"
           "    }\n"
           "  function draw(container) {\n"
           "    var simple = container.classList.contains('sigma-simple');\n"
           "    var payload = container.querySelector('script[type=\"application/json\"]');\n"
           "    if (!payload) return;\n"
           "    var data = JSON.parse(payload.textContent);\n"
           "    var Graph = window.graphology && window.graphology.Graph;\n"
           "    var SigmaCtor = typeof window.Sigma === 'function' ? window.Sigma\n"
           "      : (window.Sigma && window.Sigma.Sigma);\n"
           "    if (!Graph || !SigmaCtor) return;\n"
           "    var nodes = data.nodes || [];\n"
           "    var edges = data.edges || [];\n"
           "    var byId = {};\n"
           "    var keys = [];\n"
           "    var layerNodes = {};\n"
           "    nodes.forEach(function (node, i) {\n"
           "      node._i = i;\n"
           "      node._layer = node.layer || 0;\n"
           "      node._y = 0;\n"
           "      byId[node.id] = node;\n"
           "      if (!layerNodes[node._layer]) {\n"
           "        layerNodes[node._layer] = [];\n"
           "        keys.push(node._layer);\n"
           "      }\n"
           "      layerNodes[node._layer].push(node);\n"
           "    });\n"
           "    keys.sort(function (a, b) { return a - b; });\n"
           "    // Sugiyama 排序阶段：跨层长边被拆成相邻层之间的小段，每个中间层插入\n"
           "    // 一个虚拟节点参与重心排序；虚拟节点不进入最终图，只影响层内顺序。\n"
           "    var ordPrev = {}, ordNext = {};\n"
           "    function linkAdjacent(a, b) {\n"
           "      (ordNext[a.id] = ordNext[a.id] || []).push(b);\n"
           "      (ordPrev[b.id] = ordPrev[b.id] || []).push(a);\n"
           "    }\n"
           "    var dummySeq = 0;\n"
           "    edges.forEach(function (edge) {\n"
           "      var from = byId[edge[0]], to = byId[edge[1]];\n"
           "      if (!from || !to || from._layer === to._layer) return;\n"
           "      var lo = from._layer < to._layer ? from : to;\n"
           "      var hi = lo === from ? to : from;\n"
           "      var prev = lo;\n"
           "      for (var layer = lo._layer + 1; layer < hi._layer; ++layer) {\n"
           "        if (!layerNodes[layer]) {\n"
           "          layerNodes[layer] = [];\n"
           "          keys.push(layer);\n"
           "        }\n"
           "        var dummy = { id: '__d' + (dummySeq++), _layer: layer, _i: 1e9 + dummySeq,\n"
           "          _y: 0, _pos: 0, _dummy: true };\n"
           "        layerNodes[layer].push(dummy);\n"
           "        linkAdjacent(prev, dummy);\n"
           "        prev = dummy;\n"
           "      }\n"
           "      linkAdjacent(prev, hi);\n"
           "    });\n"
           "    keys.sort(function (a, b) { return a - b; });\n"
           "    var maxCount = 1;\n"
           "    keys.forEach(function (key) {\n"
           "      var count = 0;\n"
           "      layerNodes[key].forEach(function (node) { if (!node._dummy) ++count; });\n"
           "      if (count > maxCount) maxCount = count;\n"
           "    });\n"
           "    var gapX = 200;\n"
           "    var layerSpan = Math.max(1, keys.length - 1);\n"
           "    var canvasAspect = (container.clientWidth || 720) /\n"
           "      Math.max(1, container.clientHeight || 520);\n"
           "    var gapY = Math.round((layerSpan * gapX) / (canvasAspect * maxCount));\n"
           "    if (gapY < 6) gapY = 6;\n"
           "    if (gapY > 60) gapY = 60;\n"
           "    function place(list) {\n"
           "      list.forEach(function (node, i) {\n"
           "        node._pos = i;\n"
           "        node._y = (i - (list.length - 1) / 2) * gapY;\n"
           "      });\n"
           "    }\n"
           "    keys.forEach(function (key) { place(layerNodes[key]); });\n"
           "    var deps = {}, users = {};\n"
           "    edges.forEach(function (edge) {\n"
           "      var from = byId[edge[0]];\n"
           "      var to = byId[edge[1]];\n"
           "      if (!from || !to) return;\n"
           "      (deps[to.id] = deps[to.id] || []).push(from);\n"
           "      (users[from.id] = users[from.id] || []).push(to);\n"
           "    });\n"
           "    function sortLayer(list, neighborMap) {\n"
           "      list.forEach(function (node) {\n"
           "        var values = [];\n"
           "        (neighborMap[node.id] || []).forEach(function (other) {\n"
           "          values.push(other._y);\n"
           "        });\n"
           "        if (!values.length) { node._b = node._y; return; }\n"
           "        values.sort(function (a, b) { return a - b; });\n"
           "        var mid = values.length >> 1;\n"
           "        node._b = values.length % 2 ? values[mid]\n"
           "          : (values[mid - 1] + values[mid]) / 2;\n"
           "      });\n"
           "      list.sort(function (a, b) { return (a._b - b._b) || (a._i - b._i); });\n"
           "      place(list);\n"
           "    }\n"
           "    for (var pass = 0; pass < 12; ++pass) {\n"
           "      for (var up = 1; up < keys.length; ++up) sortLayer(layerNodes[keys[up]], ordPrev);\n"
           "      for (var down = keys.length - 2; down >= 0; --down) sortLayer(layerNodes[keys[down]], ordNext);\n"
           "    }\n"
           "    function crossingDelta(a, b) {\n"
           "      var A = ordPrev[a.id] || [], B = ordPrev[b.id] || [];\n"
           "      var X = ordNext[a.id] || [], Y = ordNext[b.id] || [];\n"
           "      var c1 = 0, c2 = 0, i, j;\n"
           "      for (i = 0; i < A.length; ++i) for (j = 0; j < B.length; ++j) {\n"
           "        if (A[i]._pos > B[j]._pos) ++c1;\n"
           "      }\n"
           "      for (i = 0; i < X.length; ++i) for (j = 0; j < Y.length; ++j) {\n"
           "        if (X[i]._pos > Y[j]._pos) ++c2;\n"
           "      }\n"
           "      return (A.length * B.length - 2 * c1) + (X.length * Y.length - 2 * c2);\n"
           "    }\n"
           "    for (var sweep = 0; sweep < 8; ++sweep) {\n"
           "      var changed = false;\n"
           "      for (var k = 0; k < keys.length; ++k) {\n"
           "        var list = layerNodes[keys[k]];\n"
           "        for (var i = 0; i + 1 < list.length; ++i) {\n"
           "          var a = list[i], b = list[i + 1];\n"
           "          if (crossingDelta(a, b) < 0) {\n"
           "            list[i] = b; list[i + 1] = a;\n"
           "            b._pos = i; a._pos = i + 1;\n"
           "            var swapY = a._y; a._y = b._y; b._y = swapY;\n"
           "            changed = true;\n"
           "          }\n"
           "        }\n"
           "      }\n"
           "      if (!changed) break;\n"
           "    }\n"
           "    // 排序完成后只保留真实节点：按层内顺序均匀铺开，虚拟节点不占渲染空间。\n"
           "    keys.forEach(function (key) {\n"
           "      var realNodes = layerNodes[key].filter(function (node) { return !node._dummy; });\n"
           "      realNodes.forEach(function (node, i) {\n"
           "        node._pos = i;\n"
           "        node._y = (i - (realNodes.length - 1) / 2) * gapY;\n"
           "      });\n"
           "    });\n"
           "    var minX = Infinity, maxX = -Infinity, minY = Infinity, maxY = -Infinity;\n"
           "    nodes.forEach(function (node) {\n"
           "      node._x = node._layer * gapX;\n"
           "      if (node._x < minX) minX = node._x;\n"
           "      if (node._x > maxX) maxX = node._x;\n"
           "      if (node._y < minY) minY = node._y;\n"
           "      if (node._y > maxY) maxY = node._y;\n"
           "    });\n"
           "    function buildFullGraph() {\n"
           "      var result = new Graph();\n"
           "      if (simple) {\n"
           "        // 完整链：蛇形网格布局，保证所有节点和标签同时可见。\n"
           "        var chain = nodes.slice().sort(function (a, b) { return a._layer - b._layer; });\n"
           "        var count = chain.length;\n"
           "        var cols = Math.max(2, Math.min(5, Math.ceil(Math.sqrt(count * 1.1))));\n"
           "        var colGap = 170, rowGap = 92;\n"
           "        function shortLabel(name) {\n"
           "          var dot = name.lastIndexOf('.');\n"
           "          if (dot >= 0) name = name.slice(dot + 1);\n"
           "          return name.length > 14 ? name.slice(0, 13) + '…' : name;\n"
           "        }\n"
           "        chain.forEach(function (node, i) {\n"
           "          var row = Math.floor(i / cols);\n"
           "          var col = i % cols;\n"
           "          if (row % 2 === 1) col = cols - 1 - col;\n"
           "          result.addNode(node.id, {\n"
           "            label: shortLabel(node.label), x: col * colGap, y: -row * rowGap,\n"
           "            size: 8, color: '#0ea5e9'\n"
           "          });\n"
           "        });\n"
           "        edges.forEach(function (edge) {\n"
           "          var from = byId[edge[0]], to = byId[edge[1]];\n"
           "          if (!from || !to) return;\n"
           "          if (result.hasEdge(edge[0], edge[1])) return;\n"
           "          result.addEdge(edge[0], edge[1], { color: '#64748b', size: 1.4 });\n"
           "        });\n"
           "        return result;\n"
           "      }\n"
           "      // 普通状态所有节点统一蓝色、同样大小；选中时只把被选节点变橙放大。\n"
           "      nodes.forEach(function (node) {\n"
           "        result.addNode(node.id, {\n"
           "          label: node.label,\n"
           "          x: node._x,\n"
           "          y: node._y,\n"
           "          size: 1.5,\n"
           "          color: '#0ea5e9'\n"
           "        });\n"
           "      });\n"
           "      edges.forEach(function (edge) {\n"
           "        var from = byId[edge[0]], to = byId[edge[1]];\n"
           "        if (!from || !to) return;\n"
           "        if (result.hasEdge(edge[0], edge[1])) return;\n"
           "        result.addEdge(edge[0], edge[1], { color: '#94a3b8', size: 0.8 });\n"
           "      });\n"
           "      return result;\n"
           "    }\n"
           "    function buildTraceGraph(centerId) {\n"
           "      var result = new Graph();\n"
           "      var center = byId[centerId];\n"
           "      if (!center) return result;\n"
           "      var upstream = deps[centerId] || [];\n"
           "      var downstream = users[centerId] || [];\n"
           "      var rowGap = 56, colGap = 150, centerGap = 200;\n"
           "      function shortName(name) {\n"
           "        var dot = name.lastIndexOf('.');\n"
           "        return dot < 0 ? name : name.slice(dot + 1);\n"
           "      }\n"
           "      function rowsFor(count) {\n"
           "        if (count <= 1) return 1;\n"
           "        var aspect = (container.clientWidth || 720) /\n"
           "          Math.max(1, container.clientHeight || 520);\n"
           "        var bestRows = count, best = Infinity;\n"
           "        for (var rows = 1; rows <= count; ++rows) {\n"
           "          var cols = Math.ceil(count / rows);\n"
           "          var width = centerGap + (cols - 1) * colGap;\n"
           "          var height = rows * rowGap;\n"
           "          var score = Math.abs(Math.log((2 * width) / height / aspect));\n"
           "          if (score < best) { best = score; bestRows = rows; }\n"
           "        }\n"
           "        return bestRows;\n"
           "      }\n"
           "      function place(list, side, color) {\n"
           "        var rows = rowsFor(list.length);\n"
           "        list.forEach(function (node, i) {\n"
           "          if (node.id === centerId || result.hasNode(node.id)) return;\n"
           "          var column = Math.floor(i / rows);\n"
           "          var inColumn = Math.min(rows, list.length - column * rows);\n"
           "          result.addNode(node.id, {\n"
           "            label: shortName(node.label),\n"
           "            x: side * (centerGap + column * colGap),\n"
           "            y: (i % rows - (inColumn - 1) / 2) * rowGap,\n"
           "            size: 8,\n"
           "            color: color\n"
           "          });\n"
           "        });\n"
           "      }\n"
           "      result.addNode(centerId, {\n"
           "        label: shortName(center.label), x: 0, y: 0, size: 14,\n"
           "        forceLabel: true, color: '#f59e0b'\n"
           "      });\n"
           "      place(upstream, -1, '#2563eb');\n"
           "      place(downstream, 1, '#0ea5e9');\n"
           "      upstream.forEach(function (node) {\n"
           "        if (node.id !== centerId && !result.hasEdge(node.id, centerId)) {\n"
           "          result.addEdge(node.id, centerId, { color: '#64748b', size: 1.4 });\n"
           "        }\n"
           "      });\n"
           "      downstream.forEach(function (node) {\n"
           "        if (node.id !== centerId && !result.hasEdge(centerId, node.id)) {\n"
           "          result.addEdge(centerId, node.id, { color: '#64748b', size: 1.4 });\n"
           "        }\n"
           "      });\n"
           "      return result;\n"
           "    }\n"
           "    var mode = 'full';\n"
           "    var currentId = null;\n"
           "    var focus = null;\n"
           "    var currentGraph = buildFullGraph();\n"
           "    var renderer = null;\n"
           "    var camera = null;\n"
           "    var rendererMode = 'full';\n"
           "    // 选中时只有被选节点变橙、放大并显示标签；其余节点完全保持原样，\n"
           "    // 取消选中时无需“恢复”，因为从未改动过它们。\n"
           "    // 只换颜色，不改节点大小；未选中时与平时完全一致。\n"
           "    function nodeReducer(node, attrs) {\n"
           "      if (!focus || node !== focus.center) return attrs;\n"
           "      return Object.assign({}, attrs, { color: '#f59e0b', zIndex: 2, forceLabel: true,\n"
           "        size: simple ? 14 : attrs.size });\n"
           "    }\n"
           "    function edgeReducer(edge, attrs) {\n"
           "      if (!focus) return attrs;\n"
           "      var hot = false;\n"
           "      if (focus.edge) hot = edge === focus.edge;\n"
           "      else if (focus.center && currentGraph) {\n"
           "        hot = currentGraph.source(edge) === focus.center ||\n"
           "          currentGraph.target(edge) === focus.center;\n"
           "      }\n"
           "      if (!hot) return attrs;\n"
           "      return Object.assign({}, attrs, { color: '#f59e0b', size: 2.4, zIndex: 2 });\n"
           "    }\n"
           "    function fullSettings() {\n"
           "      return {\n"
           "        renderEdgeLabels: false,\n"
           "        defaultEdgeType: simple ? 'arrow' : 'line',\n"
           "        labelRenderedSizeThreshold: 0,\n"
           "        labelDensity: 1.2,\n"
           "        labelGridCellSize: 60,\n"
           "        labelSize: simple ? 11 : 13,\n"
           "        enableEdgeEvents: true,\n"
           "        minCameraRatio: 0.01,\n"
           "        maxCameraRatio: 50,\n"
           "        nodeReducer: nodeReducer,\n"
           "        edgeReducer: edgeReducer\n"
           "      };\n"
           "    }\n"
           "    function traceSettings() {\n"
           "      return {\n"
           "        renderEdgeLabels: false,\n"
           "        defaultEdgeType: 'arrow',\n"
           "        labelRenderedSizeThreshold: 0,\n"
           "        labelDensity: 1.2,\n"
           "        labelGridCellSize: 60,\n"
           "        labelSize: 13,\n"
           "        stagePadding: 60,\n"
           "        enableEdgeEvents: true,\n"
           "        minCameraRatio: 0.03,\n"
           "        maxCameraRatio: 20,\n"
           "        nodeReducer: nodeReducer,\n"
           "        edgeReducer: edgeReducer\n"
           "      };\n"
           "    }\n"
           "    function graphBox(graph) {\n"
           "      var minX = Infinity, maxX = -Infinity, minY = Infinity, maxY = -Infinity;\n"
           "      graph.forEachNode(function (id, attrs) {\n"
           "        if (attrs.x < minX) minX = attrs.x;\n"
           "        if (attrs.x > maxX) maxX = attrs.x;\n"
           "        if (attrs.y < minY) minY = attrs.y;\n"
           "        if (attrs.y > maxY) maxY = attrs.y;\n"
           "      });\n"
           "      if (!isFinite(minX)) return null;\n"
           "      var width = (maxX - minX) || 1;\n"
           "      var height = (maxY - minY) || 1;\n"
           "      var padLeft = Math.max(60, width * 0.10);\n"
           "      var padRight = Math.max(260, width * 0.55);\n"
           "      var padY = Math.max(50, height * 0.12);\n"
           "      return {\n"
           "        x: [minX - padLeft, maxX + padRight],\n"
           "        y: [minY - padY, maxY + padY]\n"
           "      };\n"
           "    }\n"
           "    function createRenderer(graph, settings, nextMode) {\n"
           "      if (renderer) renderer.kill();\n"
           "      currentGraph = graph;\n"
           "      rendererMode = nextMode;\n"
           "      renderer = new SigmaCtor(graph, container, settings);\n"
           "      camera = renderer.getCamera();\n"
           "      bindEvents();\n"
           "    }\n"
           "    function refreshSize() {\n"
           "      // 代码面板开合只改变画布尺寸，保持当前缩放与位置，不触发复位。\n"
           "      requestAnimationFrame(function () {\n"
           "        if (!renderer) return;\n"
           "        renderer.resize(true);\n"
           "        renderer.refresh();\n"
           "      });\n"
           "    }\n"
           "    function afterResize() {\n"
           "      requestAnimationFrame(function () {\n"
           "        if (!renderer) return;\n"
           "        renderer.resize(true);\n"
           "        camera.animatedReset({ duration: 300 });\n"
           "        renderer.refresh();\n"
           "      });\n"
           "    }\n"
           "    var stage = document.createElement('div');\n"
           "    stage.className = 'sigma-stage';\n"
           "    if (container.parentNode) {\n"
           "      container.parentNode.insertBefore(stage, container);\n"
           "      stage.appendChild(container);\n"
           "    }\n"
           "    var tools = document.createElement('div');\n"
           "    tools.className = 'sigma-tools';\n"
           "    stage.appendChild(tools);\n"
           "    function addButton(text, titleKey, onClick) {\n"
           "      var button = document.createElement('button');\n"
           "      button.type = 'button';\n"
           "      button.textContent = text;\n"
           "      button.title = T(titleKey);\n"
           "      button.setAttribute('data-i18n-title', titleKey);\n"
           "      button.addEventListener('click', function (event) {\n"
           "        event.stopPropagation();\n"
           "        event.preventDefault();\n"
           "        onClick();\n"
           "      });\n"
           "      tools.appendChild(button);\n"
           "    }\n"
           "    addButton('+', 'html.zoom_in', function () { camera.animatedZoom({ factor: 1.7 }); });\n"
           "    addButton('-', 'html.zoom_out', function () { camera.animatedUnzoom({ factor: 1.7 }); });\n"
           "    addButton('R', 'html.reset', function () {\n"
           "      if (mode === 'full') clearSelection();\n"
           "      camera.animatedReset({ duration: 300 });\n"
           "    });\n"
           "    var fullButton = null;\n"
           "    var traceButton = null;\n"
           "    if (!simple) {\n"
           "      var modes = document.createElement('div');\n"
           "      modes.className = 'sigma-modes';\n"
           "      stage.appendChild(modes);\n"
           "      var modeButton = function (textKey, value) {\n"
           "        var button = document.createElement('button');\n"
           "        button.type = 'button';\n"
           "        button.setAttribute('data-i18n', textKey);\n"
           "        button.textContent = T(textKey);\n"
           "        button.addEventListener('click', function (event) {\n"
           "          event.stopPropagation();\n"
           "          event.preventDefault();\n"
           "          setMode(value);\n"
           "        });\n"
           "        modes.appendChild(button);\n"
           "        return button;\n"
           "      };\n"
           "      fullButton = modeButton('html.full_graph', 'full');\n"
           "      traceButton = modeButton('html.trace', 'trace');\n"
           "    }\n"
           "    function updateModeButtons() {\n"
           "      if (!fullButton || !traceButton) return;\n"
           "      fullButton.className = mode === 'full' ? 'active' : '';\n"
           "      traceButton.className = mode === 'trace' ? 'active' : '';\n"
           "    }\n"
           "    updateModeButtons();\n"
           "    var codePanel = document.createElement('div');\n"
           "    codePanel.className = 'sigma-code';\n"
           "    var codeHead = document.createElement('div');\n"
           "    codeHead.className = 'sigma-code-head';\n"
           "    var codeFile = document.createElement('span');\n"
           "    codeFile.className = 'file';\n"
           "    codeHead.appendChild(codeFile);\n"
           "    var codePre = document.createElement('pre');\n"
           "    var codeBody = document.createElement('code');\n"
           "    codePre.appendChild(codeBody);\n"
           "    codePanel.appendChild(codeHead);\n"
           "    codePanel.appendChild(codePre);\n"
           "    var view = document.createElement('div');\n"
           "    view.className = 'sigma-view';\n"
           "    if (stage.parentNode) {\n"
           "      stage.parentNode.insertBefore(view, stage);\n"
           "      view.appendChild(stage);\n"
           "      view.appendChild(codePanel);\n"
           "    }\n"
           "    var lastCodeNode = null;\n"
           "    function showCode(node) {\n"
           "      if (!node || !node.code) { hideCode(); return; }\n"
           "      lastCodeNode = node;\n"
           "      codePanel.style.display = 'flex';\n"
           "      view.classList.add('with-code');\n"
           "      refreshSize();\n"
           "      codeFile.textContent = T('html.loading');\n"
           "      codeFile.setAttribute('data-i18n', 'html.loading');\n"
           "      codeBody.textContent = '';\n"
           "      loadCode(node.code, function (entry) {\n"
           "        if (!entry) {\n"
           "          codeFile.textContent = T('html.source_unavailable');\n"
           "          codeFile.setAttribute('data-i18n', 'html.source_unavailable');\n"
           "          return;\n"
           "        }\n"
           "        codeFile.removeAttribute('data-i18n');\n"
           "        codeFile.textContent = entry.file + ':' + entry.line;\n"
           "        codeFile.title = entry.file;\n"
           "        codeBody.innerHTML = highlightLean(entry.text || '');\n"
           "      });\n"
           "    }\n"
           "    function hideCode() {\n"
           "      if (codePanel.style.display !== 'flex') return;\n"
           "      codePanel.style.display = 'none';\n"
           "      view.classList.remove('with-code');\n"
           "      refreshSize();\n"
           "    }\n"
           "    container._ppHideCode = hideCode;\n"
           "    var lastPanel = null;\n"
           "    var panel = document.createElement('div');\n"
           "    panel.className = 'sigma-info';\n"
           "    stage.appendChild(panel);\n"
           "    function labelOf(id) { var node = byId[id]; return node ? node.label : String(id); }\n"
           "    function addList(parent, title, list) {\n"
           "      var head = document.createElement('div');\n"
           "      head.className = 'k';\n"
           "      head.textContent = T('html.list_count', [title, list.length]);\n"
           "      parent.appendChild(head);\n"
           "      var box = document.createElement('div');\n"
           "      var limit = Math.min(list.length, 80);\n"
           "      for (var i = 0; i < limit; ++i) {\n"
           "        (function (target) {\n"
           "          var chip = document.createElement('span');\n"
           "          chip.className = 'chip';\n"
           "          chip.textContent = labelOf(target.id);\n"
           "          chip.title = T('html.select', [labelOf(target.id)]);\n"
           "          chip.addEventListener('click', function (event) {\n"
           "            event.stopPropagation();\n"
           "            selectNode(target.id, true);\n"
           "          });\n"
           "          box.appendChild(chip);\n"
           "        })(list[i]);\n"
           "      }\n"
           "      if (list.length === 0) {\n"
           "        var empty = document.createElement('span');\n"
           "        empty.className = 'more';\n"
           "        empty.textContent = T('html.none');\n"
           "        box.appendChild(empty);\n"
           "      } else if (list.length > limit) {\n"
           "        var more = document.createElement('span');\n"
           "        more.className = 'more';\n"
           "        more.textContent = T('html.total', [list.length]);\n"
           "        box.appendChild(more);\n"
           "      }\n"
           "      parent.appendChild(box);\n"
           "    }\n"
           "    function showPanel(build) {\n"
           "      lastPanel = build;\n"
           "      panel.textContent = '';\n"
           "      build(panel);\n"
           "      panel.style.display = 'block';\n"
           "    }\n"
           "    function centerOn(node) {\n"
           "      var box = simple ? graphBox(currentGraph) : { x: [minX, maxX], y: [minY, maxY] };\n"
           "      var spanX = (box.x[1] - box.x[0]) || 1;\n"
           "      var spanY = (box.y[1] - box.y[0]) || 1;\n"
           "      var nx = (node._x - box.x[0]) / spanX;\n"
           "      var ny = (node._y - box.y[0]) / spanY;\n"
           "      var ratio = camera.getState().ratio;\n"
           "      if (simple) ratio = Math.max(ratio, 0.4);\n"
           "      camera.animate({\n"
           "        x: Math.min(0.999, Math.max(0.001, nx)),\n"
           "        y: Math.min(0.999, Math.max(0.001, ny)),\n"
           "        ratio: ratio\n"
           "      }, { duration: 250 });\n"
           "    }\n"
           "    function showNodePanel(node) {\n"
           "      showPanel(function (box) {\n"
           "        var title = document.createElement('div');\n"
           "        title.className = 't';\n"
           "        title.textContent = node.label;\n"
           "        box.appendChild(title);\n"
           "        var meta = document.createElement('div');\n"
           "        meta.className = 'k';\n"
           "        meta.textContent = T('html.declaration_layer', [node._layer]) + (node.cycle ? T('html.in_cycle') : '');\n"
           "        box.appendChild(meta);\n"
           "        addList(box, T('html.upstream'), deps[node.id] || []);\n"
           "        addList(box, T('html.downstream'), users[node.id] || []);\n"
           "      });\n"
           "    }\n"
           "    function presentNode(id, dim, focusCamera, showSource) {\n"
           "      var node = byId[id];\n"
           "      if (!node) return;\n"
           "      currentId = id;\n"
           "      focus = null;\n"
           "      if (dim) {\n"
           "        focus = { center: id, nodes: {}, edge: null };\n"
           "        (deps[id] || []).forEach(function (other) { focus.nodes[other.id] = 1; });\n"
           "        (users[id] || []).forEach(function (other) { focus.nodes[other.id] = 1; });\n"
           "      }\n"
           "      showNodePanel(node);\n"
           "      if (showSource !== false) showCode(node); else hideCode();\n"
           "      renderer.refresh();\n"
           "      if (focusCamera) {\n"
           "        requestAnimationFrame(function () {\n"
           "          requestAnimationFrame(function () { if (renderer) centerOn(node); });\n"
           "        });\n"
           "      }\n"
           "    }\n"
           "    function selectNode(id, focusCamera) {\n"
           "      if (mode === 'trace') { setCurrent(id); return; }\n"
           "      // 再次点击同一个节点视为取消选中，样式回到原样。\n"
           "      if (!focusCamera && focus && focus.center === id) { clearSelection(); return; }\n"
           "      presentNode(id, true, focusCamera);\n"
           "    }\n"
           "    function presentEdge(key, dim) {\n"
           "      if (!currentGraph || !currentGraph.hasEdge(key)) return;\n"
           "      var source = currentGraph.source(key);\n"
           "      var target = currentGraph.target(key);\n"
           "      focus = null;\n"
           "      if (dim) {\n"
           "        focus = { center: null, nodes: {}, edge: key };\n"
           "        focus.nodes[source] = 1;\n"
           "        focus.nodes[target] = 1;\n"
           "      }\n"
           "      showPanel(function (box) {\n"
           "        var title = document.createElement('div');\n"
           "        title.className = 't';\n"
           "        title.textContent = labelOf(source) + ' → ' + labelOf(target);\n"
           "        box.appendChild(title);\n"
           "        var meta = document.createElement('div');\n"
           "        meta.className = 'k';\n"
           "        meta.textContent = T('html.dependency_edge');\n"
           "        box.appendChild(meta);\n"
           "        addList(box, T('html.used'), [{ id: source }]);\n"
           "        addList(box, T('html.user'), [{ id: target }]);\n"
           "      });\n"
           "      hideCode();\n"
           "      renderer.refresh();\n"
           "    }\n"
           "    function setCurrent(id) {\n"
           "      var node = byId[id];\n"
           "      if (!node) return;\n"
           "      currentId = id;\n"
           "      mode = 'trace';\n"
           "      updateModeButtons();\n"
           "      var graph = buildTraceGraph(id);\n"
           "      if (rendererMode !== 'trace') {\n"
           "        createRenderer(graph, traceSettings(), 'trace');\n"
           "      } else {\n"
           "        currentGraph = graph;\n"
           "        renderer.setGraph(graph);\n"
           "      }\n"
           "      renderer.setCustomBBox(graphBox(currentGraph));\n"
           "      presentNode(id, false, false);\n"
           "      afterResize();\n"
           "    }\n"
           "    function pickRoot() {\n"
           "      var best = null;\n"
           "      nodes.forEach(function (node) {\n"
           "        if (!best || node._layer > best._layer) best = node;\n"
           "      });\n"
           "      return best ? best.id : null;\n"
           "    }\n"
           "    function setMode(next) {\n"
           "      if (mode === next) {\n"
           "        if (next === 'full') {\n"
           "          clearSelection();\n"
           "          camera.animatedReset({ duration: 300 });\n"
           "        }\n"
           "        return;\n"
           "      }\n"
           "      mode = next;\n"
           "      updateModeButtons();\n"
           "      if (mode === 'trace') {\n"
           "        setCurrent(currentId || pickRoot());\n"
           "        return;\n"
           "      }\n"
           "      createRenderer(buildFullGraph(), fullSettings(), 'full');\n"
           "      renderer.setCustomBBox(null);\n"
           "      if (currentId) {\n"
           "        presentNode(currentId, true, false);\n"
           "      } else {\n"
           "        focus = null;\n"
           "        panel.style.display = 'none';\n"
           "        hideCode();\n"
           "      }\n"
           "      renderer.refresh();\n"
           "      afterResize();\n"
           "    }\n"
           "    function clearSelection() {\n"
           "      focus = null;\n"
           "      currentId = null;\n"
           "      panel.style.display = 'none';\n"
           "      hideCode();\n"
           "      renderer.refresh();\n"
           "    }\n"
           "    function bindEvents() {\n"
           "      renderer.on('clickNode', function (event) {\n"
           "        if (mode === 'trace') {\n"
           "          if (event.node === currentId) presentNode(event.node, false, false);\n"
           "          else setCurrent(event.node);\n"
           "          return;\n"
           "        }\n"
           "        selectNode(event.node, false);\n"
           "      });\n"
           "      renderer.on('clickEdge', function (event) {\n"
           "        presentEdge(event.edge, mode === 'full');\n"
           "      });\n"
           "      renderer.on('clickStage', function () { clearSelection(); });\n"
           "    }\n"
           "    // 供报告正文中的分析表调用：点击声明名称后在全图里选中并居中该节点。\n"
           "    container._ppFocus = function (id, scroll, focusCamera) {\n"
           "      if (!byId[id]) return false;\n"
           "      if (mode === 'trace') {\n"
           "        setMode('full');\n"
           "        setTimeout(function () { selectNode(id, focusCamera !== false); }, 340);\n"
           "      } else {\n"
           "        selectNode(id, focusCamera !== false);\n"
           "      }\n"
           "      if (scroll !== false && container.scrollIntoView) {\n"
           "        container.scrollIntoView({ behavior: 'smooth', block: 'center' });\n"
           "      }\n"
           "      return true;\n"
           "    };\n"
           "    container._ppTrace = function (id) {\n"
           "      if (!byId[id]) return false;\n"
           "      if (mode !== 'trace') { mode = 'trace'; updateModeButtons(); }\n"
           "      setCurrent(id);\n"
           "      return true;\n"
           "    };\n"
           "    container._ppSelect = function (id) {\n"
           "      if (!byId[id]) return false;\n"
           "      presentNode(id, true, false, false);\n"
           "      return true;\n"
           "    };\n"
           "    container._ppResetView = function () {\n"
           "      if (renderer && camera) camera.animatedReset({ duration: 300 });\n"
           "    };\n"
           "    container._ppKill = function () {\n"
           "      if (renderer) { renderer.kill(); renderer = null; }\n"
           "    };\n"
           "    if (window.PostProverI18n) {\n"
           "      window.PostProverI18n.onChange(function () {\n"
           "        if (codePanel.style.display === 'flex' && lastCodeNode) showCode(lastCodeNode);\n"
           "        if (panel.style.display === 'block' && lastPanel) showPanel(lastPanel);\n"
           "      });\n"
           "    }\n"
           "    createRenderer(currentGraph, fullSettings(), 'full');\n"
           "    if (simple) {\n"
           "      var chainBox = graphBox(currentGraph);\n"
           "      chainBox.y[0] -= 150;\n"
           "      renderer.setCustomBBox(chainBox);\n"
           "      afterResize();\n"
           "    }\n"
           "  }\n"
           "  // 可复用的直径链路控件：任何报告节点写入 ```diameter + JSON 即可使用。\n"
           "  function drawDiameter(container) {\n"
           "    var payload = container.querySelector('script[type=\"application/json\"]');\n"
           "    if (!payload) return;\n"
           "    var data;\n"
           "    try { data = JSON.parse(payload.textContent); } catch (error) { return; }\n"
           "    var roots = (data && data.roots) || [];\n"
           "    if (!roots.length) return;\n"
           "    var head = document.createElement('div');\n"
           "    head.className = 'diameter-head';\n"
           "    var selector = null;\n"
           "    if (roots.length > 1) {\n"
           "      selector = document.createElement('select');\n"
           "      selector.className = 'diameter-select';\n"
           "      roots.forEach(function (root, index) {\n"
           "        var option = document.createElement('option');\n"
           "        option.value = String(index);\n"
           "        option.textContent = root.root;\n"
           "        selector.appendChild(option);\n"
           "      });\n"
           "      head.appendChild(selector);\n"
           "    }\n"
           "    var stat = document.createElement('span');\n"
           "    stat.className = 'diameter-stat';\n"
           "    head.appendChild(stat);\n"
           "    var controls = document.createElement('div');\n"
           "    controls.className = 'diameter-controls';\n"
           "    function addButton(textKey, titleKey) {\n"
           "      var button = document.createElement('button');\n"
           "      button.type = 'button';\n"
           "      button.setAttribute('data-i18n', textKey);\n"
           "      button.textContent = T(textKey);\n"
           "      button.setAttribute('data-i18n-title', titleKey);\n"
           "      button.title = T(titleKey);\n"
           "      controls.appendChild(button);\n"
           "      return button;\n"
           "    }\n"
           "    var prevButton = addButton('html.prev_step', 'html.prev_step_title');\n"
           "    var nextButton = addButton('html.next_step', 'html.next_step_title');\n"
           "    var playButton = addButton('html.play', 'html.play_title');\n"
           "    var resetButton = addButton('html.reset_chain', 'html.reset_chain_title');\n"
           "    var slider = document.createElement('input');\n"
           "    slider.type = 'range';\n"
           "    slider.min = '0';\n"
           "    slider.value = '0';\n"
           "    slider.className = 'diameter-slider';\n"
           "    controls.appendChild(slider);\n"
           "    var stepLabel = document.createElement('span');\n"
           "    stepLabel.className = 'diameter-stat diameter-step';\n"
           "    controls.appendChild(stepLabel);\n"
           "    var graphHost = document.createElement('div');\n"
           "    graphHost.className = 'diameter-graph-host';\n"
           "    container.appendChild(head);\n"
           "    container.appendChild(controls);\n"
           "    container.appendChild(graphHost);\n"
           "    var current = 0;\n"
           "    var timer = null;\n"
           "    var currentGraphDiv = null;\n"
           "    function active() { return roots[selector ? Number(selector.value) : 0]; }\n"
           "    function stopPlayback() {\n"
           "      if (timer) { clearInterval(timer); timer = null; }\n"
           "      playButton.textContent = T('html.play');\n"
           "    }\n"
           "    function focusGraph(node) {\n"
           "      if (currentGraphDiv && currentGraphDiv._ppSelect) {\n"
           "        currentGraphDiv._ppSelect(node.id);\n"
           "      }\n"
           "    }\n"
           "    function setStep(index, wantSource) {\n"
           "      var rootData = active();\n"
           "      if (!rootData || !rootData.chain.length) return;\n"
           "      current = Math.max(0, Math.min(rootData.chain.length - 1, index));\n"
           "      var node = rootData.chain[current];\n"
           "      slider.value = String(current);\n"
           "      stepLabel.textContent = T('html.step', [current + 1, rootData.chain.length,\n"
           "        rootData.chain.length - 1 - current]);\n"
           "      stat.textContent = T('html.diameter_stat', [rootData.diameter, rootData.chain.length]);\n"
           "      if (wantSource) focusGraph(node);\n"
           "    }\n"
           "    function buildGraph(rootData) {\n"
           "      if (currentGraphDiv && currentGraphDiv._ppKill) currentGraphDiv._ppKill();\n"
           "      graphHost.textContent = '';\n"
           "      var graphDiv = document.createElement('div');\n"
           "      graphDiv.className = 'sigma-graph sigma-simple';\n"
           "      var script = document.createElement('script');\n"
           "      script.type = 'application/json';\n"
           "      var nodes = rootData.chain.map(function (node, index) {\n"
           "        return { id: node.id, label: node.name, cycle: false, layer: index,\n"
           "          code: node.code || node.id };\n"
           "      });\n"
           "      var edges = [];\n"
           "      for (var i = 0; i + 1 < rootData.chain.length; ++i) {\n"
           "        edges.push([rootData.chain[i].id, rootData.chain[i + 1].id]);\n"
           "      }\n"
           "      script.textContent = JSON.stringify({ nodes: nodes, edges: edges });\n"
           "      graphDiv.appendChild(script);\n"
           "      graphHost.appendChild(graphDiv);\n"
           "      draw(graphDiv);\n"
           "      currentGraphDiv = graphDiv;\n"
           "    }\n"
           "    function render() {\n"
           "      var rootData = active();\n"
           "      slider.max = String(Math.max(0, rootData.chain.length - 1));\n"
           "      buildGraph(rootData);\n"
           "      setStep(0, true);\n"
           "    }\n"
           "    prevButton.addEventListener('click', function () { stopPlayback(); setStep(current - 1, true); });\n"
           "    nextButton.addEventListener('click', function () { stopPlayback(); setStep(current + 1, true); });\n"
           "    resetButton.addEventListener('click', function () {\n"
           "      stopPlayback();\n"
           "      setStep(0, true);\n"
           "    });\n"
           "    playButton.addEventListener('click', function () {\n"
           "      if (timer) { stopPlayback(); return; }\n"
           "      playButton.textContent = T('html.pause');\n"
           "      timer = setInterval(function () {\n"
           "        var rootData = active();\n"
           "        if (current >= rootData.chain.length - 1) { stopPlayback(); return; }\n"
           "        setStep(current + 1, true);\n"
           "      }, 1100);\n"
           "    });\n"
           "    slider.addEventListener('input', function () { stopPlayback(); setStep(Number(slider.value), true); });\n"
           "    if (selector) selector.addEventListener('change', function () { stopPlayback(); current = 0; render(); });\n"
           "    if (window.PostProverI18n) {\n"
           "      window.PostProverI18n.onChange(function () {\n"
           "        playButton.textContent = timer ? T('html.pause') : T('html.play');\n"
           "        setStep(current, false);\n"
           "      });\n"
           "    }\n"
           "    render();\n"
           "  }\n"
           "  function start() {\n"
           "    document.querySelectorAll('.sigma-graph').forEach(draw);\n"
           "    document.querySelectorAll('.diameter-view').forEach(drawDiameter);\n"
           "    // 分析表里的 [name](#n12) 链接触发对应图的节点定位。\n"
           "    document.addEventListener('click', function (event) {\n"
           "      var target = event.target;\n"
           "      var link = target && target.closest ? target.closest('a[href^=\"#n\"]') : null;\n"
           "      if (!link) return;\n"
           "      var graph = document.querySelector('.sigma-graph');\n"
           "      if (!graph || !graph._ppFocus) return;\n"
           "      event.preventDefault();\n"
           "      graph._ppFocus((link.getAttribute('href') || '').slice(1));\n"
           "    });\n"
           "  }\n"
           "  if (document.readyState === 'loading') {\n"
           "    document.addEventListener('DOMContentLoaded', start);\n"
           "  } else {\n"
           "    start();\n"
           "  }\n"
           "})();\n"
           "</script>\n";
  MessageToken titleToken;
  const bool titleIsKey =
      Parse_MessageToken(rawTitle, 0, titleToken) && titleToken.end == rawTitle.size();
  out << "</head>\n<body data-pp-task=\"" << Escape_Html(taskTitleText) << "\"";
  if (titleIsKey) {
    out << " data-pp-node-title-key=\"" << Escape_Html(titleToken.key) << "\"";
  } else {
    out << " data-pp-node-title=\"" << Escape_Html(titleText) << "\"";
  }
  out << ">\n<div class=\"layout\">\n";

  out << "<nav class=\"toc\"><div class=\"toc-title\" data-i18n=\"html.contents\">"
      << Get_Label(translator, "html.contents", "Contents") << "</div><ul>";
  Write_Toc_List(out, tree, tree.Get_Root(), page.node, pages, index, translator);
  out << "</ul></nav>\n<main>\n";

  out << "<div class=\"topbar\">";
  Write_Page_Navigation(out, pages, current, translator);
  Write_LanguageSwitch(out, translations, language, translator);
  out << "</div>\n";
  Write_Breadcrumb(out, tree, pages, index, current, translator);
  out << "<h1>" << Render_Inline(rawTitle, translator) << "</h1>\n";

  const std::string content = tree.Get_Content(page.node);
  if (!content.empty()) {
    out << "<div class=\"markdown\">" << Render_Markdown(content, translator) << "</div>\n";
  }

  const std::vector<ReportNodeId> children = tree.Get_Children(page.node);
  if (!children.empty()) {
    out << "<div class=\"children\"><h2 data-i18n=\"html.children\">"
        << Get_Label(translator, "html.children", "Children") << "</h2><ul>";
    for (ReportNodeId child : children) {
      auto found = index.find(child);
      if (found == index.end()) continue;
      out << "<li><a href=\"" << Escape_Html(pages[found->second].file) << "\">"
          << Render_Inline(Get_Node_Title(tree, child), translator) << "</a></li>";
    }
    out << "</ul></div>\n";
  }

  out << "<footer><span data-i18n=\"html.generated_by\">"
      << Get_Label(translator, "html.generated_by", "Generated by PostProver") << "</span> · "
      << Escape_Html(taskTitleText) << "</footer>\n";
  out << "</main>\n</div>\n";
  out << "<script>if (window.PostProverI18n) { window.PostProverI18n.apply("
         "window.PostProverI18n.fromLocation()); }</script>\n";
  out << "</body>\n</html>\n";
  return out.str();
}

}  // namespace

bool ConvertFrom_ReportFormat(const std::string& name, ReportFormat& out) {
  const std::string lowered = ConvertTo_Lowercase(name);
  if (lowered == "json") {
    out = ReportFormat::Json;
    return true;
  }
  if (lowered == "html" || lowered == "htm") {
    out = ReportFormat::Html;
    return true;
  }
  if (lowered == "markdown" || lowered == "md") {
    out = ReportFormat::Markdown;
    return true;
  }
  return false;
}

const char* Get_ReportFormatName(ReportFormat format) {
  switch (format) {
    case ReportFormat::Json: return "json";
    case ReportFormat::Html: return "html";
    case ReportFormat::Markdown: return "markdown";
  }
  return "json";
}

const char* Get_ReportExtension(ReportFormat format) {
  switch (format) {
    case ReportFormat::Json: return ".json";
    case ReportFormat::Html: return ".html";
    case ReportFormat::Markdown: return ".md";
  }
  return ".json";
}

std::string Render_Report(const ReportTree& tree, ReportFormat format,
                          const ReportRenderOptions& options) {
  const Translator* translator = nullptr;
  if (options.translations != nullptr) {
    const std::string language = options.language.empty()
                                     ? options.translations->Get_DefaultLanguage()
                                     : options.language;
    translator = &options.translations->Get_Translator(language);
  }

  std::ostringstream out;
  const ReportNodeId root = tree.Get_Root();
  switch (format) {
    case ReportFormat::Json:
      Write_Json_Node(out, tree, root, 0, translator);
      out << '\n';
      break;
    case ReportFormat::Markdown:
      Write_Markdown_Node(out, tree, root, 0, translator);
      break;
    case ReportFormat::Html: {
      std::string title = Get_Node_Title(tree, root);
      if (translator != nullptr) title = Resolve_MessageText(title, *translator);
      out << Get_HtmlHeader(title, translator, options.translations);
      Write_Html_Node(out, tree, root, 0, translator);
      out << "<footer>" << Get_Label(translator, "html.generated_by", "Generated by PostProver")
          << "</footer>\n</main>\n";
      if (options.translations != nullptr) {
        out << "<script>if (window.PostProverI18n) { window.PostProverI18n.apply("
               "window.PostProverI18n.fromLocation()); }</script>\n";
      }
      out << "</body>\n</html>\n";
      break;
    }
  }
  return out.str();
}

bool Write_HtmlReport(const ReportTree& tree, const std::filesystem::path& directory,
                      std::string& error, const std::filesystem::path& assetDirectory,
                      const ReportRenderOptions& options) {
  const Translator* translator = nullptr;
  if (options.translations != nullptr) {
    const std::string language = options.language.empty()
                                     ? options.translations->Get_DefaultLanguage()
                                     : options.language;
    translator = &options.translations->Get_Translator(language);
  }
  const ReportNodeId root = tree.Get_Root();
  if (!tree.Test_Valid(root)) {
    error = "report tree has no valid root";
    return false;
  }
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  if (ec) {
    error = "cannot create the report directory '" + directory.u8string() + "': " + ec.message();
    return false;
  }

  bool hasSigma = false;
  if (!assetDirectory.empty()) {
    const std::filesystem::path graphology = assetDirectory / "graphology.umd.min.js";
    const std::filesystem::path sigma = assetDirectory / "sigma.min.js";
    std::error_code existsError;
    if (std::filesystem::is_regular_file(graphology, existsError) &&
        std::filesystem::is_regular_file(sigma, existsError)) {
      std::error_code copyError;
      std::filesystem::copy_file(graphology, directory / "graphology.umd.min.js",
                                 std::filesystem::copy_options::overwrite_existing, copyError);
      if (copyError) {
        error = "cannot copy graphology.umd.min.js: " + copyError.message();
        return false;
      }
      std::filesystem::copy_file(sigma, directory / "sigma.min.js",
                                 std::filesystem::copy_options::overwrite_existing, copyError);
      if (copyError) {
        error = "cannot copy sigma.min.js: " + copyError.message();
        return false;
      }
      hasSigma = true;
    }
  }

  std::vector<HtmlPage> pages;
  std::map<ReportNodeId, std::size_t> index;
  Collect_Pages(tree, root, kInvalidReportNode, pages, index);
  if (pages.empty()) {
    error = "report tree produced no pages";
    return false;
  }

  if (!Write_ReportFile(directory / "style.css", Get_HtmlStyle(), error)) return false;

  // 代码按节点拆成独立的小文件（code/<id>.js），页面只在选中节点时按需加载，
  // 避免把整个源码库塞进每个图页面。
  std::map<std::string, CodeAsset> codeAssets;
  Collect_Code_Assets(tree, root, codeAssets);
  if (!codeAssets.empty()) {
    const std::filesystem::path codeDirectory = directory / "code";
    std::error_code codeError;
    std::filesystem::create_directories(codeDirectory, codeError);
    if (codeError) {
      error = "cannot create the code directory '" + codeDirectory.u8string() +
              "': " + codeError.message();
      return false;
    }
    for (const auto& entry : codeAssets) {
      std::string body;
      body.reserve(entry.second.text.size() + 160);
      body += "(window.PostProverCode = window.PostProverCode || {})[\"";
      body += Escape_Json(entry.first);
      body += "\"] = {\"file\": \"";
      body += Escape_Json(entry.second.file);
      body += "\", \"line\": ";
      body += std::to_string(entry.second.line);
      body += ", \"text\": \"";
      body += Escape_Json(entry.second.text);
      body += "\"};\n";
      if (!Write_ReportFile(codeDirectory / (entry.first + ".js"), body, error)) return false;
    }
  }

  for (std::size_t order = 0; order < pages.size(); ++order) {
    const std::string page = Render_Html_Page(tree, pages, index, order, hasSigma, translator,
                                              options.translations);
    if (!Write_ReportFile(directory / pages[order].file, page, error)) return false;
  }
  return true;
}

bool Write_ReportFile(const std::filesystem::path& path, const std::string& text,
                      std::string& error) {
  if (!path.parent_path().empty()) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
      error = "cannot create the report directory '" + path.parent_path().u8string() +
              "': " + ec.message();
      return false;
    }
  }
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  if (!stream.is_open()) {
    error = "cannot write report '" + path.u8string() + "'";
    return false;
  }
  stream.write(text.data(), static_cast<std::streamsize>(text.size()));
  stream.flush();
  if (!stream) {
    error = "failed to write report '" + path.u8string() + "'";
    return false;
  }
  return true;
}

}  // namespace postprover
