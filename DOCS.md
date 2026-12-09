# PostProver Documentation

This document describes the design, storage model, configuration, report conventions, and extension points of PostProver. The short overview is in [README.md](README.md). A Chinese version is in [DOCS.zh.md](DOCS.zh.md).

## Design goals

PostProver is built for post-generation, pre-review auditing of Lean 4 proofs. Its primary target is the formalization project **vp-vnp**; **grh** is a secondary target used to exercise the same pipeline at a larger scale. The tool produces evidence for falsification:

- where the proof's trust is concentrated;
- which dependency edges look suspicious or cyclic;
- which names are unresolved;
- whether `sorry` or `axiom` constructs appear in the analyzed sources;
- which formal statement the report covers.

A report is an evidence package for a human or a kernel run.

## Current capabilities

- Syntax-level parsing of Lean sources into addressable ASTs.
- Immutable object storage with commit logs, crash recovery and resumable runs.
- A transactional report tree with JSON, Markdown and multi-page HTML output.
- Bilingual reports: language selection in configuration and in-place switching in static HTML.
- Three built-in evaluators: file overview, namespaces and proof chain.
- A read-only workspace viewer.
- Unit tests and an integration test over bundled sample inputs.

## Repository layout

The current repository layout is:

| Path | Contents |
| --- | --- |
| `include/postprover/` | `Parser` / `Evaluator` interfaces, AST, `Value`, PPB, `ReportTree`, plugin descriptor |
| `src/core/` | configuration and plugin loading, input expansion, thread-pool parsing, evaluator orchestration, report output, resume |
| `src/core/ppb.cpp` | immutable pack store, object addressing, checksums, chunking and crash recovery |
| `src/core/parse_store.cpp` | AST commit log, frozen manifest and recovery by commit position |
| `src/core/report_store.cpp` | copy-on-write report tree persistence and commit log |
| `src/core/translation.cpp` | INI language packs, message tokens, interpolation and fallback |
| `src/lean/` | lexer, parser and parser plugin entry point |
| `src/evaluators/` | the three evaluator plugins and the shared analysis index |
| `tools/ppb_reader/` | FLTK workspace viewer |
| `res/` | Sigma and Graphology scripts and the `locale/` language packs |
| `config/` | task configurations |
| `math/` | Lean project inputs (vp-vnp, grh-compact, primes, pythagoras) |
| `tests/` | unit tests and the test framework |

## Pipeline

![PostProver architecture](docs/arch.png)

```text
Lean source -> parser -> evaluator plugins -> report tree -> JSON / Markdown / HTML
```

### Parser

The parser is a hand-written Lean 4 lexer and recursive-descent parser. It produces a language-neutral tree of commands, terms and tactics.

- The lexer handles identifiers, numbers, strings, characters, doc comments, escaped identifiers, interpolated strings and raw strings.
- The parser covers `import`, `namespace`, `section`, `open`, `variable`, `universe`, `attribute`, `mutual`, declarations such as `def`, `theorem`, `lemma`, `example`, `abbrev`, `opaque`, `axiom`, `constant`, `instance`, `inductive`, `structure` and `class`, and records `syntax`, `notation`, `macro`, `macro_rules` and `elab` commands structurally.
- Terms and tactics become nodes (tactic sequences, groups, lists, focus blocks, and so on). `sorry` nodes are represented and can be recognized by evaluators.

This layer produces a structural representation of the source. Macro expansion and elaboration are handled by Lean or other tools.

### Evaluators

Evaluators are plugins. The runtime loads them from the configuration, invokes them on the AST and source files, and gives each one a transactional report subtree.

Built-in evaluators:

- `file_overview`: per-file token, diagnostic, import, namespace, declaration and declaration-kind statistics.
- `namespaces`: declarations grouped by Lean `namespace`.
- `proof_chain`: a project-wide declaration index; references from proof bodies; configured or auto-detected roots; unresolved names; dependency graphs; diameter chains; lazy source evidence.

Evaluators are composed as a behaviour tree:

