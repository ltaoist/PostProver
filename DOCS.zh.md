# PostProver 文档

本文档说明 PostProver 的设计、存储模型、配置、报告约定与扩展点。简短概览见 [README.zh.md](README.zh.md)。

## 设计目标

PostProver 面向 Lean 4 证明的生成后、复核前审计。它最核心的目标是形式化项目 **vp-vnp**；**grh** 作为第二个目标，用来在更大规模上检验同一套流程。工具为证伪提供证据：

- 证明的信任集中在哪里；
- 哪些依赖边可疑或成环；
- 哪些名字未解析；
- 被分析的源码中是否出现 `sorry` 或 `axiom`；
- 报告覆盖的是哪一个形式化命题。

报告是供人工或内核运行使用的证据包。

## 当前能力

- Lean 源码的语法级解析，产出可寻址的 AST。
- 带提交日志的不可变对象存储、崩溃恢复与断点续跑。
- 事务化报告树，支持 JSON、Markdown 与多页 HTML 输出。
- 中英文报告：配置选择语言，静态 HTML 内即时切换。
- 三个内置评估器：文件概览、命名空间与证明依赖链。
- 只读工作区查看器。
- 单元测试，以及基于仓库示例输入的集成测试。

## 仓库结构

当前仓库结构如下：

| 路径 | 内容 |
| --- | --- |
| `include/postprover/` | `Parser` / `Evaluator` 接口、AST、`Value`、PPB、`ReportTree`、插件描述符 |
| `src/core/` | 配置与插件加载、输入展开、线程池解析、评估器编排、报告输出、断点续跑 |
| `src/core/ppb.cpp` | 不可变包存储、对象寻址、校验和、分块与崩溃恢复 |
| `src/core/parse_store.cpp` | AST 提交日志、冻结清单与按提交位点恢复 |
| `src/core/report_store.cpp` | 报告树的写时复制持久化与提交日志 |
| `src/core/translation.cpp` | INI 语言包、消息 token、插值与回退 |
| `src/lean/` | 词法分析器、语法分析器与解析插件入口 |
| `src/evaluators/` | 三个评估器插件与共享分析索引 |
| `tools/ppb_reader/` | FLTK 工作区查看器 |
| `res/` | Sigma 与 Graphology 脚本，以及 `locale/` 语言包 |
| `config/` | 任务配置 |
| `math/` | Lean 项目输入（vp-vnp、grh-compact、primes、pythagoras） |
| `tests/` | 单元测试与测试框架 |

## 流水线

![PostProver 架构](docs/arch_zh.png)

```text
Lean 源码 -> 解析器 -> 评估器插件 -> 报告树 -> JSON / Markdown / HTML
```

### 解析器

解析器是自研的 Lean 4 词法分析器与递归下降语法分析器，产出语言中立的命令、项与策略树。

- 词法分析器处理标识符、数字、字符串、字符、文档注释、转义标识符、插值字符串与原始字符串。
- 语法分析器覆盖 `import`、`namespace`、`section`、`open`、`variable`、`universe`、`attribute`、`mutual`，以及 `def`、`theorem`、`lemma`、`example`、`abbrev`、`opaque`、`axiom`、`constant`、`instance`、`inductive`、`structure`、`class` 等声明；`syntax`、`notation`、`macro`、`macro_rules`、`elab` 等命令按其结构记录。
- 项与策略成为节点（策略序列、分组、列表、聚焦块等）。`sorry` 节点会被表示，并可被评估器识别。

这一层产出源码的结构化表示。宏展开与 elaboration 由 Lean 或其他工具完成。

### 评估器

评估器是插件。运行时从配置加载它们，在 AST 与源文件上调用，并为每个评估器提供事务化报告子树。

内置评估器：

- `file_overview`：逐文件统计 token、诊断、导入、命名空间、声明与声明种类。
- `namespaces`：按 Lean `namespace` 聚合声明。
- `proof_chain`：项目级声明索引；证明体中的引用；配置指定或自动识别的根定理；未解析名称；依赖图；直径链路；按需加载的源码证据。

