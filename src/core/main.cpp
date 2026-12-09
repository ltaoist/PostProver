#include <cstdint>
#include <filesystem>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "postprover/config.h"
#include "postprover/run_state.h"
#include "postprover/runtime.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

namespace fs = std::filesystem;

struct CommandLine {
  std::string configPath;
  std::vector<std::string> tasks;
  std::vector<std::string> pluginDirectories;
  std::string output;
  std::string outputDirectory;
  std::string format;
  std::string tmpDirectory;
  std::string runId;
  std::uint64_t packSize = 256ull * 1024ull * 1024ull;
  std::size_t workers = 0;
  bool packSizeSet = false;
  bool resume = false;
  bool status = false;
  bool useStdout = false;
  bool quiet = false;
  bool verbose = false;
  bool list = false;
  bool help = false;
  bool version = false;
};

#if defined(_WIN32)
std::string ConvertTo_Utf8(const std::wstring& wide) {
  if (wide.empty()) return {};
  int length = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0,
                                   nullptr, nullptr);
  if (length <= 0) return {};
  std::string out(static_cast<std::size_t>(length), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), length,
                      nullptr, nullptr);
  return out;
}
#endif

void Write_Usage() {
  std::cout << R"(PostProver - extensible parser/evaluator task runner

Usage:
  postprover [options]

Options:
  -c, --config <file>       XML configuration file (default: postprover.xml
                            or config/math.xml)
  -t, --task <id>           Run only the given task (may be repeated)
  -p, --plugin-dir <dir>    Additional directory to search for plugin libraries
                            (may be repeated)
  -o, --output <file>       Write the report of a single task to this file
                            (HTML writes a directory: index.html + one page per node)
      --output-dir <dir>    Write <task-id>.json|.html|.md reports here
                            (HTML writes <dir>/<task-id>/index.html)
      --format <fmt>        Override the report format: json, html or markdown
      --tmp-dir <dir>       Root directory for run workspaces (required unless
                            <runtime tmp-dir="..."/> is configured; relative
                            paths resolve against the current directory)
      --run-id <id>         Explicit run id; with --resume, pick this run
      --resume              Continue the latest unfinished run for each task
                            (or the run given by --run-id)
      --status              Print the run state of --run-id and exit
      --workers <n>         Parser threads per task (default: all CPU cores)
      --pack-size <bytes>   Maximum size of one object pack (default: 256 MiB)
      --stdout              Always print reports to standard output
  -q, --quiet               Suppress progress messages
  -v, --verbose             Print detailed progress information
      --list                List configured plugins and tasks
  -h, --help                Show this help
      --version             Show the version

Configuration sketch:
  <postprover>
    <plugins>
      <plugin id="lean" type="parser" library="lean_parser"/>
      <plugin id="file_overview" type="evaluator" library="file_overview_evaluator"/>
    </plugins>
    <task id="sample" parser="lean" output="out/sample.json">
      <input path="../math/primes-5000-5020/Solution.lean"/>
      <evaluators strategy="sequence">
        <evaluator ref="file_overview"/>
        <parallel policy="all">
          <evaluator ref="namespaces"/>
          <evaluator ref="proof_chain"/>
        </parallel>
      </evaluators>
    </task>
  </postprover>

Evaluator behaviour tree nodes:
  <evaluator ref="..."/>                     run one evaluator
  <sequence> ... </sequence>                 run in order, stop at first failure
  <selector> ... </selector>                 run in order, stop at first success
  <parallel policy="all|any"> ... </parallel>
                                             run every child; success by policy
  <evaluators strategy="sequence|selector|parallel"> is the implicit root
  container; a comma list such as <evaluators>file_overview,namespaces</evaluators>
  is still supported and becomes a sequence.

Input forms:
  <input path="file.lean"/>
  <input path="math/primes-5000-5020"/>                     (parser default extensions)
  <input path="math/primes-5000-5020" extensions=".lean,.txt"/>
  <input path="math" include="src/**/*.lean" exclude="**/generated/**"/>
  <input path="math/primes-5000-5020" recursive="false"/>
  Directories and glob patterns can be mixed across multiple <input> elements.

Report model:
  Every task produces one report tree (name/title/content/children).  JSON is
  the tree itself; Markdown is a depth-first projection; HTML is exported as a
  directory with index.html, one page per node and full contents/navigation.
  Evaluators write Markdown into their own subtree, visible to later evaluators
  only after they succeed; the tree is persisted incrementally to a PPB report
  store after every evaluator commit.

Plugin libraries are shared libraries (DLL/so/dylib) exporting
postprover_plugin_descriptor.  Parser plugins produce the shared AST, the runner
stores it once, and evaluator plugins read it back lazily through AstNodeView.
)";
}