- `sequence`: run in order, stop at first failure;
- `selector`: run in order, stop at first success;
- `parallel policy="all|any"`: run every child, determine success by policy.

Each evaluator can have its own options, state store and checkpoint. A new analysis dimension normally means a new plugin and a configuration entry.

### Reporter

The reporter renders the report tree as JSON, Markdown, or a multi-page static HTML site.

Report nodes have `name`, `title`, `content` (Markdown) and children. Visible nodes produce pages; hidden data nodes whose names start with `_` carry payloads for the HTML exporter. Report content may use three conventions:

- `code-file`: inline source evidence; the HTML exporter turns it into lazy `code/<id>.js` assets.
- `sigma`: a JSON payload for an interactive dependency graph rendered with Sigma and Graphology.
- `diameter`: a JSON payload for the diameter-chain control.

## Storage and reliability

### PPB object store

Parsed trees are serialized once and appended to immutable PPB pack files. An object is addressed by `ObjectId` (pack id + byte offset). Pack ids are monotonic, so identical input produces identical layout.

- Records carry CRC32c checksums.
- Objects larger than a pack are split into a header record and chunk records; chunks may live in different packs.
- Reads are on demand.

### Run workspace

A task run uses a workspace below the configured temporary directory:

- `run.state`, `run.lock`, `config.snapshot`: run status, exclusive lock and configuration snapshot.
- `parse/`: `packs/`, `parsing.log`, `manifest.bin`.
- `report/`: `packs/`, `report.log`, `manifest.bin`.
- `eval/<evaluator-id>/`: evaluator state packs and checkpoint.

Parse, report and evaluator state use append-only logs with committed extents. After a crash, incomplete records are truncated at the last valid commit. Frozen stores reject further writes. `--resume` can reuse completed parsing, skip committed evaluators, and restore evaluator checkpoints. A run lock prevents two processes from writing the same workspace.

## Configuration reference

Tasks are described by XML. The example below is a minimal task; `config/math.xml` contains the real vp-vnp and grh tasks.

```xml
<postprover version="1">
  <runtime tmp-dir="tmp/postprover" locale-dir="res/locale" workers="8" pack-size="268435456"/>

  <plugins>
    <plugin id="lean" type="parser" library="lean_parser"/>
    <plugin id="file_overview" type="evaluator" library="file_overview_evaluator"/>
    <plugin id="namespaces" type="evaluator" library="namespaces_evaluator"/>
    <plugin id="proof_chain" type="evaluator" library="proof_chain_evaluator"/>
  </plugins>

  <task id="sample" parser="lean" format="html" output="out/sample" langs="en-US,zh-CN">
    <input path="../math/primes-5000-5020/Solution.lean"/>
    <evaluators strategy="sequence">
      <evaluator ref="file_overview"/>
      <parallel policy="all">
        <evaluator ref="namespaces"/>
        <evaluator ref="proof_chain">
          <option name="roots" value="my_main_theorem"/>
          <option name="limit" value="8"/>
          <option name="unresolvedLimit" value="100"/>
        </evaluator>
      </parallel>
    </evaluators>
  </task>
</postprover>
```

### Runtime attributes

- `tmp-dir`: root for run workspaces. Required unless `--tmp-dir` is supplied.
- `locale-dir`: language pack directory. Defaults to `res/locale` next to the executable.
- `workers`: parser threads per task. Defaults to all hardware threads.
- `pack-size`: maximum size of one PPB pack. Defaults to 256 MiB.

### Plugins

`<plugin>` requires `id`, `type="parser|evaluator"` and `library`. A library name is resolved as a DLL/shared library; explicit paths and a `--plugin-dir` search path are supported. Plugin-level `<option>` entries become defaults; task-level evaluator options override them.

### Tasks and inputs

- `id`, `parser`: required.
- `output`: report file (JSON/Markdown) or report directory (HTML).
- `format`: `json`, `html`, `html`/`htm`, `markdown`/`md`.
- `stdout`: write the report to standard output when no output override is present.
- `lang` / `langs`: report language or languages; first is default.
- `<input path="...">`: file, directory or glob; directories recurse by default; `include` / `exclude` filter relative paths. Without filters, the parser's declared extensions are used.

