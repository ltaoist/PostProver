#pragma once

// Stable entry point contract for dynamically loaded parser/evaluator plugins.
//
// Every shared library exports exactly one function:
//
//   extern "C" const postprover::PluginDescriptor* postprover_plugin_descriptor();
//
// The descriptor is owned by the plugin and stays valid for the lifetime of the
// library.  `create` receives the plugin specific option list and returns either
// a postprover::Parser* or a postprover::Evaluator* depending on `kind`.

#include <cstdint>

#include "postprover/api.h"

#define POSTPROVER_PLUGIN_ABI_VERSION 3u
#define POSTPROVER_PLUGIN_ENTRY "postprover_plugin_descriptor"

namespace postprover {

struct PluginDescriptor {
  std::uint32_t abiVersion = POSTPROVER_PLUGIN_ABI_VERSION;
  const char* kind = nullptr;     // "parser" or "evaluator"
  const char* name = nullptr;     // human readable name
  const char* version = nullptr;  // plugin version
  void* (*create)(const Options& options) = nullptr;
  void (*destroy)(void* instance) = nullptr;
};

}  // namespace postprover

#if defined(_WIN32)
#define POSTPROVER_PLUGIN_EXPORT extern "C" __declspec(dllexport)
#else
#define POSTPROVER_PLUGIN_EXPORT extern "C" __attribute__((visibility("default")))
#endif

#define POSTPROVER_DECLARE_PLUGIN(descriptor_fn, kind_value, name_value, version_value, create_fn, destroy_fn) \
  POSTPROVER_PLUGIN_EXPORT const postprover::PluginDescriptor* postprover_plugin_descriptor() {             \
    static const postprover::PluginDescriptor descriptor{POSTPROVER_PLUGIN_ABI_VERSION, kind_value,          \
                                                         name_value, version_value, create_fn, destroy_fn};  \
    return &descriptor;                                                                                     \
  }
