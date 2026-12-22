#include "extras.h"

#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using Values = std::vector<std::string>;

#define CHECK(condition) do { if (!(condition)) throw std::runtime_error("failed at line " + \
    std::to_string(__LINE__)); } while (false)

void Write(const fs::path& path, const std::string& data) {
  std::ofstream out(path, std::ios::binary);
  out.exceptions(std::ios::badbit | std::ios::failbit);
  out << data;
  out.close();
}

int main(int argc, char** argv) {
  CHECK(argc == 2);
  const fs::path root = fs::absolute(argv[1]) / "user";
  const auto dir = root / "echo_extra";
  const auto emoji = dir / "emoji.txt";
  const auto shortcuts = dir / "shortcuts.txt";
  echo::Extras extras;
  extras.Load(root, true, true);
  CHECK(!extras.HasShortcuts() && extras.Emoji("家").empty());
  fs::create_directories(dir);
  Write(root / "emoji.txt", "家\t🏠\n");
  Write(root / "shortcuts.txt", "test\t\\a\t1\n");
  extras.Load(root, true, true);
  CHECK(!extras.HasShortcuts() && extras.Emoji("家").empty());

  Write(emoji, "\xef\xbb\xbf家\t🏠|👨‍👩‍👧|🏠\r\n#ignored\t😀\r\n\r\n"
               "家\t👨‍👩‍👧|❤️\n出门\t🚪");
  const std::string long_code = "\\" + std::string(32, 'z');
  const std::string phrase = "一段合成的短语 " + std::string(60, 'x');
  Write(shortcuts, "\xef\xbb\xbf低\t\\abc\t2\r\n#ignored\t\\abc\t55\n\r\n"
                   "高\t\\abc\t010\n中\t\\abc\t10\n低\t\\abc\t12\n"
                   "A | B!\t\\a\t0\n" + phrase + "\t" + long_code + "\t7");
  extras.Load(root, true, true);
  CHECK(extras.Emoji("家") == Values({"🏠", "👨‍👩‍👧", "❤️"}));
  CHECK(extras.Emoji("出门") == Values{"🚪"});
  CHECK(extras.Emoji("出").empty() && extras.Emoji("家里").empty() && extras.Emoji("#ignored").empty());
  CHECK(extras.HasShortcuts() && extras.Shortcuts("\\abc") == Values({"低", "高", "中"}));
  CHECK(extras.Shortcuts("\\a") == Values({"A | B!", "低", "高", "中"}));
  CHECK(extras.Shortcuts("\\ab") == Values({"低", "高", "中"}));
  CHECK(extras.Shortcuts(long_code) == Values{phrase});
  CHECK(extras.Shortcuts("\\") == Values({"低", "高", "中", phrase, "A | B!"}));
  for (const std::string code : {"", "a", "abc", "\\A", "\\Abc", "\\\\a", "\\a1", "\\a ", "\\你"})
    CHECK(extras.Shortcuts(code).empty());
  CHECK(extras.Shortcuts(long_code + "z").empty() && extras.Shortcuts(std::string("\\a\0", 3)).empty());
  extras.Load(root, false, true);
  CHECK(extras.Emoji("家").empty() && extras.HasShortcuts());
  extras.Load(root, true, false);
  CHECK(!extras.Emoji("家").empty() && !extras.HasShortcuts() && extras.Shortcuts("\\a").empty());
  CHECK(extras.Shortcuts("\\").empty());
  extras.Load(root, false, false);
  CHECK(extras.Emoji("家").empty() && !extras.HasShortcuts());

  Write(shortcuts, "shared\t\\homework\t100\nZ\t\\hz\t50\nA\t\\ha\t50\n"
                   "shared\t\\home\t1\nhouse\t\\home\t2\nwork\t\\homework\t90\n"
                   "other\t\\x\t80\nA\t\\hz\t10\n");
  extras.Load(root, false, true);
  CHECK(extras.Shortcuts("\\") == Values({"shared", "work", "other", "Z", "A", "house"}));
  CHECK(extras.Shortcuts("\\h") == Values({"shared", "work", "Z", "A", "house"}));
  CHECK(extras.Shortcuts("\\home") == Values({"house", "shared", "work"}));
  CHECK(extras.Shortcuts("\\homew") == Values({"shared", "work"}));
  CHECK(extras.Shortcuts("\\homes").empty());

  std::string bad_emoji = "坏\t|😀\n坏\t😀|\n坏\t😀||😃\n坏\t😀\textra\n坏\t\n\t😃\n";
  std::string bad_shortcuts = "---\nname: wrong\n\t\\a\t1\nt\t\\a\t1\textra\n";
  for (const std::string code : {"a", "\\", "\\A", "\\\\a", "\\a1", "\\a ", "\\你"})
    bad_shortcuts += "t\t" + code + "\t1\n";
  bad_shortcuts += "t\t" + long_code + "z\t1\n";
  for (const std::string weight : {"", "-1", "+1", "1.2", "0x10", " 3", "9x", "999999999999999999999"})
    bad_shortcuts += "t\t\\a\t" + weight + "\n";
  const Values unsafe = {std::string(1, '\0'), "\x01", "\rX", "\x7f", "\xc2\x80", "\u202e", "\u2028",
                         "\x80", "\xc0\xaf", "\xe0\x80\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80",
                         "\xf0\x80\x80\x80", "\xe2\x82", "\xf0\x9f\x41\x80", "\xff"};
  for (const auto& s : unsafe) {
    bad_emoji += "坏\t😀|" + s + "\n" + s + "\t😃\n";
    bad_shortcuts += "x" + s + "\t\\a\t1\n";
  }
  Write(emoji, bad_emoji + "好\t👍\n");
  Write(shortcuts, bad_shortcuts);
  extras.Load(root, true, true);
  CHECK(!extras.HasShortcuts() && extras.Emoji("坏").empty() && extras.Emoji("").empty());
  CHECK(extras.Shortcuts("\\").empty());
  for (const auto& s : unsafe) CHECK(extras.Emoji(s).empty());
  CHECK(extras.Emoji("好") == Values{"👍"});

  std::string entries, ranks;
  for (int i = 0; i < 30; ++i) {
    entries += "表情\t" + std::to_string(i) + "\n";
    if (i < 13) ranks += std::to_string(i) + "\t\\n\t" + std::to_string(i) + "\n";
  }
  Write(emoji, entries + "长\t" + std::string(1024, 'x') + "\n短\t😀");
  Write(shortcuts, std::string(1024, 'x') + "\t\\n\t99\n" + ranks + "12\t\\n\t99\n");
  extras.Load(root, true, true);
  CHECK(extras.Emoji("表情").size() == 24 && extras.Emoji("表情").back() == "23");
  CHECK(extras.Emoji("长").empty() && extras.Emoji("短") == Values{"😀"});
  const auto thirteen = extras.Shortcuts("\\");
  CHECK(thirteen.size() == 13 && extras.Shortcuts("\\n") == thirteen);
  for (int i = 0; i < 13; ++i) CHECK(thirteen[i] == std::to_string(12 - i));

  ranks = "exact\t\\n\t0\n299\t\\next\t300\n";
  for (int i = 0; i < 300; ++i)
    ranks += std::to_string(i) + "\t\\next\t" + std::to_string(i) + "\n";
  Write(shortcuts, ranks);
  extras.Load(root, false, true);
  const auto all = extras.Shortcuts("\\");
  CHECK(all.size() == 301 && all.front() == "299" && all.back() == "0");
  const auto next = extras.Shortcuts("\\next");
  CHECK(next.size() == 300 && next.front() == "299" && next.back() == "0");
  const auto mixed = extras.Shortcuts("\\n");
  CHECK(mixed.size() == 301 && mixed.front() == "exact" && mixed.back() == "0");

  Write(emoji, "家\t🏠\n" + std::string(512 * 1024, 'x'));
  extras.Load(root, true, true);
  CHECK(extras.Emoji("家").empty() && extras.HasShortcuts());
  Write(emoji, "家\t🏠\n");
  Write(shortcuts, "ok\t\\a\t1\n" + std::string(16384, '\n'));
  extras.Load(root, true, true);
  CHECK(!extras.HasShortcuts() && extras.Emoji("家") == Values{"🏠"});

  fs::remove(shortcuts);
  fs::create_symlink(root / "shortcuts.txt", shortcuts);
  extras.Load(root, true, true);
  CHECK(!extras.HasShortcuts() && extras.Emoji("家") == Values{"🏠"});
  fs::remove(shortcuts);
  Write(shortcuts, "ok\t\\a\t1\n");
  fs::remove(emoji);
  fs::create_symlink(root / "emoji.txt", emoji);
  extras.Load(root, true, true);
  CHECK(extras.Emoji("家").empty() && extras.HasShortcuts());
  fs::remove(emoji);
  CHECK(::mkfifo(emoji.c_str(), 0600) == 0);
  extras.Load(root, true, true);
  CHECK(extras.Emoji("家").empty() && extras.HasShortcuts());
  fs::remove(emoji);
  Write(emoji, "家\t🏠\n");
  fs::rename(dir, root / "elsewhere");
  fs::create_directory_symlink(root / "elsewhere", dir);
  extras.Load(root, true, true);
  CHECK(extras.Emoji("家").empty() && !extras.HasShortcuts());
  std::cout << "Extras tests passed\n";
}