Relative paths resolve against the configuration file directory.

### Evaluator tree

`<evaluators>` is an implicit root. `strategy="sequence|selector|parallel"` selects its type. Nested `<sequence>`, `<selector>` and `<parallel policy="all|any">` nodes are supported. Each `<evaluator ref="...">` is a leaf.

### Command-line options

- `-c, --config <file>`
- `-t, --task <id>` (repeatable)
- `-p, --plugin-dir <dir>` (repeatable)
- `-o, --output <file>` (single task only)
- `--output-dir <dir>`, `--format <fmt>`
- `--tmp-dir <dir>`, `--run-id <id>`, `--resume`, `--status`
- `--workers <n>`, `--pack-size <bytes>`
- `--stdout`, `-q/--quiet`, `-v/--verbose`
- `--list`, `-h/--help`, `--version`

## Report formats

### JSON and Markdown

JSON is the report tree itself (`name`, `title`, `content`, `children`). Markdown renders headings by tree depth and keeps content as-is. Hidden `_` nodes are omitted.

When multiple languages are configured, JSON and Markdown write one file per language, for example `sample.en-US.json` and `sample.zh-CN.json`.

### HTML

HTML writes a directory with `index.html`, one page per visible report node, `style.css`, optional graph scripts, and `code/` assets. Each page has a full table of contents, breadcrumbs, Home/Prev/Up/Next navigation, and a language selector when more than one language is configured.

Multi-language HTML is a single static site with in-place language switching.

## Internationalization

Language packs live in `res/locale/locale_<language>.ini`. They use INI sections and `key = value` entries. `%s`, `%d`, `%u` and `%f` are replaced by message arguments in order; `%%` is a literal percent sign. A missing key falls back to `en-US`, then to the key itself.

Evaluators write language-neutral message tokens such as:

```text
{{proof_chain.overview.declarations~12}}
```

The reporter expands them. The `~` separator is used because report content is Markdown and `|` is the table column separator.

Block-level Markdown markers (`\n`, `- `, `1. `, `## `, table `|`) must stay in the raw report content; language values should contain only inline text. Otherwise the Markdown block parser sees one paragraph before token expansion and tables/lists break.

The default language is `en-US`. `lang` selects one language; `langs` selects several, with the first as default. The static HTML embeds a small JavaScript translation framework with the same lookup, fallback, interpolation and inline-Markdown behaviour as the C++ implementation.

### Selecting languages

- A single-language task keeps its configured output paths.
- A multi-language task writes one JSON or Markdown file per language, with the language in the filename (`sample.en-US.json`, `sample.zh-CN.json`).
- Multi-language HTML is one static site. The selector sits at the right end of the top toolbar as a pill with a globe icon. Switching updates body text, page titles, navigation, the Sigma zoom and mode buttons, code and info panels, and the diameter control; internal links keep the current language.
- `<runtime locale-dir="..."/>` selects another language-pack directory. The default is `res/locale` next to the executable.

## Audit examples: vp-vnp (primary) and grh (secondary)

These numbers come from `postprover --config config/math.xml` and provide syntax-level evidence for review.

### vp-vnp (primary)

- 322 files, 1,015,528 tokens, 4,618 declarations; 0 parse errors and 0 warnings.
- Five configured roots in `Solution.lean` resolve to `Paper.thm_allfields`, `Paper.cor_allclasses`, `Paper.thm_approx` and `Paper.thm_main`. `Paper` contains 598 declarations.
- `Solution.separationClosure` closure: 3,648 declarations, 11,757 edges, depth 31, diameter 27. All five roots share `Paper.meixner_reciprocal` as their deepest declaration.
- The five root graphs are acyclic. Maximum in-degree is 62 (`Paper.exists_thinTrees`); maximum out-degree is 112 (`NS1.Tree.ofBits`).
- 16,495 unresolved references, 3,072 distinct names (`univ`, `ℕ`, `Finset.sum_congr`, `ℝ`).
- `Statement.lean` is definitions-only and imports Mathlib; `Solution.lean` and `Challenge.lean` both import it. `Challenge.lean` is the five-`sorry` comparator mirror and is excluded from analysis.

