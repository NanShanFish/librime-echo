// BiBi 3.3.12-v3 ships a statically linked Rime. Load Echo into THAT registry
// after each startup (including re-deploy), before the first session is created.
#include <rime/common.h>
#include <rime/setup.h>
#include <rime/processor.h>
#include <rime/filter.h>
#include <rime/translator.h>
#include <atomic>

// BiBi has one Rime instance and one active editor. A Rime option would be
// written to the wrong context while the native schema switcher is open.
static std::atomic<bool> editor_allowed{false};
namespace echo {
bool EditorAllowed() { return editor_allowed.load(); }
}
extern "C" void echo_set_editor_allowed(int allowed) { editor_allowed.store(allowed != 0); }

extern "C" int echo_load_components() {
  const char* modules[] = {"echo", nullptr};
  rime::LoadModules(modules);
  // Exercise the host/plugin dynamic_cast boundary, not just Registry::Find.
  return rime::Translator::Require("script_translator") &&
         rime::Translator::Require("echo_translator") &&
         rime::Processor::Require("echo_processor") &&
         rime::Filter::Require("echo_punctuation");
}
