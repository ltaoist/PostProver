#include "lean/parser.h"
#include "postprover/plugin.h"

namespace {

class LeanParser final : public postprover::Parser {
 public:
  std::string Get_Name() const override { return "Lean 4"; }
  std::string Get_Version() const override { return "1.0.0"; }
  std::vector<std::string> Get_FileExtension() const override { return {".lean"}; }

  postprover::ParseResult ConvertFrom_Source(const postprover::ParseRequest& request) override {
    postprover::lean::Parser parser(request.source.path, request.source.text, request.options);
    return parser.ConvertFrom_Source();
  }
};

void* New_Parser(const postprover::Options&) { return new LeanParser(); }

void Remove_Parser(void* instance) { delete static_cast<LeanParser*>(instance); }

}  // namespace

POSTPROVER_DECLARE_PLUGIN(postprover_plugin_descriptor, "parser", "Lean 4 Syntax Parser", "1.0.0",
                         &New_Parser, &Remove_Parser)
