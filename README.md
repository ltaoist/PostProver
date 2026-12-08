# PostProver

PostProver is a C++17 static-analysis and audit tool for Lean 4 proofs. It parses Lean source into a language-neutral AST, runs pluggable evaluators over it, and renders structured reports. Its primary target is the formalization project **vp-vnp**, with **grh** as a secondary target. Reports package audit evidence for falsification.

## Features

- Hand-written Lean 4 lexer and recursive-descent parser. It builds a structured AST that downstream evaluators traverse and query.
- Dynamically loaded evaluator plugins. The built-in set covers file overview, namespace aggregation, and proof-chain analysis (roots, unresolved references, dependency graphs, diameter chains, lazy source evidence).
- Immutable object storage with deterministic addressing, CRC32c integrity checks, crash recovery, and resumable runs.
- JSON, Markdown, and multi-page static HTML reports. HTML includes table of contents, breadcrumbs, page navigation, lazy code panels, and interactive Sigma / Graphology dependency graphs.
- English and Chinese reports. Multi-language HTML is a single static site with in-place language switching and opens directly from the filesystem.
- CMake build; the core libraries and plugins rely on the C++ standard library.

## Requirements

- CMake 3.20 or newer.
- A C++17 compiler. The primary tested configuration is Windows with MSVC.
- The optional `ppb_reader` tool uses FLTK, fetched by its own CMake project.

## Building

```sh
cmake -S . -B build
cmake --build build --config Release --parallel
```

With a single-configuration generator the executable is `build/bin/postprover`; with a multi-configuration generator (Visual Studio, Xcode) it is `build/bin/Release/postprover`. Parser and evaluator plugins are written next to the executable.

## Usage

```sh
build/bin/Release/postprover --config config/math.xml --task vp-vnp
```

The repository currently includes `config/math.xml`, which defines the vp-vnp and grh tasks. Use `--list` to list plugins and tasks, `--output-dir` / `--format` to override the report destination, `--resume` to continue an unfinished run, and `--status` with `--run-id` to inspect a run.

Reports are written as JSON, Markdown, or HTML. A task may select one language with `lang="en-US"`, or several with `langs="en-US,zh-CN"`; the first is the default. Multi-language HTML keeps one static site and adds a language selector to the top toolbar. JSON and Markdown write one file per language.

See [DOCS.md](DOCS.md) for the full configuration reference, storage layout, report conventions, language packs, audit results, and plugin ABI.

## Testing

```sh
ctest --test-dir build -C Release --output-on-failure
```

The unit tests cover the lexer, parser, PPB store, parse/report stores, checkpoints, configuration, translation, and report rendering. CTest also runs an integration task over the bundled sample inputs.

## Project layout

The current repository layout is:

```text
include/postprover/   public API and data model
src/core/             runtime, object/parse/report stores, translation, reporter
src/lean/             Lean lexer and parser
src/evaluators/       file_overview, namespaces, proof_chain
res/locale/           en-US and zh-CN INI language packs
tools/ppb_reader/     optional read-only workspace viewer
config/ tests/
```

## Documentation

- [DOCS.md](DOCS.md) — architecture, configuration, storage, report conventions, audit results, and plugin ABI.
- [DOCS.zh.md](DOCS.zh.md) — Chinese documentation.
- [README.zh.md](README.zh.md) — Chinese overview.
