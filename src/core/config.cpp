#include "postprover/config.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include "postprover/xml.h"
#include "core/report_writer.h"

namespace postprover {
namespace {

namespace fs = std::filesystem;

std::string ConvertTo_TrimmedText(const std::string& value) {
  std::size_t begin = 0;
  while (begin < value.size() && std::isspace(static_cast<unsigned char>(value[begin]))) ++begin;
  std::size_t end = value.size();
  while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1]))) --end;
  return value.substr(begin, end - begin);
}

std::vector<std::string> Split_CommaList(const std::string& value) {
  std::vector<std::string> out;
  std::string current;
  for (char c : value) {
    if (c == ',') {
      std::string item = ConvertTo_TrimmedText(current);
      if (!item.empty()) out.push_back(item);
      current.clear();
    } else {
      current.push_back(c);
    }
  }
  std::string item = ConvertTo_TrimmedText(current);
  if (!item.empty()) out.push_back(item);
  return out;
}

std::vector<std::string> Split_PatternList(const std::string& value) {
  std::vector<std::string> out;
  std::string current;
  for (char c : value) {
    if (c == ',' || c == ';') {
      std::string item = ConvertTo_TrimmedText(current);
      if (!item.empty()) out.push_back(item);
      current.clear();
    } else {
      current.push_back(c);
    }
  }
  std::string item = ConvertTo_TrimmedText(current);
  if (!item.empty()) out.push_back(item);
  return out;
}

bool ConvertTo_Boolean(const std::string& value, bool fallback) {
  std::string lowered = value;
  std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (lowered == "true" || lowered == "1" || lowered == "yes" || lowered == "on") return true;
  if (lowered == "false" || lowered == "0" || lowered == "no" || lowered == "off") return false;
  return fallback;
}

Options Read_OptionList(const XmlNode& parent) {
  Options options;
  for (const XmlNode& node : parent.children) {
    if (node.name != "option") continue;
    const std::string* name = node.Get_Attribute("name");
    if (name == nullptr) continue;
    const std::string* value = node.Get_Attribute("value");
    std::string text = value != nullptr ? *value : ConvertTo_TrimmedText(node.text);
    options.emplace_back(*name, text);
  }
  return options;
}

void Add_Error(std::vector<std::string>& errors, int line, const std::string& message) {
  if (line > 0) {
    errors.push_back("line " + std::to_string(line) + ": " + message);
  } else {
    errors.push_back(message);
  }
}

std::string ConvertTo_Lowercase(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

void Append_EvaluatorLeaves(EvaluatorNode& parent, const std::vector<std::string>& refs) {
  for (const auto& ref : refs) {
    EvaluatorNode leaf;
    leaf.type = EvaluatorNodeType::Evaluator;
    leaf.ref = ref;
    parent.children.push_back(std::move(leaf));
  }
}

bool ConvertFrom_EvaluatorNode(const XmlNode& xml, const std::string& taskId, EvaluatorNode& out,
                               TaskConfig& task, std::vector<std::string>& errors) {
  if (xml.name == "evaluator") {
    const std::string* ref = xml.Get_Attribute("ref");
    if (ref == nullptr) ref = xml.Get_Attribute("id");
    if (ref == nullptr || ref->empty()) {
      Add_Error(errors, xml.line, "task '" + taskId + "' has an <evaluator> without a ref");
      return false;
    }
    out.type = EvaluatorNodeType::Evaluator;
    out.ref = *ref;
    if (const std::string* name = xml.Get_Attribute("name")) out.name = *name;
    task.evaluatorOptions[out.ref] = Read_OptionList(xml);
    return true;
  }

  const std::string lowered = ConvertTo_Lowercase(xml.name);
  if (lowered == "sequence") {
    out.type = EvaluatorNodeType::Sequence;
  } else if (lowered == "selector") {
    out.type = EvaluatorNodeType::Selector;
  } else if (lowered == "parallel") {
    out.type = EvaluatorNodeType::Parallel;
    if (const std::string* policy = xml.Get_Attribute("policy")) {
      const std::string loweredPolicy = ConvertTo_Lowercase(ConvertTo_TrimmedText(*policy));
      if (loweredPolicy == "any") {
        out.requireAll = false;
      } else if (loweredPolicy != "all") {
        Add_Error(errors, xml.line,
                  "task '" + taskId + "' uses unknown parallel policy '" + *policy + "'");
        return false;
      }
    }
  } else {
    Add_Error(errors, xml.line,
              "task '" + taskId + "' uses unknown evaluator behaviour node <" + xml.name + ">");
    return false;
  }

  if (const std::string* name = xml.Get_Attribute("name")) out.name = *name;
  for (const XmlNode& child : xml.children) {
    EvaluatorNode parsed;
    if (!ConvertFrom_EvaluatorNode(child, taskId, parsed, task, errors)) continue;
    out.children.push_back(std::move(parsed));
  }
  if (out.children.empty()) {
    Add_Error(errors, xml.line,
              "task '" + taskId + "' has an empty <" + xml.name + "> behaviour node");
    return false;
  }
  return true;
}

// Keeps the first occurrence of each evaluator leaf and drops duplicates.
// Composites that become empty are removed as well.
bool Prune_EvaluatorNode(EvaluatorNode& node, std::set<std::string>& seen) {
  if (node.type == EvaluatorNodeType::Evaluator) {
    return seen.insert(node.ref).second;
  }
  std::vector<EvaluatorNode> kept;
  kept.reserve(node.children.size());
  for (auto& child : node.children) {
    if (Prune_EvaluatorNode(child, seen)) kept.push_back(std::move(child));
  }
  node.children = std::move(kept);
  return !node.children.empty();
}

bool Read_File(const std::string& path, std::string& out) {
  std::ifstream stream(fs::u8path(path), std::ios::binary);
  if (!stream) return false;
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  out = buffer.str();
  return true;
}

}  // namespace