bool ConvertFrom_CommandLine(const std::vector<std::string>& args, CommandLine& out, std::string& error) {
  auto takeValue = [&](int& index, const std::string& option, std::string& target) -> bool {
    if (index + 1 >= static_cast<int>(args.size())) {
      error = "missing value for " + option;
      return false;
    }
    target = args[++index];
    return true;
  };

  for (int i = 1; i < static_cast<int>(args.size()); ++i) {
    std::string argument = args[i];
    std::string inlineValue;
    bool hasInlineValue = false;
    if (argument.rfind("--", 0) == 0) {
      std::size_t equals = argument.find('=');
      if (equals != std::string::npos) {
        inlineValue = argument.substr(equals + 1);
        argument = argument.substr(0, equals);
        hasInlineValue = true;
      }
    }

    auto valueFor = [&](const std::string& option, std::string& target) -> bool {
      if (hasInlineValue) {
        target = inlineValue;
        return true;
      }
      return takeValue(i, option, target);
    };

    if (argument == "-c" || argument == "--config") {
      if (!valueFor(argument, out.configPath)) return false;
    } else if (argument == "-t" || argument == "--task") {
      std::string value;
      if (!valueFor(argument, value)) return false;
      out.tasks.push_back(value);
    } else if (argument == "-p" || argument == "--plugin-dir") {
      std::string value;
      if (!valueFor(argument, value)) return false;
      out.pluginDirectories.push_back(value);
    } else if (argument == "-o" || argument == "--output") {
      if (!valueFor(argument, out.output)) return false;
    } else if (argument == "--output-dir") {
      if (!valueFor(argument, out.outputDirectory)) return false;
    } else if (argument == "--format") {
      if (!valueFor(argument, out.format)) return false;
    } else if (argument == "--tmp-dir") {
      if (!valueFor(argument, out.tmpDirectory)) return false;
    } else if (argument == "--run-id") {
      if (!valueFor(argument, out.runId)) return false;
    } else if (argument == "--workers") {
      std::string value;
      if (!valueFor(argument, value)) return false;
      try {
        out.workers = static_cast<std::size_t>(std::stoull(value));
      } catch (...) {
        error = "invalid value for --workers: " + value;
        return false;
      }
    } else if (argument == "--pack-size") {
      std::string value;
      if (!valueFor(argument, value)) return false;
      try {
        out.packSize = std::stoull(value);
        out.packSizeSet = true;
      } catch (...) {
        error = "invalid value for --pack-size: " + value;
        return false;
      }
    } else if (argument == "--resume") {
      out.resume = true;
    } else if (argument == "--status") {
      out.status = true;
    } else if (argument == "--stdout") {
      out.useStdout = true;
    } else if (argument == "-q" || argument == "--quiet") {
      out.quiet = true;
    } else if (argument == "-v" || argument == "--verbose") {
      out.verbose = true;
    } else if (argument == "--list") {
      out.list = true;
    } else if (argument == "-h" || argument == "--help") {
      out.help = true;
    } else if (argument == "--version") {
      out.version = true;
    } else {
      error = "unknown option '" + argument + "'";
      return false;
    }
  }
  return true;
}

std::string Get_DefaultConfig() {
  if (fs::exists("postprover.xml")) return "postprover.xml";
  if (fs::exists("config/math.xml")) return "config/math.xml";
  return "postprover.xml";
}

void Show_EvaluatorNode(const postprover::EvaluatorNode& node, int depth) {
  std::cout << '\n' << std::string(static_cast<std::size_t>(depth * 2), ' ');
  switch (node.type) {
    case postprover::EvaluatorNodeType::Evaluator:
      std::cout << "evaluator " << node.ref;
      break;
    case postprover::EvaluatorNodeType::Sequence:
      std::cout << "sequence";
      break;
    case postprover::EvaluatorNodeType::Selector:
      std::cout << "selector";
      break;
    case postprover::EvaluatorNodeType::Parallel:
      std::cout << "parallel(" << (node.requireAll ? "all" : "any") << ')';
      break;
  }
  if (!node.name.empty()) std::cout << " [" << node.name << ']';
  for (const auto& child : node.children) Show_EvaluatorNode(child, depth + 1);
}

void Show_Config(const postprover::Config& config) {
  std::string displayPath = config.path;
  const fs::path relative = fs::u8path(config.path).lexically_relative(fs::current_path());
  if (!relative.empty()) displayPath = relative.generic_u8string();
  std::cout << "Configuration: " << displayPath << "\n\nPlugins:\n";
  for (const auto& plugin : config.plugins) {
    std::cout << "  " << plugin.id << " (" << plugin.kind << ") -> " << plugin.library << '\n';
  }
  std::cout << "\nTasks:\n";
  for (const auto& task : config.tasks) {
    std::cout << "  " << task.id << "  parser=" << task.parser << "  evaluators:";
    Show_EvaluatorNode(task.evaluators, 2);
    std::cout << '\n';
    if (!task.output.empty()) std::cout << "    output=" << task.output << '\n';
    std::cout << '\n';
    for (const auto& input : task.inputs) {
      std::cout << "    input: " << input.path;
      if (!input.include.empty()) {
        std::cout << "  include=";
        for (std::size_t i = 0; i < input.include.size(); ++i) {
          if (i != 0) std::cout << ',';
          std::cout << input.include[i];
        }
      }
      if (!input.exclude.empty()) {
        std::cout << "  exclude=";
        for (std::size_t i = 0; i < input.exclude.size(); ++i) {
          if (i != 0) std::cout << ',';
          std::cout << input.exclude[i];
        }
      }
      if (!input.recursive) std::cout << "  non-recursive";
      std::cout << '\n';
    }
  }
}

}  // namespace