### grh (secondary)

- 794 files, 1,629,163 tokens, 10,390 declarations, 1,400 imports; 0 parse errors and 0 warnings.
- Five configured roots in `src/Main.lean` reduce to `New.grh` / `New.zeta_zeros_on_line`. Their dependency chain passes through `eventually_primeError_le_rpow` and `star_inequality`; this is the primary single point of failure.
- `riemannZeta_eq_zero_re` closure: 4,454 declarations, 13,589 edges, depth 35, diameter 20. `riemannHypothesis`: 4,453 declarations, depth 34, diameter 19.
- All five root graphs contain SCC cycles, while the vp-vnp root graphs are acyclic. All five diameter chains share `affineSpace` as their deepest declaration. Both are high-priority audit leads and may be name-resolution artifacts.
- 45,542 unresolved references, 12,847 distinct names (`mul_assoc`, `ℂ`, `mul_comm`, `ₗ`), mostly typeclass and algebra notation; maximum in-degree is 75 (`stdClassSum_period_eq_zero`), maximum out-degree is 147 (`ReadsAt.star`).
- `src/Statements.lean` is definitions-only and imports Mathlib; `New.Main` and `Challenge.lean` both import it. `Challenge.lean` is the five-`sorry` comparator mirror.

Keyword scan (`sorry`, `admit`, `axiom`, `native_decide`, `unsafe`, `opaque`): the only Lean `sorry` entries are the five intentional stubs in `Challenge.lean`; non-`Challenge` files contain three English-comment “admit” hits. Next verification steps are `#print axioms`, a kernel build, and manual review of `New.grh`, `Paper.thm_*`, `Paper.meixner_reciprocal`, the grh SCCs and `affineSpace`.

## Extending

### Parser plugins

Implement `Parser`, export `postprover_plugin_descriptor`, add a CMake plugin target, and declare the plugin as `type="parser"`. `Get_FileExtension()` supplies default input extensions. AST kind names are string conventions; renaming a kind requires checking every evaluator.

### Evaluator plugins

Implement `Evaluator`, export the descriptor, add a CMake target, and register it as `type="evaluator"`. Evaluators receive a transactional `ReportTree`, the parse store, an optional state store and checkpoint control, and a temporary directory. They may read source files for evidence.

Report text should be written as message tokens and paired with entries in `res/locale/locale_en-US.ini` and `locale_zh-CN.ini`; the two entries keep a new analysis dimension bilingual.

### Report content

Prefer the existing Markdown conventions (`code-file`, `sigma`, `diameter`). Extending the visual language itself means changing `src/core/report_writer.cpp`, which is the largest and most concentrated file in the project.

### Plugin ABI

The plugin entry point is a C function, but the interface uses C++ types (`std::string`, `std::vector`, virtual classes). Host and plugins must use compatible compilers and standard libraries and be rebuilt together. The current ABI version is 3.

## Usage and testing

```sh
build/bin/Release/postprover --config config/math.xml --task vp-vnp
ctest --test-dir build -C Release --output-on-failure
```

With a single-configuration generator the executable is `build/bin/postprover`; with a multi-configuration generator it is `build/bin/Release/postprover`. The unit tests cover the lexer, parser, PPB store, parse/report stores, checkpoints, configuration, translation and report rendering. CTest also runs an integration task over the bundled sample inputs.

## Build details

- Targets: `postprover_core`, `postprover_lean`, `postprover_lean_analysis`, `postprover`, parser/evaluator plugin modules, and `postprover_tests`.
- `POSTPROVER_BUILD_TESTS` defaults to `ON`.
- The `postprover` target copies `res/` next to the executable after building.
- `tools/ppb_reader` is a separate CMake project. It builds a strictly read-only FLTK workspace viewer.

```sh
cmake -S tools/ppb_reader -B build-ppb-reader
cmake --build build-ppb-reader --config Release
```

