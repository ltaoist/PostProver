#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Browser.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_File_Chooser.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Tabs.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Display.H>
#include <FL/Fl_Tile.H>
#include <FL/Fl_Tree.H>
#include <FL/fl_ask.H>
#include <FL/fl_draw.H>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "postprover/ast_view.h"
#include "postprover/ppb.h"
#include "reader_model.h"

namespace pr = ppb_reader;

namespace {

constexpr int kWindowWidth = 1380;
constexpr int kWindowHeight = 830;

struct App {
  Fl_Double_Window* window = nullptr;
  Fl_Input* root_input = nullptr;
  Fl_Browser* run_browser = nullptr;

  Fl_Tabs* tabs = nullptr;
  Fl_Text_Buffer* overview_buffer = nullptr;

  Fl_Box* files_info = nullptr;
  Fl_Browser* files = nullptr;
  Fl_Text_Buffer* file_detail_buffer = nullptr;

  Fl_Box* packs_info = nullptr;
  Fl_Browser* packs = nullptr;
  Fl_Box* records_info = nullptr;
  Fl_Browser* records = nullptr;

  Fl_Choice* ast_choice = nullptr;
  Fl_Tree* ast_tree = nullptr;
  Fl_Text_Buffer* ast_detail_buffer = nullptr;
  Fl_Group* ast_group = nullptr;

  Fl_Choice* raw_choice = nullptr;
  Fl_Text_Buffer* raw_buffer = nullptr;
  Fl_Group* raw_group = nullptr;

  Fl_Box* status = nullptr;

  std::filesystem::path root;
  std::vector<pr::RunSummary> runs;
  pr::RunDetail detail;
  bool detail_loaded = false;
  int loaded_run = -1;

  std::unique_ptr<postprover::PPBStore> ast_store;
  std::map<Fl_Tree_Item*, postprover::ObjectId> ast_ids;
  std::set<Fl_Tree_Item*> ast_populated;
  std::vector<int> ast_record_indices;

  int selected_file = -1;
  int selected_pack = -1;
  int selected_record = -1;