评估器按行为树组合：

- `sequence`：按顺序运行，首次失败即停；
- `selector`：按顺序运行，首次成功即停；
- `parallel policy="all|any"`：运行所有子节点，按策略判定成功。

每个评估器可以有自己的选项、状态存储与检查点。新增一个分析维度通常意味着新增插件与配置条目。

### 报告器

报告器把报告树渲染为 JSON、Markdown 或多页静态 HTML 站点。

报告节点包含 `name`、`title`、`content`（Markdown）与子节点。可见节点生成页面；名称以下划线开头的隐藏数据节点为 HTML 导出器承载数据。报告内容可以使用三种约定：

- `code-file`：内联源码证据；HTML 导出器将其转换为按需加载的 `code/<id>.js` 资源。
- `sigma`：交互式依赖图的 JSON 数据，由 Sigma 与 Graphology 渲染。
- `diameter`：直径链路控件的 JSON 数据。

## 存储与可靠性

### PPB 对象存储

解析树只序列化一次，追加到不可变 PPB 包文件。对象通过 `ObjectId`（包编号 + 字节偏移）寻址。包编号单调递增，因此相同输入产生相同布局。

- 记录带 CRC32c 校验。
- 大于一个包的对象拆分为头记录与分块记录；分块可以位于不同包。
- 读取按需进行。

### 运行工作区

任务运行在配置的临时目录下使用一个工作区：

- `run.state`、`run.lock`、`config.snapshot`：运行状态、独占锁与配置快照。
- `parse/`：`packs/`、`parsing.log`、`manifest.bin`。
- `report/`：`packs/`、`report.log`、`manifest.bin`。
- `eval/<evaluator-id>/`：评估器状态包与检查点。

解析、报告与评估器状态使用带提交范围的追加日志。崩溃后，未完成记录在最后一个有效提交处截断。冻结后的存储拒绝后续写入。`--resume` 可以复用已完成的解析、跳过已提交的评估器，并恢复评估器检查点。运行锁防止两个进程同时写入同一工作区。

## 配置参考

任务由 XML 描述。下面是一个最小任务示例；`config/math.xml` 包含真实的 vp-vnp 与 grh 任务。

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

### 运行时属性

- `tmp-dir`：运行工作区根目录。除非通过 `--tmp-dir` 提供，否则为必填。
- `locale-dir`：语言包目录。默认为可执行文件旁的 `res/locale`。
- `workers`：每个任务的解析线程数。默认为全部硬件线程。
- `pack-size`：单个 PPB 包的最大大小。默认 256 MiB。

### 插件

`<plugin>` 需要 `id`、`type="parser|evaluator"` 与 `library`。库名按 DLL / 共享库解析；支持显式路径与 `--plugin-dir` 搜索路径。插件级 `<option>` 条目成为默认值；任务级评估器选项覆盖它们。

### 任务与输入

- `id`、`parser`：必填。
- `output`：报告文件（JSON / Markdown）或报告目录（HTML）。
- `format`：`json`、`html`、`html`/`htm`、`markdown`/`md`。
- `stdout`：没有输出覆盖项时，把报告写入标准输出。
- `lang` / `langs`：报告语言；第一种是默认语言。
- `<input path="...">`：文件、目录或 glob；目录默认递归；`include` / `exclude` 过滤相对路径。没有过滤器时，使用解析器声明的扩展名。

相对路径按配置文件所在目录解析。

### 评估器树

`<evaluators>` 是隐式根。`strategy="sequence|selector|parallel"` 选择其类型。支持嵌套 `<sequence>`、`<selector>` 与 `<parallel policy="all|any">` 节点。每个 `<evaluator ref="...">` 是叶子。

### 命令行选项