std::vector<std::string> Collect_EvaluatorIds(const EvaluatorNode& node) {
  std::vector<std::string> ids;
  if (node.type == EvaluatorNodeType::Evaluator) {
    ids.push_back(node.ref);
    return ids;
  }
  for (const auto& child : node.children) {
    const std::vector<std::string> childIds = Collect_EvaluatorIds(child);
    ids.insert(ids.end(), childIds.begin(), childIds.end());
  }
  return ids;
}

ConfigLoadResult Import_Config(const std::string& path) {
  ConfigLoadResult result;
  fs::path resourcePath = fs::u8path(path);
  std::error_code ec;
  fs::path absolute = fs::absolute(resourcePath, ec);
  if (!ec) resourcePath = absolute;
  resourcePath = resourcePath.lexically_normal();
  result.config.path = resourcePath.u8string();
  result.config.directory = resourcePath.parent_path().u8string();

  std::string text;
  if (!Read_File(result.config.path, text)) {
    result.errors.push_back("unable to read configuration file: " + result.config.path);
    return result;
  }

  XmlNode root;
  std::string parseError;
  if (!ConvertFrom_Xml(text, root, parseError)) {
    result.errors.push_back("XML error: " + parseError);
    return result;
  }
  if (root.name != "postprover") {
    Add_Error(result.errors, root.line, "root element must be <postprover>");
    return result;
  }

  if (const XmlNode* options = root.Get_FirstChild("options")) {
    result.config.options = Read_OptionList(*options);
  }

  // Optional <runtime workers=".." tmp-dir=".." pack-size=".."/> defaults.
  if (const XmlNode* runtime = root.Get_FirstChild("runtime")) {
    auto addAttribute = [&](const char* attributeName, const char* key) {
      if (const std::string* value = runtime->Get_Attribute(attributeName)) {
        result.config.options.emplace_back(key, *value);
      }
    };
    addAttribute("workers", "workers");
    addAttribute("tmp-dir", "tmp-dir");
    addAttribute("pack-size", "pack-size");
    addAttribute("locale-dir", "locale-dir");
  }

  if (const XmlNode* plugins = root.Get_FirstChild("plugins")) {
    std::set<std::string> ids;
    for (const XmlNode& node : plugins->children) {
      if (node.name != "plugin") continue;
      PluginConfig plugin;
      const std::string* id = node.Get_Attribute("id");
      const std::string* kind = node.Get_Attribute("type");
      if (kind == nullptr) kind = node.Get_Attribute("kind");
      const std::string* library = node.Get_Attribute("library");
      if (library == nullptr) library = node.Get_Attribute("path");
      if (id == nullptr || id->empty()) {
        Add_Error(result.errors, node.line, "<plugin> is missing the id attribute");
        continue;
      }
      if (kind == nullptr || (*kind != "parser" && *kind != "evaluator")) {
        Add_Error(result.errors, node.line,
                 "plugin '" + *id + "' must have type=\"parser\" or type=\"evaluator\"");
        continue;
      }
      if (library == nullptr || library->empty()) {
        Add_Error(result.errors, node.line, "plugin '" + *id + "' is missing the library attribute");
        continue;
      }
      if (!ids.insert(*id).second) {
        Add_Error(result.errors, node.line, "duplicate plugin id '" + *id + "'");
        continue;
      }
      plugin.id = *id;
      plugin.kind = *kind;
      plugin.library = *library;
      plugin.options = Read_OptionList(node);
      result.config.plugins.push_back(std::move(plugin));
    }
  }

  std::set<std::string> taskIds;
  for (const XmlNode& node : root.children) {
    if (node.name != "task") continue;
    TaskConfig task;
    const std::string* id = node.Get_Attribute("id");
    const std::string* parser = node.Get_Attribute("parser");
    if (id == nullptr || id->empty()) {
      Add_Error(result.errors, node.line, "<task> is missing the id attribute");
      continue;
    }
    if (!taskIds.insert(*id).second) {
      Add_Error(result.errors, node.line, "duplicate task id '" + *id + "'");
      continue;
    }
    task.id = *id;
    if (parser == nullptr || parser->empty()) {
      const XmlNode* parserNode = node.Get_FirstChild("parser");
      if (parserNode != nullptr) {
        if (const std::string* ref = parserNode->Get_Attribute("ref")) parser = ref;
        if (parser == nullptr) parser = parserNode->Get_Attribute("id");
      }
    }
    if (parser == nullptr || parser->empty()) {
      Add_Error(result.errors, node.line, "task '" + task.id + "' is missing the parser attribute");
      continue;
    }
    task.parser = *parser;

    if (const std::string* output = node.Get_Attribute("output")) task.output = *output;
    if (const std::string* format = node.Get_Attribute("format")) task.format = *format;
    if (const std::string* stdoutValue = node.Get_Attribute("stdout")) {
      task.stdoutOutput = ConvertTo_Boolean(*stdoutValue, false);
    }
    if (const std::string* langs = node.Get_Attribute("langs")) {
      task.languages = Split_CommaList(*langs);
    }
    if (task.languages.empty()) {
      if (const std::string* lang = node.Get_Attribute("lang")) {
        task.languages = Split_CommaList(*lang);
      }
    }
    if (const std::string* evaluators = node.Get_Attribute("evaluators")) {
      Append_EvaluatorLeaves(task.evaluators, Split_CommaList(*evaluators));
    }

    for (const XmlNode& child : node.children) {
      if (child.name == "input") {
        InputSpec input;
        const std::string* inputPath = child.Get_Attribute("path");
        if (inputPath == nullptr) inputPath = child.Get_Attribute("dir");
        if (inputPath != nullptr) input.path = ConvertTo_TrimmedText(*inputPath);
        if (input.path.empty()) input.path = ConvertTo_TrimmedText(child.text);
        if (input.path.empty()) {
          Add_Error(result.errors, child.line, "task '" + task.id + "' has an <input> without a path");
          continue;
        }
        if (const std::string* recursive = child.Get_Attribute("recursive")) {
          input.recursive = ConvertTo_Boolean(*recursive, true);
        }
        if (const std::string* include = child.Get_Attribute("include")) {
          input.include = Split_PatternList(*include);
        }
        if (const std::string* extensions = child.Get_Attribute("extensions")) {
          for (const auto& extension : Split_PatternList(*extensions)) {
            std::string pattern = extension;
            if (pattern.find('*') == std::string::npos) {
              if (!pattern.empty() && pattern.front() != '.') pattern.insert(pattern.begin(), '.');
              pattern.insert(pattern.begin(), '*');
            }
            input.include.push_back(pattern);
          }
        }
        if (const std::string* exclude = child.Get_Attribute("exclude")) {
          input.exclude = Split_PatternList(*exclude);
        }
        task.inputs.push_back(std::move(input));
      } else if (child.name == "parser-options" || child.name == "parser") {
        Options options = Read_OptionList(child);
        task.parserOptions.insert(task.parserOptions.end(), options.begin(), options.end());
      } else if (child.name == "evaluators") {
        EvaluatorNode container;
        container.type = EvaluatorNodeType::Sequence;
        bool explicitStrategy = false;
        if (const std::string* strategy = child.Get_Attribute("strategy")) {
          explicitStrategy = true;
          const std::string lowered = ConvertTo_Lowercase(ConvertTo_TrimmedText(*strategy));
          if (lowered == "sequence") {
            container.type = EvaluatorNodeType::Sequence;
          } else if (lowered == "selector") {
            container.type = EvaluatorNodeType::Selector;
          } else if (lowered == "parallel") {
            container.type = EvaluatorNodeType::Parallel;
            if (const std::string* policy = child.Get_Attribute("policy")) {
              const std::string loweredPolicy =
                  ConvertTo_Lowercase(ConvertTo_TrimmedText(*policy));
              if (loweredPolicy == "any") {
                container.requireAll = false;
              } else if (loweredPolicy != "all") {
                Add_Error(result.errors, child.line,
                          "task '" + task.id + "' uses unknown parallel policy '" + *policy + "'");
              }
            }
          } else {
            Add_Error(result.errors, child.line,
                      "task '" + task.id + "' uses unknown evaluator strategy '" + *strategy + "'");
          }
        }
        if (const std::string* refs = child.Get_Attribute("ref")) {
          Append_EvaluatorLeaves(container, Split_CommaList(*refs));
        }
        Append_EvaluatorLeaves(container, Split_CommaList(ConvertTo_TrimmedText(child.text)));
        for (const XmlNode& nested : child.children) {
          EvaluatorNode parsed;
          if (!ConvertFrom_EvaluatorNode(nested, task.id, parsed, task, result.errors)) continue;
          container.children.push_back(std::move(parsed));
        }
        if (container.children.empty()) {
          Add_Error(result.errors, child.line,
                    "task '" + task.id + "' has an <evaluators> without any evaluator");
          continue;
        }
        // A lone nested composite is the real root; otherwise the container
        // (implicit sequence or explicit strategy) is the root.
        EvaluatorNode parsedContainer;
        if (!explicitStrategy && container.children.size() == 1 &&
            !container.children.front().Test_Leaf()) {
          parsedContainer = std::move(container.children.front());
        } else {
          parsedContainer = std::move(container);
        }
        if (task.evaluators.children.empty() &&
            task.evaluators.type == EvaluatorNodeType::Sequence) {
          task.evaluators = std::move(parsedContainer);
        } else {
          task.evaluators.children.push_back(std::move(parsedContainer));
        }
      } else if (child.name == "evaluator") {
        EvaluatorNode parsed;
        if (!ConvertFrom_EvaluatorNode(child, task.id, parsed, task, result.errors)) continue;
        task.evaluators.children.push_back(std::move(parsed));
      } else if (child.name == "output") {
        if (const std::string* outputPath = child.Get_Attribute("path")) task.output = *outputPath;
        if (const std::string* format = child.Get_Attribute("format")) task.format = *format;
        if (const std::string* stdoutValue = child.Get_Attribute("stdout")) {
          task.stdoutOutput = ConvertTo_Boolean(*stdoutValue, false);
        }
      } else if (child.name == "option") {
        const std::string* name = child.Get_Attribute("name");
        if (name != nullptr) {
          const std::string* value = child.Get_Attribute("value");
          task.parserOptions.emplace_back(*name, value != nullptr ? *value : ConvertTo_TrimmedText(child.text));
        }
      }
    }

    // Remove duplicate evaluator leaves while preserving the first occurrence;
    // the behaviour tree shape is otherwise kept.
    std::set<std::string> seenEvaluators;
    Prune_EvaluatorNode(task.evaluators, seenEvaluators);
    const std::vector<std::string> evaluatorIds = Collect_EvaluatorIds(task.evaluators);
    if (evaluatorIds.empty()) {
      Add_Error(result.errors, node.line, "task '" + task.id + "' has no evaluators");
      continue;
    }
    if (task.inputs.empty()) {
      Add_Error(result.errors, node.line, "task '" + task.id + "' has no inputs");
      continue;
    }
    ReportFormat reportFormat;
    if (!ConvertFrom_ReportFormat(task.format, reportFormat)) {
      Add_Error(result.errors, node.line,
                "task '" + task.id + "' uses unsupported output format '" + task.format +
                    "' (use json, html or markdown)");
      continue;
    }
    task.format = Get_ReportFormatName(reportFormat);
    if (task.output.empty()) task.stdoutOutput = true;
    result.config.tasks.push_back(std::move(task));
  }

  // Validate references.
  std::map<std::string, std::string> pluginKinds;
  for (const auto& plugin : result.config.plugins) pluginKinds[plugin.id] = plugin.kind;
  for (const auto& task : result.config.tasks) {
    auto parser = pluginKinds.find(task.parser);
    if (parser == pluginKinds.end()) {
      result.errors.push_back("task '" + task.id + "' references unknown parser plugin '" + task.parser + "'");
    } else if (parser->second != "parser") {
      result.errors.push_back("task '" + task.id + "' references plugin '" + task.parser +
                              "' but it is a " + parser->second);
    }
    for (const auto& evaluator : Collect_EvaluatorIds(task.evaluators)) {
      auto found = pluginKinds.find(evaluator);
      if (found == pluginKinds.end()) {
        result.errors.push_back("task '" + task.id + "' references unknown evaluator plugin '" + evaluator + "'");
      } else if (found->second != "evaluator") {
        result.errors.push_back("task '" + task.id + "' references plugin '" + evaluator +
                                "' but it is a " + found->second);
      }
    }
  }

  if (result.config.tasks.empty() && result.errors.empty()) {
    result.errors.push_back("configuration defines no tasks");
  }

  result.ok = result.errors.empty();
  return result;
}

}  // namespace postprover
