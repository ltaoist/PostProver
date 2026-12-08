# PostProver

PostProver 是一个面向 Lean 4 证明的 C++17 静态分析与审计工具。它把 Lean 源码解析为语言中立的 AST，在其上运行可插拔的评估器，并渲染结构化报告。它最核心的目标是形式化项目 **vp-vnp**，**grh** 作为第二个目标。报告为证伪打包审计证据。

## 功能

- 自研 Lean 4 词法分析器与递归下降语法分析器，构建可供下游评估器遍历与查询的结构化 AST。
- 动态加载的评估器插件。内置集合覆盖文件概览、命名空间聚合与证明依赖链分析（根定理、未解析引用、依赖图、直径链路、按需加载的源码证据）。
- 不可变对象存储，支持确定性寻址、CRC32c 校验、崩溃恢复与断点续跑。
- JSON、Markdown 与多页静态 HTML 报告。HTML 包含目录、面包屑、页面导航、按需加载的代码面板与交互式 Sigma / Graphology 依赖图。
- 中英文报告。多语言 HTML 是单一静态站点，在页面内即时切换语言，可直接从文件系统打开。
- CMake 构建；核心库与插件依赖 C++ 标准库。

## 环境要求

- CMake 3.20 或更新版本。
- 支持 C++17 的编译器。当前主要验证环境是 Windows 与 MSVC。
- 可选的 `ppb_reader` 工具使用 FLTK，由它自己的 CMake 工程获取。

## 构建

```sh
cmake -S . -B build
cmake --build build --config Release --parallel
```

使用单配置生成器时，可执行文件位于 `build/bin/postprover`；使用多配置生成器（Visual Studio、Xcode）时位于 `build/bin/Release/postprover`。解析器与评估器插件与可执行文件写在一起。

## 使用

```sh
build/bin/Release/postprover --config config/math.xml --task vp-vnp
```

仓库当前包含 `config/math.xml`，其中定义了 vp-vnp 与 grh 任务。`--list` 用于列出插件与任务，`--output-dir` / `--format` 覆盖报告输出位置，`--resume` 继续未完成的运行，`--status` 配合 `--run-id` 查看运行状态。

报告可写为 JSON、Markdown 或 HTML。任务可以用 `lang="en-US"` 选择一种语言，或用 `langs="en-US,zh-CN"` 选择多种语言；第一种是默认语言。多语言 HTML 保持单一静态站点，并在顶部工具栏加入语言选择器。JSON 与 Markdown 为每种语言各写一个文件。

完整配置参考、存储布局、报告约定、语言包、审计结果与插件 ABI 见 [DOCS.zh.md](DOCS.zh.md)。

## 测试

```sh
ctest --test-dir build -C Release --output-on-failure
```

单元测试覆盖词法分析器、语法分析器、PPB 存储、解析/报告存储、检查点、配置、翻译与报告渲染。CTest 还会使用仓库自带的示例输入运行一个集成任务。

## 项目结构

当前仓库结构如下：

```text
include/postprover/   公共接口与数据模型
src/core/             运行时、对象/解析/报告存储、翻译、报告器
src/lean/             Lean 词法与语法分析
src/evaluators/       file_overview、namespaces、proof_chain
res/locale/           en-US 与 zh-CN INI 语言包
tools/ppb_reader/     可选的只读工作区查看器
config/ tests/
```

## 文档

- [DOCS.zh.md](DOCS.zh.md) — 架构、配置、存储、报告约定、审计结果与插件 ABI。
- [DOCS.md](DOCS.md) — 英文版文档。
- [README.md](README.md) — 英文版概览。