- `-c, --config <file>`
- `-t, --task <id>`（可重复）
- `-p, --plugin-dir <dir>`（可重复）
- `-o, --output <file>`（仅单任务）
- `--output-dir <dir>`、`--format <fmt>`
- `--tmp-dir <dir>`、`--run-id <id>`、`--resume`、`--status`
- `--workers <n>`、`--pack-size <bytes>`
- `--stdout`、`-q/--quiet`、`-v/--verbose`
- `--list`、`-h/--help`、`--version`

## 报告格式

### JSON 与 Markdown

JSON 就是报告树本身（`name`、`title`、`content`、`children`）。Markdown 按树深度渲染标题，内容保持原样。隐藏的 `_` 节点会被省略。

配置多种语言时，JSON 与 Markdown 为每种语言各写一个文件，例如 `sample.en-US.json` 与 `sample.zh-CN.json`。

### HTML

HTML 写一个目录，包含 `index.html`、每个可见报告节点一页、`style.css`、可选的图脚本与 `code/` 资源。每个页面都有完整目录、面包屑、Home/Prev/Up/Next 导航，配置多种语言时还有语言选择器。

多语言 HTML 是单一静态站点，在页面内即时切换语言。

## 国际化

语言包位于 `res/locale/locale_<language>.ini`。它们使用 INI 分节与 `key = value` 条目。`%s`、`%d`、`%u`、`%f` 按顺序替换为消息参数；`%%` 表示字面百分号。缺失的键先回退到 `en-US`，再回退到键名本身。

评估器写语言中立的 token，例如：

```text
{{proof_chain.overview.declarations~12}}
```

报告器展开它们。使用 `~` 分隔符，是因为报告内容是 Markdown，而 `|` 是表格列分隔符。

Markdown 块级标记（`\n`、`- `、`1. `、`## `、表格 `|`）必须留在原始报告内容中；语言值只包含行内文本。否则 Markdown 块解析器在 token 展开前把内容视为一个段落，表格与列表会断裂。

默认语言是 `en-US`。`lang` 选择一种语言；`langs` 选择多种语言，第一种是默认语言。静态 HTML 内嵌一个轻量 JavaScript 翻译框架，其查找、回退、插值与行内 Markdown 行为与 C++ 实现一致。

### 选择语言

- 单语言任务保持配置的输出路径。
- 多语言任务为每种语言各写一个 JSON 或 Markdown 文件，文件名带语言（`sample.en-US.json`、`sample.zh-CN.json`）。
- 多语言 HTML 是单一站点。选择器位于顶部工具栏右端，为带地球图标的胶囊样式。切换时更新正文、页面标题、导航、Sigma 缩放与模式按钮、代码与信息面板，以及直径控件；站内链接保留当前语言。
- `<runtime locale-dir="..."/>` 选择另一个语言包目录。默认是可执行文件旁的 `res/locale`。

## 审计示例：vp-vnp（核心）与 grh（次要）

这些数字来自 `postprover --config config/math.xml`，为复核提供语法级证据。

### vp-vnp（核心）

- 322 个文件、1,015,528 个 token、4,618 个声明；0 个解析错误、0 个警告。
- `Solution.lean` 中五个配置的根定理落到 `Paper.thm_allfields`、`Paper.cor_allclasses`、`Paper.thm_approx` 与 `Paper.thm_main`。`Paper` 包含 598 个声明。
- `Solution.separationClosure` 闭包：3,648 个声明、11,757 条边、深度 31、直径 27。五个根定理都以 `Paper.meixner_reciprocal` 为最深声明。
- 五个根图无环。最大入度为 62（`Paper.exists_thinTrees`）；最大出度为 112（`NS1.Tree.ofBits`）。
- 16,495 个未解析引用，3,072 个不同名字（`univ`、`ℕ`、`Finset.sum_congr`、`ℝ`）。
- `Statement.lean` 只含定义并导入 Mathlib；`Solution.lean` 与 `Challenge.lean` 都导入它。`Challenge.lean` 是包含五个 `sorry` 的 comparator 镜像，分析时被排除。

### grh（次要）