  std::string record_hex;
  std::string record_hex_title;
  std::string ast_path;
};

const char* StatusName(postprover::ParseStatus status) {
  switch (status) {
    case postprover::ParseStatus::Ok: return "ok";
    case postprover::ParseStatus::Failed: return "failed";
    case postprover::ParseStatus::Skipped: return "skipped";
  }
  return "unknown";
}

void SetStatus(App& app, const std::string& message, bool error = false) {
  if (app.status == nullptr) return;
  app.status->label(message.c_str());
  app.status->labelcolor(error ? FL_RED : FL_BLACK);
  app.status->redraw();
}

void SetText(Fl_Text_Buffer* buffer, const std::string& text) {
  if (buffer != nullptr) buffer->text(text.c_str());
}

std::string RunLine(const pr::RunSummary& run) {
  std::ostringstream line;
  line << run.name << "  ";
  if (run.hasRunState) {
    line << run.runState.status << "  attempt=" << run.runState.attempt;
  } else {
    line << "(no run.state)";
  }
  line << "  packs=" << run.parsePackCount << " (" << pr::FormatBytes(run.parsePackBytes) << ")";
  line << "  evals=" << run.evalCount;
  if (run.hasManifest) line << "  manifest";
  else if (run.hasParsingLog) line << "  log-only";
  return line.str();
}

std::string FileLine(const postprover::ParseRecord& record) {
  std::ostringstream line;
  line << "[" << StatusName(record.status) << "]"
       << "  tok=" << record.tokenCount << "  E=" << record.errorCount
       << " W=" << record.warningCount << "  root=" << pr::FormatObjectId(record.root)
       << "  ext=" << record.extents.size() << "  " << record.path;
  return line.str();
}

std::string PackLine(const pr::PackInfo& pack) {
  std::ostringstream line;
  line << "p-" << pack.declaredPackId << "  " << pr::FormatBytes(pack.fileSize) << " / "
       << pr::FormatBytes(pack.maxSize) << "  records=" << pack.records.size()
       << "  ast=" << pack.astRecords << " blob=" << pack.blobRecords;
  if (pack.reportRecords != 0) line << " report=" << pack.reportRecords;
  if (pack.chunkedHeaders != 0 || pack.chunkParts != 0) {
    line << " chunk=" << pack.chunkedHeaders << "/" << pack.chunkParts;
  }
  line << "  sealed=" << (pack.sealed ? "yes" : "no");
  if (!pack.headerOk) line << "  (bad header)";
  return line.str();
}

std::string RecordLine(const pr::RecordEntry& record) {
  std::ostringstream line;
  line << " off=" << record.offset << "  " << pr::RecordTypeName(record.type)
       << "  payload=" << record.payloadSize << "  refs=" << record.refCount
       << "  total=" << record.totalSize;
  if ((record.flags & postprover::PPBRecordFlag::ChunkedHeader) != 0) line << "  chunked-head";
  if ((record.flags & postprover::PPBRecordFlag::ChunkPart) != 0) line << "  chunk-part";
  return line.str();
}

std::string NodeLabel(const postprover::AstNodeView& view) {
  if (!view.Test_Readable()) {
    return std::string("! unreadable: ") + view.Get_LoadError();
  }
  std::string label = view.Get_Kind();
  const std::string role = view.Get_Role();
  if (!role.empty()) label += " (" + role + ")";
  const std::string text = pr::OneLine(view.Get_Text(), 42);
  if (!text.empty()) label += "  \"" + text + "\"";
  const postprover::SourceSpan span = view.Get_Span();
  label += "  [" + std::to_string(span.begin.line) + ":" + std::to_string(span.begin.column) + "]";
  return label;
}

// Fl_Choice/Fl_Menu consumes backslashes as escapes and splits at '/', so a
// Windows path would be mangled.  Escape both separators before adding it.
std::string EscapeMenuLabel(const std::string& text) {
  std::string out;
  out.reserve(text.size() + 8);
  for (char c : text) {
    if (c == '\\' || c == '/') out.push_back('\\');
    out.push_back(c);
  }
  return out;
}

void ClearWorkspaceView(App& app);

void ClearAst(App& app) {
  if (app.ast_tree != nullptr) app.ast_tree->clear();
  app.ast_ids.clear();
  app.ast_populated.clear();
  app.ast_store.reset();
  app.ast_path.clear();
  if (app.ast_choice != nullptr) app.ast_choice->tooltip(nullptr);
  SetText(app.ast_detail_buffer, "");
}

void FillOverview(App& app) {
  if (!app.detail_loaded) return;
  const pr::RunDetail& detail = app.detail;
  const pr::RunSummary& summary = detail.summary;
  std::ostringstream out;
  out << "READ-ONLY VIEW  —  no file in this workspace is created, truncated or modified.\n\n";
  out << "workspace : " << summary.workspace.u8string() << "\n";
  out << "run.state : ";
  if (summary.hasRunState) {
    out << "PPRS v1  attempt=" << summary.runState.attempt << "  status="
        << summary.runState.status << "\n";
    out << "  run id  : " << summary.runState.runId << "\n";
    out << "  task id : " << summary.runState.taskId << "\n";
    out << "  raw size: " << pr::FormatBytes(detail.runStateRaw.size()) << "\n";
  } else {
    out << "missing (" << summary.runStateError << ")\n";
  }

  out << "\nparse/\n";
  out << "  manifest.bin : ";
  if (summary.hasManifest) {
    out << pr::FormatBytes(summary.manifestSize) << ", " << detail.manifestRecordCount
        << " record(s), " << (detail.manifestValid ? "CRC ok" : "INVALID: " + detail.manifestError)
        << "\n";
  } else {
    out << "absent\n";
  }
  out << "  parsing.log  : ";
  if (detail.logInfo.exists) {
    out << pr::FormatBytes(detail.logInfo.fileSize) << ", " << detail.logInfo.recordCount
        << " valid record(s), " << pr::FormatBytes(detail.logInfo.validSize);
    if (detail.logInfo.truncated) {
      out << ", TRUNCATED";
      if (!detail.logInfo.error.empty()) out << " (" << detail.logInfo.error << ")";
    } else {
      out << ", tail ok";
    }
    out << "\n";
  } else {
    out << "absent\n";
  }

  std::uint64_t packBytes = 0;
  std::uint64_t packRecords = 0;
  std::uint64_t sealed = 0;
  for (const auto& pack : detail.parsePacks) {
    packBytes += pack.fileSize;
    packRecords += pack.records.size();
    if (pack.sealed) sealed += 1;
  }
  out << "  packs        : " << detail.parsePacks.size() << " file(s), "
      << pr::FormatBytes(packBytes) << ", " << packRecords << " record(s), " << sealed
      << " sealed\n";
  out << "record source  : " << detail.recordSource << "\n";

  out << "\nfiles         : " << detail.fileCount << " total, " << detail.okCount << " ok, "
      << detail.failedCount << " failed, " << detail.skippedCount << " skipped\n";
  out << "tokens        : " << detail.totalTokens << "   errors=" << detail.totalErrors
      << "   warnings=" << detail.totalWarnings << "\n";

  out << "\nconfig.snapshot : ";
  if (detail.hasConfigSnapshot) {
    out << pr::FormatBytes(detail.configSnapshotSize) << " (see Raw tab)\n";
  } else {
    out << "absent\n";
  }

  out << "\neval/\n";
  if (detail.evals.empty()) {
    out << "  (none)\n";
  }
  for (const auto& eval : detail.evals) {
    out << "  " << eval.id << " : ";
    if (eval.hasStateDir) {
      out << "state " << eval.statePackCount << " pack(s) / " << pr::FormatBytes(eval.stateBytes)
          << " / " << eval.stateRecordCount << " record(s)";
    } else {
      out << "no state dir";
    }
    if (eval.checkpoint.exists) {
      out << ", checkpoint " << pr::FormatBytes(eval.checkpoint.fileSize)
          << (eval.checkpoint.valid ? " valid" : " INVALID");
      if (eval.checkpoint.valid) {
        out << " cursor=" << eval.checkpoint.cursor << " root="
            << pr::FormatObjectId(eval.checkpoint.stateRoot);
        if (!eval.checkpoint.metadata.empty()) {
          out << " metadata=" << pr::OneLine(eval.checkpoint.metadata, 60);
        }
      } else if (!eval.checkpoint.error.empty()) {
        out << " (" << eval.checkpoint.error << ")";
      }
    } else {
      out << ", no checkpoint";
    }
    out << "\n";
  }

  std::string text = out.str();
  app.overview_buffer->text(text.c_str());
}

void FillFiles(App& app) {
  app.files->clear();
  app.selected_file = -1;
  SetText(app.file_detail_buffer, "");
  if (!app.detail_loaded) {
    app.files_info->label("no workspace loaded");
    return;
  }
  std::string info = "source: " + app.detail.recordSource + "   records: " +
                     std::to_string(app.detail.records.size()) +
                     "   (double-click a row to open its AST)";
  app.files_info->label(info.c_str());
  for (const auto& record : app.detail.records) {
    app.files->add(FileLine(record).c_str());
  }
}

void ShowFileDetail(App& app, int index) {
  if (!app.detail_loaded || index < 0 || index >= static_cast<int>(app.detail.records.size())) {
    SetText(app.file_detail_buffer, "");
    return;
  }
  const auto& record = app.detail.records[index];
  std::ostringstream out;
  out << "path      : " << record.path << "\n";
  out << "status    : " << StatusName(record.status) << "\n";
  out << "tokens    : " << record.tokenCount << "\n";
  out << "errors    : " << record.errorCount << "   warnings: " << record.warningCount << "\n";
  out << "fingerprint: 0x" << std::hex << record.fingerprint << std::dec << "\n";
  out << "root      : " << pr::FormatObjectId(record.root);
  if (record.root.Test_Valid()) out << "   (" << record.root.ConvertTo_String() << ")";
  out << "\n";
  out << "extents   : " << record.extents.size() << "\n";
  for (const auto& extent : record.extents) {
    out << "  pack " << extent.packId << " -> committed end offset " << extent.endOffset << "\n";
  }
  std::string text = out.str();
  app.file_detail_buffer->text(text.c_str());
}

void FillPacks(App& app) {
  app.packs->clear();
  app.records->clear();
  app.selected_pack = -1;
  app.selected_record = -1;
  app.records_info->label("");
  if (!app.detail_loaded) {
    app.packs_info->label("no workspace loaded");
    return;
  }
  std::string info = "parse packs: " + std::to_string(app.detail.parsePacks.size()) +
                     "   (select a pack to list its records)";
  app.packs_info->label(info.c_str());
  for (const auto& pack : app.detail.parsePacks) {
    app.packs->add(PackLine(pack).c_str());
  }
  app.records_info->label("select a pack to list its records");
}

void FillRecords(App& app, int packIndex) {
  app.records->clear();
  app.selected_record = -1;
  if (!app.detail_loaded || packIndex < 0 ||
      packIndex >= static_cast<int>(app.detail.parsePacks.size())) {
    app.records_info->label("no pack selected");
    return;
  }
  const auto& pack = app.detail.parsePacks[packIndex];
  const std::size_t maxRows = 50000;
  const std::size_t shown = std::min(pack.records.size(), maxRows);
  std::ostringstream info;
  info << pack.path.filename().u8string() << "  records=" << pack.records.size();
  if (shown < pack.records.size()) {
    info << "  (showing first " << shown << ")";
  }
  info << "  sealed=" << (pack.sealed ? "yes" : "no");
  if (!pack.headerOk) info << "  BAD HEADER (" << pack.error << ")";
  if (pack.sealed && !pack.trailerCrcOk) info << "  BAD TRAILER CRC";
  if (!pack.trailingError.empty()) info << "  SCAN STOPPED: " << pack.trailingError;
  std::string label = info.str();
  app.records_info->label(label.c_str());
  app.records_info->redraw();

  for (std::size_t i = 0; i < shown; ++i) {
    app.records->add(RecordLine(pack.records[i]).c_str());
  }
}

void LoadRecordHex(App& app) {
  if (!app.detail_loaded || app.selected_pack < 0 || app.selected_record < 0) return;
  const auto& pack = app.detail.parsePacks[app.selected_pack];
  if (app.selected_record >= static_cast<int>(pack.records.size())) return;
  const auto& record = pack.records[app.selected_record];

  std::string bytes;
  std::string error;
  bool crcOk = false;
  if (!pr::ReadRecordBytes(pack, record, bytes, crcOk, error)) {
    SetStatus(app, "record read failed: " + error, true);
    return;
  }
  const std::size_t kMaxDisplay = 256 * 1024;
  std::string shown = bytes;
  bool clipped = false;
  if (shown.size() > kMaxDisplay) {
    shown.resize(kMaxDisplay);
    clipped = true;
  }
  app.record_hex = pr::HexDump(shown, record.offset);
  if (clipped) {
    app.record_hex += "\n[display truncated to " + pr::FormatBytes(kMaxDisplay) + "]\n";
  }
  std::ostringstream title;
  title << pack.path.filename().u8string() << "  off=" << record.offset << "  "
        << pr::RecordTypeName(record.type) << "  " << pr::FormatBytes(record.totalSize)
        << "  crc=" << (crcOk ? "ok" : "MISMATCH");
  app.record_hex_title = title.str();

  app.raw_choice->value(4);
  app.raw_buffer->text(app.record_hex.c_str());
  SetStatus(app, app.record_hex_title);
}

void RefreshRaw(App& app, int source) {
  std::string text;
  std::string title;
  if (source == 0) {
    text = app.detail.runStateRaw;
    title = "run.state";
  } else if (source == 1) {
    text = app.detail.configSnapshot;
    title = "config.snapshot";
  } else if (source == 2) {
    const auto path = app.detail.summary.workspace / "parse" / "manifest.bin";
    std::string bytes;
    std::string error;
    if (pr::ReadFileBytes(path, bytes, error, 1024 * 1024)) {
      text = pr::HexDump(bytes);
      title = "manifest.bin (hex, first 1 MiB)";
    } else {
      text = error;
      title = "manifest.bin";
    }
  } else if (source == 3) {
    const auto path = app.detail.summary.workspace / "parse" / "parsing.log";
    std::string bytes;
    std::string error;
    if (pr::ReadFileBytes(path, bytes, error, 1024 * 1024)) {
      text = pr::HexDump(bytes);
      title = "parsing.log (hex, first 1 MiB)";
    } else {
      text = error;
      title = "parsing.log";
    }
  } else {
    text = app.record_hex.empty() ? "(select a pack record and double-click it)" : app.record_hex;
    title = app.record_hex_title;
  }
  app.raw_buffer->text(text.c_str());
  SetStatus(app, title);
}

void ShowAstDetail(App& app, const postprover::ObjectId& id) {
  if (!app.ast_store) {
    SetText(app.ast_detail_buffer, "no parse store open");
    return;
  }
  postprover::AstNode node;
  std::vector<postprover::ObjectId> childRefs;
  std::string error;
  if (!pr::DecodeAstNode(*app.ast_store, id, node, childRefs, error)) {
    SetText(app.ast_detail_buffer, "decode failed: " + error);
    return;
  }
  std::ostringstream out;
  if (!app.ast_path.empty()) out << "file    : " << app.ast_path << "\n";
  out << "object  : pack " << id.Get_PackId() << ", offset " << id.Get_Offset() << "\n";
  out << "id      : " << id.ConvertTo_String() << "\n";
  out << "kind    : " << node.kind << "\n";
  out << "role    : " << node.role << "\n";
  out << "span    : " << node.span.begin.line << ":" << node.span.begin.column << " (offset "
      << node.span.begin.offset << ")  ..  " << node.span.end.line << ":"
      << node.span.end.column << " (offset " << node.span.end.offset << ")\n";
  out << "text    : " << node.text << "\n";
  out << "children: " << childRefs.size() << " (loaded lazily in the tree)\n";
  out << "attributes: " << node.attributes.size() << "\n";
  for (const auto& attribute : node.attributes) {
    out << "  " << attribute.first << " = " << attribute.second << "\n";
  }
  std::string text = out.str();
  app.ast_detail_buffer->text(text.c_str());
}

void PopulateTreeItem(App& app, Fl_Tree_Item* item) {
  if (item == nullptr || !app.ast_store) return;
  auto found = app.ast_ids.find(item);
  if (found == app.ast_ids.end()) return;
  if (app.ast_populated.count(item) != 0) return;
  app.ast_populated.insert(item);

  app.ast_tree->clear_children(item);
  postprover::AstNodeView view(app.ast_store.get(), found->second);
  if (!view.Test_Readable()) {
    app.ast_tree->add(item, ("! " + view.Get_LoadError()).c_str());
    return;
  }
  const std::size_t count = view.Get_ChildCount();
  for (std::size_t i = 0; i < count; ++i) {
    postprover::AstNodeView childView = view.Get_Child(i);
    if (!childView.Test_Valid()) continue;
    Fl_Tree_Item* childItem = app.ast_tree->add(item, NodeLabel(childView).c_str());
    app.ast_ids[childItem] = childView.Get_ObjectId();
    if (childView.Test_Readable() && childView.Get_ChildCount() != 0) {
      app.ast_tree->add(childItem, "...");
      app.ast_tree->close(childItem);
    }
  }
}

void LoadAst(App& app, int recordIndex) {
  if (!app.detail_loaded || recordIndex < 0 ||
      recordIndex >= static_cast<int>(app.detail.records.size())) {
    return;
  }
  const auto& record = app.detail.records[recordIndex];
  if (!record.root.Test_Valid()) {
    SetStatus(app, "this file has no root object (failed or skipped parse)", true);
    return;
  }
  if (!app.ast_store) {
    std::string error;
    app.ast_store = pr::OpenParseStore(app.detail, error);
    if (!app.ast_store) {
      SetStatus(app, "cannot open parse store: " + error, true);
      return;
    }
  }

  app.ast_tree->clear();
  app.ast_ids.clear();
  app.ast_populated.clear();
  app.ast_path = record.path;
  app.ast_choice->tooltip(app.ast_path.c_str());

  postprover::AstNodeView root(app.ast_store.get(), record.root);
  if (!root.Test_Readable()) {
    SetStatus(app, "root object is unreadable: " + root.Get_LoadError(), true);
    SetText(app.ast_detail_buffer, "root object is unreadable: " + root.Get_LoadError());
    return;
  }
  Fl_Tree_Item* rootItem = app.ast_tree->add(NodeLabel(root).c_str());
  app.ast_ids[rootItem] = record.root;
  if (root.Get_ChildCount() != 0) {
    app.ast_tree->add(rootItem, "...");
    PopulateTreeItem(app, rootItem);
    app.ast_tree->open(rootItem);
  }
  app.ast_tree->redraw();
  ShowAstDetail(app, record.root);
  SetStatus(app, "loaded AST: " + record.path + "  root=" + pr::FormatObjectId(record.root));
}

void FillAstChoices(App& app) {
  app.ast_choice->clear();
  app.ast_record_indices.clear();
  if (!app.detail_loaded) {
    app.ast_choice->add("(no workspace loaded)");
    app.ast_choice->value(0);
    return;
  }
  for (std::size_t i = 0; i < app.detail.records.size(); ++i) {
    const auto& record = app.detail.records[i];
    if (record.status != postprover::ParseStatus::Ok || !record.root.Test_Valid()) continue;
    std::string label = "[" + pr::FormatObjectId(record.root) + "]  " +
                        pr::OneLine(record.path, 110);
    const std::string escaped = EscapeMenuLabel(label);
    app.ast_choice->add(escaped.c_str());
    app.ast_record_indices.push_back(static_cast<int>(i));
  }
  if (app.ast_record_indices.empty()) {
    app.ast_choice->add("(no parsed files with a root object)");
    app.ast_choice->value(0);
  } else {
    app.ast_choice->value(0);
  }
}

void ClearWorkspaceView(App& app) {
  app.detail_loaded = false;
  app.detail = pr::RunDetail();
  app.overview_buffer->text("");
  app.files->clear();
  app.packs->clear();
  app.records->clear();
  app.ast_choice->clear();
  app.ast_record_indices.clear();
  app.raw_buffer->text("");
  app.record_hex.clear();
  app.record_hex_title.clear();
  app.selected_file = -1;
  app.selected_pack = -1;
  app.selected_record = -1;
  SetText(app.file_detail_buffer, "");
  SetText(app.ast_detail_buffer, "");
  ClearAst(app);
}

void SelectRun(App& app, int index) {
  if (index < 0 || index >= static_cast<int>(app.runs.size())) return;
  if (app.loaded_run == index && app.detail_loaded) return;

  fl_cursor(FL_CURSOR_WAIT);
  Fl::flush();
  std::string error;
  const bool ok = pr::LoadRun(app.runs[index].workspace, app.detail, error);
  fl_cursor(FL_CURSOR_DEFAULT);

  app.loaded_run = index;
  app.selected_file = -1;
  app.selected_pack = -1;
  app.selected_record = -1;
  app.record_hex.clear();
  app.record_hex_title.clear();
  ClearAst(app);

  if (!ok) {
    app.detail_loaded = false;
    SetStatus(app, "cannot load workspace: " + error, true);
    return;
  }
  app.detail_loaded = true;

  FillOverview(app);
  FillFiles(app);
  FillPacks(app);
  FillAstChoices(app);
  RefreshRaw(app, 0);

  std::ostringstream status;
  status << "loaded " << app.detail.summary.name << "  (" << app.detail.fileCount
         << " files, " << app.detail.parsePacks.size() << " packs, " << app.detail.evals.size()
         << " evals)";
  SetStatus(app, status.str());
}

void RescanRoot(App& app, bool preserve_selection) {
  std::string keep_name;
  if (preserve_selection && app.loaded_run >= 0 &&
      app.loaded_run < static_cast<int>(app.runs.size())) {
    keep_name = app.runs[app.loaded_run].name;
  }

  std::string error;
  std::vector<pr::RunSummary> runs;
  if (!pr::ScanRoot(app.root, runs, error)) {
    app.runs.clear();
    app.run_browser->clear();
    ClearWorkspaceView(app);
    SetStatus(app, "scan failed: " + error, true);
    return;
  }
  app.runs = std::move(runs);

  app.run_browser->clear();
  for (const auto& run : app.runs) {
    app.run_browser->add(RunLine(run).c_str());
  }

  int target = -1;
  if (!keep_name.empty()) {
    for (std::size_t i = 0; i < app.runs.size(); ++i) {
      if (app.runs[i].name == keep_name) {
        target = static_cast<int>(i);
        break;
      }
    }
  }
  if (target < 0 && !app.runs.empty()) target = 0;

  app.loaded_run = -1;
  app.detail_loaded = false;
  ClearWorkspaceView(app);

  if (target >= 0) {
    app.run_browser->select(target + 1);
    app.run_browser->value(target + 1);
    SelectRun(app, target);
  } else {
    SetStatus(app, "no run workspaces under " + app.root.u8string(), true);
  }
}

// ---------------------------------------------------------------------------
// Callbacks
// ---------------------------------------------------------------------------

void RunBrowserCb(Fl_Widget*, void* data) {
  App& app = *static_cast<App*>(data);
  const int index = app.run_browser->value() - 1;
  if (index >= 0) SelectRun(app, index);
}

void FilesCb(Fl_Widget*, void* data) {
  App& app = *static_cast<App*>(data);
  const int index = app.files->value() - 1;
  app.selected_file = index;
  ShowFileDetail(app, index);
  if (Fl::event_clicks() != 0 && index >= 0) {
    LoadAst(app, index);
    // Keep the AST file chooser in sync.
    for (std::size_t i = 0; i < app.ast_record_indices.size(); ++i) {
      if (app.ast_record_indices[i] == index) {
        app.ast_choice->value(static_cast<int>(i));
        break;
      }
    }
    app.tabs->value(app.ast_group);
  }
}

void PacksCb(Fl_Widget*, void* data) {
  App& app = *static_cast<App*>(data);
  const int index = app.packs->value() - 1;
  app.selected_pack = index;
  app.selected_record = -1;
  FillRecords(app, index);
}

void RecordsCb(Fl_Widget*, void* data) {
  App& app = *static_cast<App*>(data);
  const int index = app.records->value() - 1;
  app.selected_record = index;
  if (index < 0 || app.selected_pack < 0) return;
  const auto& pack = app.detail.parsePacks[app.selected_pack];
  if (index >= static_cast<int>(pack.records.size())) return;
  const auto& record = pack.records[index];
  std::ostringstream status;
  status << pack.path.filename().u8string() << "  off=" << record.offset << "  "
         << pr::RecordTypeName(record.type) << "  payload=" << record.payloadSize
         << "  refs=" << record.refCount << "  total=" << record.totalSize;
  SetStatus(app, status.str());
  if (Fl::event_clicks() != 0) {
    LoadRecordHex(app);
    app.tabs->value(app.raw_group);
  }
}

void AstChoiceCb(Fl_Widget*, void* data) {
  App& app = *static_cast<App*>(data);
  const int choice = app.ast_choice->value();
  if (choice < 0 || choice >= static_cast<int>(app.ast_record_indices.size())) return;
  LoadAst(app, app.ast_record_indices[choice]);
}

void AstTreeCb(Fl_Widget*, void* data) {
  App& app = *static_cast<App*>(data);
  Fl_Tree_Item* item = app.ast_tree->callback_item();
  if (item == nullptr) return;
  const Fl_Tree_Reason reason = app.ast_tree->callback_reason();
  if (reason == FL_TREE_REASON_OPENED) {
    PopulateTreeItem(app, item);
    app.ast_tree->redraw();
  } else if (reason == FL_TREE_REASON_SELECTED || reason == FL_TREE_REASON_RESELECTED) {
    auto found = app.ast_ids.find(item);
    if (found != app.ast_ids.end()) {
      // Selecting a node also materializes one level of children, so the tree
      // stays responsive even when the tiny collapse icon is hard to hit.
      if (app.ast_populated.count(item) == 0) {
        PopulateTreeItem(app, item);
        app.ast_tree->open(item);
        app.ast_tree->redraw();
      }
      ShowAstDetail(app, found->second);
    } else {
      SetText(app.ast_detail_buffer, "(placeholder — expand the parent to load children)");
    }
  }
}

void RawChoiceCb(Fl_Widget*, void* data) {
  App& app = *static_cast<App*>(data);
  RefreshRaw(app, app.raw_choice->value());
}

void RawRefreshCb(Fl_Widget*, void* data) {
  App& app = *static_cast<App*>(data);
  RefreshRaw(app, app.raw_choice->value());
}

void RefreshCb(Fl_Widget*, void* data) {
  App& app = *static_cast<App*>(data);
  app.root = std::filesystem::u8path(app.root_input->value());
  RescanRoot(app, true);
}

void BrowseCb(Fl_Widget*, void* data) {
  App& app = *static_cast<App*>(data);
  const std::string current = app.root.empty() ? std::string(".") : app.root.u8string();
  Fl_File_Chooser chooser(current.c_str(), "*", Fl_File_Chooser::DIRECTORY,
                          "Select tmp directory");
  chooser.show();
  while (chooser.shown()) Fl::wait();
  if (chooser.value() == nullptr) return;
  app.root = std::filesystem::u8path(chooser.value());
  app.root_input->value(app.root.u8string().c_str());
  RescanRoot(app, false);
}

// ---------------------------------------------------------------------------
// UI construction
// ---------------------------------------------------------------------------

void BuildUi(App& app) {
  app.window = new Fl_Double_Window(kWindowWidth, kWindowHeight, "PPB Reader (read-only)");
  app.window->size_range(kWindowWidth, kWindowHeight, kWindowWidth, kWindowHeight);

  app.root_input = new Fl_Input(8, 8, 1040, 28);
  app.root_input->labeltype(FL_NO_LABEL);
  app.root_input->value("tmp");

  Fl_Button* browse = new Fl_Button(1056, 8, 140, 28, "Browse...");
  browse->callback(BrowseCb, &app);
  Fl_Button* refresh = new Fl_Button(1204, 8, 168, 28, "Refresh (rescan)");
  refresh->callback(RefreshCb, &app);

  Fl_Box* run_label = new Fl_Box(8, 42, 380, 18, "RUN WORKSPACES");
  run_label->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
  run_label->labelfont(FL_HELVETICA_BOLD);

  app.run_browser = new Fl_Browser(8, 64, 380, 724);
  app.run_browser->type(FL_HOLD_BROWSER);
  app.run_browser->callback(RunBrowserCb, &app);
  app.run_browser->textsize(12);

  app.tabs = new Fl_Tabs(396, 64, 976, 724);
  app.tabs->begin();

  // FLTK widget coordinates are absolute inside the window, so every tab group
  // shares the content rectangle below the tab labels.
  const int content_x = 396;
  const int content_y = 94;
  const int content_w = 976;
  const int content_h = 694;

  // --- Overview -------------------------------------------------------------
  Fl_Group* overview_group =
      new Fl_Group(content_x, content_y, content_w, content_h, "Overview");
  overview_group->begin();
  Fl_Text_Display* overview =
      new Fl_Text_Display(content_x + 4, content_y + 4, content_w - 8, content_h - 8);
  app.overview_buffer = new Fl_Text_Buffer();
  overview->buffer(app.overview_buffer);
  overview->textfont(FL_COURIER);
  overview->textsize(12);
  overview->wrap_mode(Fl_Text_Display::WRAP_AT_BOUNDS, 0);
  overview->box(FL_FLAT_BOX);
  overview_group->end();

  // --- Files ----------------------------------------------------------------
  Fl_Group* files_group = new Fl_Group(content_x, content_y, content_w, content_h, "Files");
  files_group->begin();
  app.files_info = new Fl_Box(content_x + 4, content_y + 4, content_w - 8, 20,
                              "no workspace loaded");
  app.files_info->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
  app.files_info->labelsize(12);
  app.files = new Fl_Browser(content_x + 4, content_y + 26, content_w - 8, 400);
  app.files->type(FL_HOLD_BROWSER);
  app.files->callback(FilesCb, &app);
  app.files->textfont(FL_COURIER);
  app.files->textsize(12);
  Fl_Text_Display* file_detail =
      new Fl_Text_Display(content_x + 4, content_y + 432, content_w - 8, 258);
  app.file_detail_buffer = new Fl_Text_Buffer();
  file_detail->buffer(app.file_detail_buffer);
  file_detail->textfont(FL_COURIER);
  file_detail->textsize(12);
  file_detail->wrap_mode(Fl_Text_Display::WRAP_AT_BOUNDS, 0);
  file_detail->box(FL_FLAT_BOX);
  files_group->end();

  // --- Packs ----------------------------------------------------------------
  Fl_Group* packs_group = new Fl_Group(content_x, content_y, content_w, content_h, "Packs");
  packs_group->begin();
  app.packs_info = new Fl_Box(content_x + 4, content_y + 4, content_w - 8, 20,
                              "no workspace loaded");
  app.packs_info->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
  app.packs_info->labelsize(12);
  app.packs = new Fl_Browser(content_x + 4, content_y + 26, content_w - 8, 200);
  app.packs->type(FL_HOLD_BROWSER);
  app.packs->callback(PacksCb, &app);
  app.packs->textfont(FL_COURIER);
  app.packs->textsize(12);
  app.records_info = new Fl_Box(content_x + 4, content_y + 232, content_w - 8, 20,
                                "select a pack");
  app.records_info->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
  app.records_info->labelsize(12);
  app.records = new Fl_Browser(content_x + 4, content_y + 254, content_w - 8, 436);
  app.records->type(FL_HOLD_BROWSER);
  app.records->callback(RecordsCb, &app);
  app.records->textfont(FL_COURIER);
  app.records->textsize(12);
  packs_group->end();

  // --- AST ------------------------------------------------------------------
  app.ast_group = new Fl_Group(content_x, content_y, content_w, content_h, "AST");
  app.ast_group->begin();
  app.ast_choice = new Fl_Choice(content_x + 4, content_y + 4, 700, 26);
  app.ast_choice->callback(AstChoiceCb, &app);
  Fl_Button* ast_reload = new Fl_Button(content_x + 712, content_y + 4, 120, 26, "Reload");
  ast_reload->callback([](Fl_Widget*, void* data) {
    App& app = *static_cast<App*>(data);
    const int choice = app.ast_choice->value();
    if (choice >= 0 && choice < static_cast<int>(app.ast_record_indices.size())) {
      LoadAst(app, app.ast_record_indices[choice]);
      app.ast_tree->redraw();
    }
  }, &app);

  Fl_Tile* ast_tile = new Fl_Tile(content_x + 4, content_y + 36, content_w - 8, 654);
  ast_tile->begin();
  app.ast_tree = new Fl_Tree(content_x + 4, content_y + 36, 540, 654);
  app.ast_tree->showroot(0);
  app.ast_tree->selectmode(FL_TREE_SELECT_SINGLE);
  app.ast_tree->item_labelsize(12);
  app.ast_tree->callback(AstTreeCb, &app);
  Fl_Text_Display* ast_detail =
      new Fl_Text_Display(content_x + 544, content_y + 36, 428, 654);
  app.ast_detail_buffer = new Fl_Text_Buffer();
  ast_detail->buffer(app.ast_detail_buffer);
  ast_detail->textfont(FL_COURIER);
  ast_detail->textsize(12);
  ast_detail->wrap_mode(Fl_Text_Display::WRAP_AT_BOUNDS, 0);
  ast_detail->box(FL_FLAT_BOX);
  ast_tile->end();
  ast_tile->resizable(app.ast_tree);
  app.ast_group->end();

  // --- Raw ----------------------------------------------------------------
  app.raw_group = new Fl_Group(content_x, content_y, content_w, content_h, "Raw");
  app.raw_group->begin();
  app.raw_choice = new Fl_Choice(content_x + 4, content_y + 4, 380, 26);
  app.raw_choice->add("run.state (text)");
  app.raw_choice->add("config.snapshot (text)");
  app.raw_choice->add("manifest.bin (hex)");
  app.raw_choice->add("parsing.log (hex)");
  app.raw_choice->add("selected pack record (hex)");
  app.raw_choice->value(0);
  app.raw_choice->callback(RawChoiceCb, &app);
  Fl_Button* raw_refresh = new Fl_Button(content_x + 392, content_y + 4, 120, 26, "Reload");
  raw_refresh->callback(RawRefreshCb, &app);
  Fl_Text_Display* raw_view =
      new Fl_Text_Display(content_x + 4, content_y + 36, content_w - 8, 654);
  app.raw_buffer = new Fl_Text_Buffer();
  raw_view->buffer(app.raw_buffer);
  raw_view->textfont(FL_COURIER);
  raw_view->textsize(12);
  raw_view->box(FL_FLAT_BOX);
  app.raw_group->end();

  app.tabs->end();

  app.status = new Fl_Box(8, 794, 1364, 26,
                          "Ready. Read-only: no file in tmp is created or modified.");
  app.status->box(FL_DOWN_BOX);
  app.status->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
  app.status->labelsize(12);
  app.status->color(FL_BACKGROUND2_COLOR);

  app.window->end();
  app.window->resizable(nullptr);
}

int RunHeadlessScan(const std::filesystem::path& root) {
  std::vector<pr::RunSummary> runs;
  std::string error;
  if (!pr::ScanRoot(root, runs, error)) {
    std::fprintf(stderr, "scan failed: %s\n", error.c_str());
    return 1;
  }
  std::printf("root: %s\n", root.u8string().c_str());
  std::printf("runs: %zu\n", runs.size());
  for (const auto& run : runs) {
    pr::RunDetail detail;
    std::string loadError;
    const bool ok = pr::LoadRun(run.workspace, detail, loadError);
    std::printf("- %s\n", run.name.c_str());
    if (!ok) {
      std::printf("    load failed: %s\n", loadError.c_str());
      continue;
    }
    std::printf("    run.state: %s\n",
                detail.summary.hasRunState ? detail.summary.runState.status.c_str() : "missing");
    std::printf("    source=%s records=%zu packs=%zu evals=%zu\n", detail.recordSource.c_str(),
                detail.records.size(), detail.parsePacks.size(), detail.evals.size());
    std::printf("    files ok=%llu failed=%llu skipped=%llu tokens=%llu\n",
                static_cast<unsigned long long>(detail.okCount),
                static_cast<unsigned long long>(detail.failedCount),
                static_cast<unsigned long long>(detail.skippedCount),
                static_cast<unsigned long long>(detail.totalTokens));
    std::uint64_t packRecords = 0;
    for (const auto& pack : detail.parsePacks) packRecords += pack.records.size();
    std::printf("    pack records=%llu\n", static_cast<unsigned long long>(packRecords));

    for (const auto& record : detail.records) {
      if (record.status != postprover::ParseStatus::Ok || !record.root.Test_Valid()) continue;
      std::string storeError;
      auto store = pr::OpenParseStore(detail, storeError);
      if (!store) {
        std::printf("    ast store failed: %s\n", storeError.c_str());
        break;
      }
      postprover::AstNode root;
      std::vector<postprover::ObjectId> childRefs;
      std::string astError;
      if (pr::DecodeAstNode(*store, record.root, root, childRefs, astError)) {
        std::printf("    ast root: %s childRefs=%zu\n", root.kind.c_str(), childRefs.size());
      } else {
        std::printf("    ast root decode failed: %s\n", astError.c_str());
      }
      break;
    }
  }
  return 0;
}

std::filesystem::path ResolveDefaultRoot(const char* argv0) {
  std::error_code ec;
  if (std::filesystem::is_directory("tmp", ec)) return std::filesystem::path("tmp");

  std::filesystem::path probe = std::filesystem::absolute(std::filesystem::u8path(argv0), ec).parent_path();
  if (ec || probe.empty()) probe = std::filesystem::current_path(ec);
  for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
    if (std::filesystem::is_directory(probe / "tmp", ec)) return probe / "tmp";
    const std::filesystem::path parent = probe.parent_path();
    if (parent == probe) break;
    probe = parent;
  }
  return std::filesystem::path("tmp");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 3 && std::strcmp(argv[1], "--scan") == 0) {
#if defined(_WIN32)
    // The reader is linked as a GUI application.  If stdio was not redirected,
    // attach to the parent console so --scan can still print its report.
    const HANDLE stdoutHandle = GetStdHandle(STD_OUTPUT_HANDLE);
    if (stdoutHandle == nullptr || stdoutHandle == INVALID_HANDLE_VALUE) {
      if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* stream = nullptr;
        freopen_s(&stream, "CONOUT$", "w", stdout);
        freopen_s(&stream, "CONOUT$", "w", stderr);
      }
    }
#endif
    return RunHeadlessScan(std::filesystem::u8path(argv[2]));
  }

  App app;
  BuildUi(app);

  std::filesystem::path root = "tmp";
  if (argc >= 2) root = std::filesystem::u8path(argv[1]);
  else root = ResolveDefaultRoot(argv[0]);
  app.root = root;
  app.root_input->value(root.u8string().c_str());

  // Do not pass argc/argv to show(): FLTK would parse our workspace path as
  // one of its own switches and abort with its "options are:" help dialog.
  app.window->show();
  RescanRoot(app, false);
  return Fl::run();
}