int Invoke_Application(const std::vector<std::string>& args) {
#if defined(_WIN32)
  SetConsoleOutputCP(CP_UTF8);
#endif

  CommandLine commandLine;
  std::string parseError;
  if (!ConvertFrom_CommandLine(args, commandLine, parseError)) {
    std::cerr << "postprover: " << parseError << "\n\n";
    Write_Usage();
    return 2;
  }
  if (commandLine.help) {
    Write_Usage();
    return 0;
  }
  if (commandLine.version) {
    std::cout << "PostProver 1.0.0\n";
    return 0;
  }

  std::string configPath = commandLine.configPath.empty() ? Get_DefaultConfig() : commandLine.configPath;
  postprover::ConfigLoadResult loaded = postprover::Import_Config(configPath);
  if (!loaded.ok) {
    std::cerr << "postprover: configuration error\n";
    for (const auto& error : loaded.errors) std::cerr << "  " << error << '\n';
    return 2;
  }

  if (commandLine.list) {
    Show_Config(loaded.config);
    return 0;
  }

  if (commandLine.status) {
    if (commandLine.runId.empty()) {
      std::cerr << "postprover: --status requires --run-id\n";
      return 2;
    }
    const std::string tmpDirectory = commandLine.tmpDirectory.empty()
                                         ? postprover::Get_OptionValue(loaded.config.options, "tmp-dir")
                                         : commandLine.tmpDirectory;
    if (tmpDirectory.empty()) {
      std::cerr << "postprover: no temporary directory configured; pass --tmp-dir <dir> "
                   "or add <runtime tmp-dir=\"...\"/> to the configuration\n";
      return 2;
    }
    fs::path root = fs::u8path(tmpDirectory);
    if (root.is_relative()) root = fs::current_path() / root;
    root = root.lexically_normal();
    for (const auto& task : loaded.config.tasks) {
      const fs::path workspace = root / (commandLine.runId + "-" + task.id);
      postprover::RunStateData state;
      std::string error;
      if (postprover::RunState::Read_RunState(workspace, state, error)) {
        std::cout << task.id << ": attempt=" << state.attempt << " status=" << state.status << '\n';
      } else {
        std::cout << task.id << ": not started\n";
      }
    }
    return 0;
  }

  postprover::RunOptions options;
  options.onlyTasks = commandLine.tasks;
  options.pluginDirectories = commandLine.pluginDirectories;
  options.outputOverride = commandLine.output;
  options.outputDirectory = commandLine.outputDirectory;
  options.formatOverride = commandLine.format;
  options.tmpDirectory = commandLine.tmpDirectory.empty()
                             ? postprover::Get_OptionValue(loaded.config.options, "tmp-dir")
                             : commandLine.tmpDirectory;
  options.runId = commandLine.runId;
  options.packSize = commandLine.packSize;
  if (!commandLine.packSizeSet) {
    const std::string value = postprover::Get_OptionValue(loaded.config.options, "pack-size");
    if (!value.empty()) {
      try {
        options.packSize = std::stoull(value);
      } catch (...) {
      }
    }
  }
  options.workers = commandLine.workers;
  if (options.workers == 0) {
    const std::string value = postprover::Get_OptionValue(loaded.config.options, "workers");
    if (!value.empty()) {
      try {
        options.workers = static_cast<std::size_t>(std::stoull(value));
      } catch (...) {
      }
    }
  }
  options.resume = commandLine.resume;
  options.useStdout = commandLine.useStdout;
  options.quiet = commandLine.quiet;
  options.verbose = commandLine.verbose;

  if (options.tmpDirectory.empty()) {
    std::cerr << "postprover: no temporary directory configured; pass --tmp-dir <dir> "
                 "or add <runtime tmp-dir=\"...\"/> to the configuration\n";
    return 2;
  }

  postprover::RunSummary summary = postprover::Invoke_Config(loaded.config, options);
  if (!summary.errors.empty()) {
    for (const auto& error : summary.errors) std::cerr << "postprover: " << error << '\n';
  }
  return summary.ok ? 0 : 1;
}

#if defined(_WIN32)
int main() {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  std::vector<std::string> args;
  if (argv != nullptr) {
    args.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) args.push_back(ConvertTo_Utf8(argv[i]));
    LocalFree(argv);
  }
  return Invoke_Application(args);
}
#else
int main(int argc, char** argv) {
  return Invoke_Application(std::vector<std::string>(argv, argv + argc));
}
#endif
