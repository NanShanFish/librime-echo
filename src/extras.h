#pragma once

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace echo {
class Extras {
  using Values = std::vector<std::string>;
  using Table = std::map<std::string, Values>;
  using View = std::string_view;
  struct Shortcut { std::string code, text; unsigned weight; };
  static constexpr size_t kMaxLines = 16384;  // Reject an oversized table as a unit.

 public:
  void Load(const std::filesystem::path& user_root, bool emoji, bool shortcuts) noexcept {
    emoji_.clear();
    shortcuts_.clear();
    if ((!emoji && !shortcuts) || user_root.empty()) return;
    try {
      if (user_root.native().find('\0') != std::string::npos) return;
      // Pin the directory and reject symlinks at open time, not by a prior path check.
      Fd dir(::open((user_root / "echo_extra").c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
      if (dir.value < 0) return;
      if (emoji) Read(dir.value, "emoji.txt", true);
      if (shortcuts) Read(dir.value, "shortcuts.txt", false);
    } catch (...) {}
  }

  const Values& Emoji(const std::string& text) const { return Find(emoji_, text); }
  Values Shortcuts(const std::string& code) const {
    Values result;
    if (!ValidCode(code)) return result;
    // Scan the ranked rows exact-first; keep only one view per returned text.
    std::set<View> seen;
    for (bool exact : {true, false}) {
      for (const auto& item : shortcuts_) {
        if ((item.code.size() == code.size()) != exact || item.code.compare(0, code.size(), code) != 0)
          continue;
        if (!seen.insert(item.text).second) continue;
        result.push_back(item.text);
      }
    }
    return result;
  }
  bool HasShortcuts() const { return !shortcuts_.empty(); }

 private:
  struct Fd {
    explicit Fd(int fd) : value(fd) {}
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    ~Fd() { if (value >= 0) ::close(value); }
    int value;
  };

  static const Values& Find(const Table& table, const std::string& key) {
    static const Values empty;
    const auto it = table.find(key);
    return it == table.end() ? empty : it->second;
  }

  static bool ValidCode(View code) {
    return !code.empty() && code.size() <= 33 && code.front() == '\\' &&
           code.find_first_not_of("abcdefghijklmnopqrstuvwxyz", 1) == View::npos;
  }

  void Read(int dir, const char* name, bool emoji) noexcept {
    try {
      Fd file(::openat(dir, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK | O_NOCTTY));
      struct stat st{};
      if (file.value < 0 || ::fstat(file.value, &st) || !S_ISREG(st.st_mode) ||
          st.st_size <= 0 || st.st_size > 512 * 1024) return;
      std::string data(st.st_size, '\0');
      for (size_t n = 0; n < data.size();) {
        const auto count = ::read(file.value, data.data() + n, data.size() - n);
        if (count <= 0) return;
        n += count;
      }
      char extra;
      if (::read(file.value, &extra, 1) != 0) return;
      Parse(data, emoji);
    } catch (...) {}
  }

  // Strict UTF-8; reject control characters, line separators and bidi controls.
  static bool Safe(View s) {
    if (s.empty()) return false;
    while (!s.empty()) {
      unsigned cp = static_cast<unsigned char>(s.front());
      s.remove_prefix(1);
      if (cp >= 0x80) {
        if (cp < 0xc2 || cp > 0xf4) return false;
        const unsigned n = cp < 0xe0 ? 1 : cp < 0xf0 ? 2 : 3;
        if (s.size() < n) return false;
        cp &= 0x7f >> (n + 1);
        for (unsigned i = 0; i < n; ++i) {
          const auto b = static_cast<unsigned char>(s[i]);
          if ((b & 0xc0) != 0x80) return false;
          cp = (cp << 6) | (b & 0x3f);
        }
        s.remove_prefix(n);
        if ((n == 2 && cp < 0x800) || (n == 3 && cp < 0x10000) ||
            (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff) return false;
      }
      if (cp < 0x20 || (cp >= 0x7f && cp <= 0x9f) || cp == 0x61c || cp == 0x200e ||
          cp == 0x200f || (cp >= 0x2028 && cp <= 0x202e) || (cp >= 0x2066 && cp <= 0x2069) ||
          cp == 0xfeff) return false;
    }
    return true;
  }

  static void Add(Values& values, View text, size_t limit) {
    if (values.size() < limit && std::find(values.begin(), values.end(), text) == values.end())
      values.emplace_back(text);
  }

  void Parse(View data, bool emoji) {
    std::vector<Shortcut> ranked;
    Table result;
    if (data.substr(0, 3) == "\xef\xbb\xbf") data.remove_prefix(3);
    for (size_t rows = 0; !data.empty(); ++rows) {
      if (rows >= kMaxLines) return;
      const auto lf = data.find('\n');
      View line = data.substr(0, lf);
      data.remove_prefix(lf == View::npos ? data.size() : lf + 1);
      if (lf != View::npos && !line.empty() && line.back() == '\r') line.remove_suffix(1);
      if (line.empty() || line.size() > 1024 || line.front() == '#') continue;
      const auto tab = line.find('\t');
      if (tab == View::npos) continue;
      const View text = line.substr(0, tab);
      const View rest = line.substr(tab + 1);
      if (!Safe(text)) continue;
      if (emoji) {
        if (!Safe(rest) || rest.front() == '|' || rest.back() == '|' || rest.find("||") != View::npos)
          continue;
        auto& values = result[std::string(text)];
        size_t start = 0;
        for (;;) {
          const auto end = rest.find('|', start);
          Add(values, rest.substr(start, end - start), 24);
          if (end == View::npos) break;
          start = end + 1;
        }
      } else {
        const auto sep = rest.find('\t');
        if (sep < 2 || sep == View::npos) continue;
        const View code = rest.substr(0, sep);
        if (!ValidCode(code)) continue;
        unsigned weight;
        const char* end = rest.data() + rest.size();
        const auto parsed = std::from_chars(rest.data() + sep + 1, end, weight);
        if (parsed.ec == std::errc{} && parsed.ptr == end)
          ranked.push_back({std::string(code), std::string(text), weight});
      }
    }
    if (emoji) {
      emoji_.swap(result);
      return;
    }
    // Keep one ranked list, preserving source order across codes of equal weight.
    std::stable_sort(ranked.begin(), ranked.end(), [](const Shortcut& a, const Shortcut& b) {
      return a.weight > b.weight;
    });
    shortcuts_.swap(ranked);
  }

  Table emoji_;
  std::vector<Shortcut> shortcuts_;
};
}  // namespace echo
