#pragma once

// Renders a ReportTree as JSON (the tree itself), single-page HTML or Markdown.
// The report tree is the single source of truth: HTML and Markdown are plain
// projections of { name, title, content, children }.

#include <filesystem>
#include <string>

#include "postprover/report_tree.h"
#include "postprover/translation.h"

namespace postprover {

enum class ReportFormat { Json, Html, Markdown };

struct ReportRenderOptions {
  // When set, `{{key~arg}}` message tokens in titles/content are expanded and
  // the HTML exporter embeds every language dictionary so the static page can
  // switch languages in place.  JSON / Markdown use `language` for expansion.
  const TranslationSet* translations = nullptr;
  // Empty means translations->Get_DefaultLanguage().
  std::string language;
};

// Accepts "json", "html" and the alias "htm", "markdown" and the alias "md";
// case insensitive.
bool ConvertFrom_ReportFormat(const std::string& name, ReportFormat& out);
const char* Get_ReportFormatName(ReportFormat format);
const char* Get_ReportExtension(ReportFormat format);  // ".json", ".html", ".md"

std::string Render_Report(const ReportTree& tree, ReportFormat format,
                          const ReportRenderOptions& options = {});

// Multi-page HTML: the tree becomes a directory with index.html, one page per
// node and a shared style.css.  Every page carries the full table of contents
// plus Home / Prev / Up / Next navigation.  Purely structural: no node names
// are special cased.
//
// When `assetDirectory` contains `graphology.umd.min.js` and `sigma.min.js`,
// they are copied next to the pages and every page loads them, so ```sigma
// fences render as interactive dependency graphs.
bool Write_HtmlReport(const ReportTree& tree, const std::filesystem::path& directory,
                      std::string& error, const std::filesystem::path& assetDirectory = {},
                      const ReportRenderOptions& options = {});

bool Write_ReportFile(const std::filesystem::path& path, const std::string& text,
                      std::string& error);

}  // namespace postprover
