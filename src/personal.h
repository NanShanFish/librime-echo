#pragma once

#include <rime_api.h>
#include <rime/context.h>
#include <rime/dict/user_dictionary.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <mutex>

namespace echo {
#ifdef __ANDROID__
bool EditorAllowed();
#endif

// A separate Rime userdb, not a history of model outputs. Exactly one live
// phrase per complete code. Keep DB errors outside the decoder's failure path.
class Personal {
 public:
  using Text = std::string;

  static bool ValidName(const Text& name) {
    return name == "echo" || (name.size() > 5 && name.size() <= 48 &&
        name.compare(0, 5, "echo_") == 0 &&
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == Text::npos);
  }

  static bool EditorPermits(const rime::Context* ctx) {
#ifdef __ANDROID__
    // No editor, password, or NO_PERSONALIZED_LEARNING: neither recall nor learn.
    if (!EditorAllowed()) return false;
#endif
    return !ctx->get_option("incognito") && !ctx->get_option("no_learning");
  }

  static bool Allowed(const rime::Context* ctx, const Text& code) {
    return EditorPermits(ctx) && !code.empty() && code.size() <= 16 && code.size() % 2 == 0 &&
           code.find_first_not_of("abcdefghijklmnopqrstuvwxyz") == Text::npos;
  }

  // Open only on an eligible lookup. Share one LevelDB lock and tick counter
  // across Echo sessions. A busy/unavailable database must not trigger recovery
  // or a fallback to another dictionary.
  static std::shared_ptr<Personal> Open(const Text& name) noexcept {
    try {
      if (!ValidName(name)) return {};
      auto* factory = rime::Db::Require("userdb");
      if (!factory) return {};
      std::shared_ptr<rime::Db> db(factory->Create(name));
      if (!db) return {};
      static std::mutex mutex;
      static std::map<Text, std::weak_ptr<Personal>> pool;
      std::lock_guard<std::mutex> guard(mutex);
      namespace fs = std::filesystem;
      std::array<char, 4096> root{};
      rime_get_api()->get_user_data_dir_s(root.data(), root.size());
      if (!root.front() || root.back()) return {};
      // Rime's generic resolver may fall back to shared data. Never read or
      // write that path, or take over an unrelated existing LevelDB.
      const auto dir = fs::absolute(fs::u8path(root.data()) / (name + ".userdb"));
      if (dir != db->file_path() || fs::is_symlink(dir)) return {};
      const auto key = dir.u8string();
      if (auto shared = pool[key].lock()) return shared;
      const auto marker = dir / "ECHO-OWNER-v1";
      if (fs::create_directory(dir)) {
        std::ofstream mark(marker, std::ios::binary);
        mark << name;
        mark.close();
        if (!mark) return {};
      } else {
        if (fs::is_symlink(marker) || !fs::is_regular_file(marker) ||
            fs::file_size(marker) != name.size()) return {};
        Text owner;
        if (!(std::ifstream(marker, std::ios::binary) >> owner) || owner != name) return {};
      }
      if (!db->Open()) return {};
      auto result = std::shared_ptr<Personal>(new Personal(name, db));
      if (!result->dictionary_.Load()) return {};
      pool[key] = result;
      return result;
    } catch (...) {
      return {};
    }
  }

  Text Recall(const Text& code) noexcept {
    try {
      std::lock_guard<std::mutex> guard(mutex_);
      Text text;
      if (Read(code, &text)) return text;
    } catch (...) {}
    return {};
  }

  // Forget only the displayed personal entry. Never delete a different or
  // more recent phrase on a stale menu. Replacement and tick update are atomic.
  bool Save(const Text& code, const Text& text, bool forget = false) noexcept {
    try {
      std::lock_guard<std::mutex> guard(mutex_);
      Text old;
      if (dictionary_.readonly() || text.empty() || !Read(code, &old)) return false;
      if (forget) return old == text && db_->Erase(code + " \t" + old);
      if (old == text) return true;
      rime::DictEntry entry;
      entry.custom_code = code + ' ';  // Required by BiBi's librime as well as the TSV format.
      entry.text = text;
      if (!dictionary_.NewTransaction()) return false;
      try {
        if ((old.empty() || db_->Erase(entry.custom_code + '\t' + old)) &&
            dictionary_.UpdateEntry(entry, 1))
          return dictionary_.CommitPendingTransaction();
      } catch (...) {
        dictionary_.RevertRecentTransaction();
        throw;
      }
      dictionary_.RevertRecentTransaction();
    } catch (...) {}
    return false;
  }

 private:
  Personal(const Text& name, std::shared_ptr<rime::Db> db)
      : db_(std::move(db)), dictionary_(name, db_) {}

  bool Read(const Text& code, Text* text) {
    if (!dictionary_.loaded()) return false;
    // LookupWords(limit) does not bound exact matches in either supported Rime.
    // Use the native code separator and reject ambiguous/imported buckets.
    const auto prefix = code + " \t";
    auto cursor = db_->Query(prefix);
    if (!cursor) return false;
    Text key, value;
    if (!cursor->GetNextRecord(&key, &value)) return true;
    if (key.compare(0, prefix.size(), prefix) != 0 || key.size() <= prefix.size() ||
        key.size() > prefix.size() + 2 * code.size() || value.size() > 256) return false;
    rime::UserDbValue v;
    if (!v.Unpack(value) || v.commits <= 0) return false;
    *text = key.substr(prefix.size());
    return !cursor->GetNextRecord(&key, &value);
  }

  std::mutex mutex_;
  std::shared_ptr<rime::Db> db_;
  rime::UserDictionary dictionary_;
};
}  // namespace echo