- 794 个文件、1,629,163 个 token、10,390 个声明、1,400 条导入；0 个解析错误、0 个警告。
- `src/Main.lean` 中五个配置的根定理收敛到 `New.grh` / `New.zeta_zeros_on_line`。它们的依赖链经过 `eventually_primeError_le_rpow` 与 `star_inequality`；这是首要的单点失效入口。
- `riemannZeta_eq_zero_re` 闭包：4,454 个声明、13,589 条边、深度 35、直径 20。`riemannHypothesis`：4,453 个声明、深度 34、直径 19。
- 五个根图都包含 SCC 环，而 vp-vnp 的根图无环。五个直径链路都以 `affineSpace` 为最深声明。两者都是高优先级审计线索，也可能是名称解析造成的假象。
- 45,542 个未解析引用，12,847 个不同名字（`mul_assoc`、`ℂ`、`mul_comm`、`ₗ`），主要是类型类与代数记号；最大入度为 75（`stdClassSum_period_eq_zero`），最大出度为 147（`ReadsAt.star`）。
- `src/Statements.lean` 只含定义并导入 Mathlib；`New.Main` 与 `Challenge.lean` 都导入它。`Challenge.lean` 是包含五个 `sorry` 的 comparator 镜像。

关键词扫描（`sorry`、`admit`、`axiom`、`native_decide`、`unsafe`、`opaque`）：Lean `sorry` 只出现在 `Challenge.lean` 的五个有意桩中；非 `Challenge` 文件包含三处英文注释 “admit”。后续验证步骤是运行 `#print axioms`、内核构建，并对 `New.grh`、`Paper.thm_*`、`Paper.meixner_reciprocal`、grh 的 SCC 与 `affineSpace` 做人工复核。

## 扩展

### 解析器插件

实现 `Parser`，导出 `postprover_plugin_descriptor`，新增 CMake 插件目标，并在配置中声明为 `type="parser"`。`Get_FileExtension()` 提供默认输入扩展名。AST kind 名称是字符串约定；重命名 kind 需要检查所有评估器。

### 评估器插件

实现 `Evaluator`，导出描述符，新增 CMake 目标，并注册为 `type="evaluator"`。评估器获得事务化 `ReportTree`、解析存储、可选的状态存储与检查点控制，以及临时目录。它们可以读取源文件作为证据。

报告文本应写成消息 token，并在 `res/locale/locale_en-US.ini` 与 `locale_zh-CN.ini` 中提供对应条目；两个条目让新的分析维度保持双语。

### 报告内容

优先使用现有 Markdown 约定（`code-file`、`sigma`、`diameter`）。扩展视觉语言本身意味着修改 `src/core/report_writer.cpp`，它是项目中体量最大、最集中的文件。

### 插件 ABI

插件入口是 C 函数，但接口使用 C++ 类型（`std::string`、`std::vector`、虚类）。主程序与插件必须使用兼容的编译器与标准库，并同步重建。当前 ABI 版本为 3。

## 使用与测试

```sh
build/bin/Release/postprover --config config/math.xml --task vp-vnp
ctest --test-dir build -C Release --output-on-failure
```

单配置生成器下可执行文件是 `build/bin/postprover`；多配置生成器下是 `build/bin/Release/postprover`。单元测试覆盖词法分析器、语法分析器、PPB 存储、解析/报告存储、检查点、配置、翻译与报告渲染。CTest 还会使用仓库自带的示例输入运行一个集成任务。

## 构建细节

- 目标：`postprover_core`、`postprover_lean`、`postprover_lean_analysis`、`postprover`、解析器/评估器插件模块与 `postprover_tests`。
- `POSTPROVER_BUILD_TESTS` 默认 `ON`。
- `postprover` 目标在构建后把 `res/` 复制到可执行文件旁。
- `tools/ppb_reader` 是独立的 CMake 工程。它构建一个严格只读的 FLTK 工作区查看器。

```sh
cmake -S tools/ppb_reader -B build-ppb-reader
cmake --build build-ppb-reader --config Release
```
