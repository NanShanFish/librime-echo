// Use the actual librime C API, not a mock menu or calls to Echo's decoder.
#include <rime_api.h>
#include <dlfcn.h>
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
auto* api = rime_get_api();
RimeSessionId sid;
using std::string;

void Check(bool ok, const string& message) {
  if (!ok) throw std::runtime_error(message);
}
string Raw() {
  auto* s = api->get_input(sid);
  return s ? s : "";
}
string Commit() {
  RIME_STRUCT(RimeCommit, c);
  if (!api->get_commit(sid, &c)) return {};
  string text(c.text);
  api->free_commit(&c);
  return text;
}
std::vector<string> Menu(bool expect_no_comments = false, std::vector<string>* comments = nullptr) {
  const auto raw = Raw();
  const bool shortcut = !raw.empty() && raw.front() == '\\' && !api->get_option(sid, "incognito");
  const size_t limit = shortcut ? 13 + (raw == "\\" ? 3 : 0) : 12;  // synthetic fixture
  std::vector<string> menu;
  RimeCandidateListIterator iter{};
  if (api->candidate_list_begin(sid, &iter)) {
    while (api->candidate_list_next(&iter)) {
      const string comment = iter.candidate.comment ? iter.candidate.comment : "";
      if ((expect_no_comments || shortcut) && !comment.empty()) {
        api->candidate_list_end(&iter);
        throw std::runtime_error(raw + ": unexpected candidate comment: " + comment);
      }
      if (comments) comments->push_back(comment);
      menu.emplace_back(iter.candidate.text);
      Check(menu.size() <= limit, raw + ": too many candidates");
    }
    api->candidate_list_end(&iter);
  }
  return menu;
}
void Key(int code) {
  Check(api->process_key(sid, code, 0), "Unhandled key " + std::to_string(code));
}
void Type(const string& keys) {
  for (char ch : keys) {
    Key(ch);
    Check(Commit().empty(), "Unexpected implicit commit");
  }
}
void First(const string& want, bool expect_no_comments = false) {
  const auto list = Menu(expect_no_comments);
  const string got = list.empty() ? "" : list[0];
  Check(got == want, Raw() + ": wanted " + want + " but got " + got);
}
void Committed(const string& want) {
  const string text = Commit();
  Check(text == want, "Wrong commit: " + text + " expected " + want);
  Check(Raw().empty() && Commit().empty(), "Stale input/commit");
}
constexpr int esc = 0xff1b, back = 0xff08;
constexpr int enter = 0xff0d, kp_enter = 0xff8d;

void Draft(const string& raw, const string& first) {
  Check(Commit().empty(), raw + ": draft committed unexpectedly");
  Check(Raw() == raw, "Expected draft " + raw + " but got " + Raw());
  First(first);
}
void LockedMenu(bool both = false) {
  const auto menu = Menu();
  Check(!menu.empty(), Raw() + ": missing locked menu");
  for (const auto& text : menu) {
    Check(text.rfind("她", 0) == 0, Raw() + ": lost 她 in " + text);
    if (both) Check(text.compare(string("她有权").size(), string("力").size(), "力") == 0,
                    Raw() + ": lost 力 in " + text);
  }
}
void ContinuousRepair() {
  const string base = "tayzqrli";
  auto tap = [&](const string& want) {
    Check(api->select_candidate(sid, 0), "Select repair by global index");
    Draft(base, want);
  };
  Type(base + "/be/");
  Draft(base + "/", "");
  Type("sl");
  Draft(base + "/sl", "她有权力");
  Key(' ');
  Committed("她有权力");

  Type(base);
  First("他有权利");
  Type("/be");
  First("她有权利");
  tap("她有权利");
  LockedMenu();
  Type("/sl");
  First("她有权力");
  LockedMenu();
  Key(' ');
  Committed("她有权力");

  Type(base);
  First("他有权利");  // A real commit ends the previous draft.
  Type("/be");
  tap("她有权利");
  Key(0xff0d);
  Draft(base, "她有权利");
  Type("/sl");
  tap("她有权力");
  Key(0xff0d);
  Draft(base, "她有权力");
  LockedMenu(/*both=*/true);
  Type("de");
  Check(Raw() == base + "de", "Cannot extend locked draft");
  LockedMenu(/*both=*/true);
  Key(back);
  Check(Raw() == base + "d", "Lost the final initial after Backspace");
  LockedMenu(true);
  Key(enter);
  Check(Commit().empty() && Raw() == base + "d", "Return committed a locked completion");
  LockedMenu(true);
  Key(back);
  Draft(base, "她有权力");
  Key(back);
  Draft(base, "她有权利");
  Key(back);
  Draft(base, "他有权利");

  Type("/be/sl");
  Draft(base + "/sl", "她有权力");
  Key(esc);  // Cancel the unselected second repair, not the first lock.
  Draft(base, "她有权利");
  Type("/sl/");
  Draft(base + "/", "");
  Type(" ,.");
  Key(enter);
  Draft(base + "/", "");
  Key(back);  // Remove the pending slash before undoing either lock.
  Draft(base, "她有权力");
  Key(enter);
  Draft(base, "她有权力");
  Key(back);
  Draft(base, "她有权利");
  for (const string suffix : {"/", "/zzzz"}) {
    for (int cancel : {int('/'), esc}) {
      Type(suffix);
      Draft(base + suffix, "");
      Type(" ,.");
      Key(enter);
      Draft(base + suffix, "");
      Key(cancel);
      Draft(base, "她有权利");
    }
  }
  Key(back);
  Draft(base, "他有权利");
  api->clear_composition(sid);
  Draft("", "");
  Type(base);
  Key(' ');
  Committed("他有权利");
  Type(base + "/be1");
  Check(api->highlight_candidate(sid, 1), "Highlight locked alternative");
  Key(' ');
  Committed("她有权利");
  Type(base + "/be1");
  Key(',');
  Committed("她有权利，");
  Type(base + "/be/sl");
  Draft(base + "/sl", "她有权力");
  api->commit_composition(sid);
  Committed("");  // No implicit repair even after slash locks a previous correction.
  Type(base);
  Draft(base, "他有权利");
  api->clear_composition(sid);
}
void CaretEdits() {
  const string base = "tayzqrli";
  for (int cancel : {int('/'), esc}) {
    Type(base + "/be1/sl");
    api->set_caret_pos(sid, base.size());
    Check(api->get_caret_pos(sid) == base.size(), "Set caret before slash");
    Key(cancel);
    Draft(base, "她有权利");
    Key(back);
    Draft(base, "他有权利");
    Type("/be1de");
    api->set_caret_pos(sid, base.size());
    Key(0xffff);  // Delete the suffix in front of the caret.
    Key(0xffff);
    Draft(base, "她有权利");
    Key(' ');
    Committed("她有权利");
  }
  Type("mm/wp1");
  Draft("mm", "免");
  Type("mm");
  api->set_caret_pos(sid, 2);
  Key(back);
  Key(back);  // remove the locked pair, not the identical pair after it
  api->set_caret_pos(sid, 2);
  Draft("mm", "面");
  Key(back);
  Check(Raw() == "m" && !Menu().empty(), "No predictions after removing the last vowel");
  api->clear_composition(sid);
}
void RepeatedPair() {
  Type("lili/sl");
  const auto choices = Menu();
  Check(choices == std::vector<string>{"力莉", "莉力"} ||
        choices == std::vector<string>{"莉力", "力莉"}, "Expected two repair positions");
  Check(api->highlight_candidate(sid, 1), "Highlight second repair");
  Key(' ');
  Committed(choices[0]);

  Type("lili/sl");
  Check(api->highlight_candidate(sid, 1), "Highlight second repair before slash");
  Key('/');
  Draft("lili/", "");
  Type("sl");
  Check(Menu() == std::vector<string>{"力力"}, "Only the unlocked position may change");
  Type("/xp");  // The next repair cannot overwrite either slash lock.
  Draft("lili/xp", "");
  Key(esc);
  Draft("lili", "力力");
  Key(back);
  Draft("lili", choices[0]);  // Slash locked the global first, not the highlighted repair.
  Type("/xp");
  Check(!Menu().empty(), "Expected a conflicting repair once a position is unlocked");
  Key(esc);
  Draft("lili", choices[0]);
  Type("/sl");
  Key(' ');
  Committed("力力");

  Type("lili/sl");
  Check(api->select_candidate_on_current_page(sid, 1), "Tap second repair on page");
  Draft("lili", choices[1]);
  Type("/sl1");
  Draft("lili", "力力");
  Type("/xp");  // even a *different* target cannot replace either lock
  Draft("lili/xp", "");
  Type("/");
  Key(' ');
  Committed("力力");
  for (int i : {0, 1}) {
    Type("lili/sl");
    Check(Menu() == choices, "Stale repair position");
    Key('1' + i);
    Draft("lili", choices[i]);
    Type("/sl");
    Check(Menu() == std::vector<string>{"力力"}, "Only the other position may change");
    Key(' ');
    Committed("力力");
  }
}
void InitialCandidates() {
  for (char ch = 'a'; ch <= 'z'; ++ch) {
    Type(string(1, ch));
    const auto choices = Menu(true);
    Check(!choices.empty(), "No candidates for initial " + Raw());
    api->clear_composition(sid);
  }
  Type("n");
  const auto first = Menu();
  Check(std::find(first.begin(), first.end(), "你") != first.end(), "Missing 你");
  Type("i");
  Draft("ni", "你");
  Type("h");
  Draft("nih", "你好");
  const auto guesses = Menu();
  Type(",./");
  Draft("nih", "你好");
  Type("c");
  Draft("nihc", "你好");
  Key(back);
  Check(Menu() == guesses, "Lost predictions after returning to an initial");
  api->set_caret_pos(sid, 2);
  Draft("nih", "你");
  Key(' ');  // Move back to the end; no commit of a previously invisible prediction.
  Draft("nih", "你好");
  Key(' ');
  Committed("你好");
  Type("nih");
  Check(api->select_candidate(sid, 1), "Tap prediction");
  Committed(guesses[1]);
  Type("nih");
  Key('2');
  Committed(guesses[1]);
  Type("nih");
  Key(enter);
  Committed("nih");
  Type("nihc");
  api->set_caret_pos(sid, 3);
  Check(Menu().empty(), "Exposed incomplete prefix as a prediction of the whole input");
  api->set_caret_pos(sid, 4);
  Draft("nihc", "你好");
  api->clear_composition(sid);
}
void RawReturn() {
  // English Return is independent of predictions and exact Chinese menus.
  for (const string raw : {"hello", "a", "wx"}) {
    Type(raw);
    Check(Raw() == raw && (Menu().empty() == (raw == "wx")), "Unexpected menu for " + raw);
    Key(enter);
    Committed(raw);
  }
  Type("nihc");
  Check(api->highlight_candidate(sid, 1), "Highlight second Chinese candidate before Return");
  Key(enter);
  Committed("nihc");

  Type("nihc");
  api->set_caret_pos(sid, 2);
  Check(api->get_caret_pos(sid) == 2, "Set middle caret before Return");
  Key(enter);
  Committed("nihc");

  Type("a");
  Key(kp_enter);
  Committed("a");
  Check(!api->process_key(sid, enter, 0), "Empty Return did not pass through");
  Committed("");

  Type("nihc");
  Key(' ');
  Committed("你好");
}
std::vector<string> Lookup(const string& raw) {
  Type(raw);
  auto menu = Menu();
  Check(!menu.empty(), raw + ": missing model candidates");
  api->clear_composition(sid);
  return menu;
}
void Preferred(const string& learned, const string& model) {
  First(learned);
  const auto menu = Menu();
  Check(menu.size() >= 2 && menu[1] == model, Raw() + ": lost model fallback " + model);
  Check(std::count(menu.begin(), menu.end(), learned) == 1, Raw() + ": duplicate preference");
}
string PickAlternative(size_t index, bool digit) {
  const string text = Menu().at(index);
  if (digit) Key('1' + index);
  else Check(api->select_candidate(sid, index), "Tap ordinary candidate");
  Committed(text);
  return text;
}
void EmojiExtras() {
  Check(api->get_option(sid, "emoji"), "Emoji not enabled by default");
  const auto initial = Lookup("nihc");
  api->set_option(sid, "emoji", False);
  auto plain = Lookup("nihc");
  Check(plain.front() == "你好" && std::find(plain.begin(), plain.end(), "👋") == plain.end(),
        "Emoji switch did not restore the plain Chinese menu");
  const auto longer = Lookup("gsmbdeqrli");
  api->set_option(sid, "emoji", True);
  plain.insert(plain.begin() + 1, {"👋", "👋🏻"});
  if (plain.size() > 12) plain.resize(12);
  Check(initial == plain && Lookup("nihc") == initial, "Wrong emoji order or model fallback");
  Check(Lookup("gsmbdeqrli") == longer, "Matched 公民 inside 公民的权利");

  Type("nihc");
  Check(PickAlternative(2, false) == "👋🏻", "Wrong emoji on tap");
  Type("nihc");
  Key('2');
  Committed("👋");
  Type("nihc");
  Key(' ');
  Committed("你好");
  Type("nihc");
  Check(api->highlight_candidate(sid, 1), "Highlight emoji before Return");
  Key(enter);
  Committed("nihc");

  auto no_emoji = [](const string& raw) {
    Draft(raw, "她有权利");
    const auto menu = Menu();
    Check(std::find(menu.begin(), menu.end(), "💡") == menu.end(), raw + ": emoji in repair or lock");
  };
  Type("tayzqrli/be");
  no_emoji("tayzqrli/be");
  Check(api->select_candidate(sid, 0), "Lock mapped repair");
  no_emoji("tayzqrli");
  api->clear_composition(sid);
}
void SlashPunctuation() {
  Type("/");
  std::vector<string> comments;
  const auto menu = Menu(false, &comments);
  Check(Raw() == "/" && menu.size() >= 2 && menu[0] == "、" && menu[1] == "/",
        "Slash without a draft did not offer native punctuation");
  api->clear_composition(sid);

  // Only the two width labels may disappear; preserve e.g. 〔符号〕 if present.
  Check(api->select_schema(sid, "punct_control"), "Select unfiltered punctuation control");
  Type("/");
  std::vector<string> native;
  Check(Menu(false, &native) == menu, "Echo changed the native slash choices");
  for (auto& label : native) {
    if (label == "〔全角〕" || label == "〔半角〕") label.clear();
  }
  Check(comments == native, "Slash comments differ from native minus width labels");
  api->clear_composition(sid);
}
void ShortcutExtras() {
  // Neither unprefixed input nor incognito may surface any of the synthetic rows.
  auto no_shortcut = [] {
    Check(Commit().find("样例") == string::npos, "Implicit shortcut expansion");
    for (const auto& text : Menu())
      Check(text.find("样例") == string::npos, "Unexpected private shortcut");
    api->clear_composition(sid);
  };
  Type("qa");
  no_shortcut();
  api->set_option(sid, "incognito", True);
  // The normal punctuator may handle the backslash when shortcuts are disabled.
  api->process_key(sid, '\\', 0);
  no_shortcut();
  for (char ch : string("\\qa")) api->process_key(sid, ch, 0);
  no_shortcut();
  api->set_option(sid, "incognito", False);

  const std::vector<string> all = {
      "样例 home", "样例 Z", "样例 A", "样例 red", "样例 blue", "样例 green", "样例 gold",
      "样例 pink", "样例 gray", "样例 white", "样例 black", "样例 B", "样例 low", "、", "\\", "＼"};
  Type("\\");
  Check(Raw() == "\\" && Menu() == all, "Expected all shortcuts in weight order before punctuation");
  RIME_STRUCT(RimeContext, context);
  Check(api->get_context(sid, &context), "Get backslash preedit");
  const string preedit = context.composition.preedit ? context.composition.preedit : "";
  api->free_context(&context);
  Check(preedit == "\\", "Backslash preedit replaced by a candidate: " + preedit);
  Type("h");
  Check(Raw() == "\\h" && Menu() == std::vector<string>{"样例 home"}, "Expected only home for \\h");
  Key(back);
  Draft("\\", all.front());
  Check(Menu() == all, "Backspace did not restore all shortcuts and punctuation");
  Key(esc);
  Draft("", "");
  for (size_t i = 12; i < all.size(); ++i) {
    Type("\\");
    Check(api->select_candidate(sid, i), "Global backslash selection " + std::to_string(i));
    Committed(all[i]);
  }
  for (char key : {' ', '1'}) {
    Type("\\h");
    Key(key);
    Committed("样例 home");
  }
  Type("\\h");
  Check(api->select_candidate(sid, 0), "Tap prefix completion");
  Committed("样例 home");
  Type("\\h");
  Key(enter);
  Committed("\\h");
  Type("\\h");
  Key(esc);
  Draft("", "");
  Type("\\x");
  Draft("\\x", "");
  Key(' ');
  Draft("\\x", "");
  Key(esc);
  Draft("", "");

  const std::vector<string> q = {"样例 Z", "样例 A", "样例 B", "样例 low"};
  Type("\\q");
  Check(Menu() == q, "Expected four weight-ordered matches for \\q");
  Key(' ');
  Committed("样例 Z");
  Type("\\qa");
  Check(Menu() == std::vector<string>{"样例 Z", "样例 A", "样例 low"},
        "Expected exact shortcut choices in stable descending weight order");
  Key(back);
  Draft("\\q", q.front());
  Check(Menu() == q, "Backspace did not restore all \\q matches");
  Type("b");
  Draft("\\qb", "样例 B");
  Key(' ');
  Committed("样例 B");
  Type("\\qa");
  Key(esc);
  Draft("", "");
  Type("\\qa");
  Key(' ');
  Committed("样例 Z");
  Type("\\qa");
  Key('2');
  Committed("样例 A");
  Type("\\qa");
  Check(api->select_candidate_on_current_page(sid, 2), "Tap shortcut");
  Committed("样例 low");
  Type("\\qa");
  Key(enter);
  Committed("\\qa");
  for (const string raw : {"\\", "\\h", "\\qa"}) {
    Type(raw);
    api->process_key(sid, ',', 0);
    Check(Commit().find("样例") == string::npos, "Punctuation expanded a shortcut");
    api->clear_composition(sid);
    Type(raw);
    api->commit_composition(sid);
    Committed("");
  }
}
void LearnWithExtras() {
  Type("nihc");
  const auto model = Menu();
  Check(model.at(1) == "👋" && model.at(2) == "👋🏻", "Missing emoji with learning enabled");
  PickAlternative(0, false);
  Check(Lookup("nihc") == model, "Selecting model first changed ranking");
  Type("nihc");
  const auto preferred = PickAlternative(3, false);  // First Chinese alternative after the emoji.
  Type("nihc");
  Preferred(preferred, "你好");
  const auto learned = Menu();
  Check(learned.at(2) == "👋" && learned.at(3) == "👋🏻", "Missing emoji after nonfirst 你好");
  PickAlternative(2, true);
  Check(Lookup("nihc") == learned, "Emoji selection displaced a learned preference");
  Type("\\qa");
  const auto shortcuts = Menu();
  PickAlternative(2, false);
  Check(Lookup("\\qa") == shortcuts, "Shortcut selection changed weight order");
}
void SeedPreference() {
  const string base = "tayzqrli";
  const auto longer = Lookup(base + "de");
  const auto other = Lookup("gsmbdeqrli");
  Type(base + "/be1");
  Draft(base, "她有权利");
  Key(back);
  Draft(base, "他有权利");
  Type("/be/sl");
  api->commit_composition(sid);  // An abandoned repair is not a selection.
  Committed("");

  Type("nihc");
  const auto original = Menu();
  Check(api->highlight_candidate(sid, 1), "Highlight before English commit");
  Key(enter);
  Committed("nihc");
  Check(Lookup("nihc") == original, "Learned from English Return");
  Type("nihc");
  Check(api->highlight_candidate(sid, 1), "Highlight before direct commit");
  api->commit_composition(sid);
  Committed(original.at(1));
  Check(Lookup("nihc") == original, "Learned from a highlight without selection");

  Type(base);
  First("他有权利");
  Type("/be/sl");
  Draft(base + "/sl", "她有权力");
  Key(' ');
  Committed("她有权力");
  Check(Lookup(base + "de") == longer, "Preference leaked into a longer input");
  Check(Lookup("gsmbdeqrli") == other, "Preference leaked into another code");
}
void Learning(const string& mode) {
  const string base = "tayzqrli", model = "他有权利", learned = "她有权力";
  if (mode == "seed") return SeedPreference();
  Type(base);
  if (mode == "disabled" || mode == "forgotten" || mode == "protected") {
    First(model);
    if (mode != "forgotten") {
      PickAlternative(1, false);
      Type(base);
      First(model);
    }
    return;
  }
  if (mode == "implicit") {
    First(model);
    Check(api->highlight_candidate(sid, 1), "Highlight before slash punctuation");
    Key('/');
    Commit();
    api->clear_composition(sid);
    Type(base);
    First(model);
    return;
  }
  Preferred(learned, model);
  if (mode == "recall") {
    Check(api->delete_candidate(sid, 1), "Ignore forget of the model fallback");
    Key(' ');
    Committed(learned);
    for (const auto* flag : {"incognito", "no_learning"}) {
      api->set_option(sid, flag, True);
      Type(base);
      First(model);
      PickAlternative(1, false);
      api->set_option(sid, flag, False);
    }
    Type(base + "de");
    api->set_caret_pos(sid, base.size());
    Key(0xffff);
    Key(0xffff);
    Preferred(learned, model);
    // /xp changes 力 back to 利, preserving the learned 她, not the model's 他.
    Type("/xp");
    Draft(base + "/xp", "她有权利");
    Check(api->select_candidate(sid, 0), "Tap repair of learned first");
    Draft(base, "她有权利");
    Key(back);
    Draft(base, learned);
    Type("/xp1");
    Draft(base, "她有权利");
    api->clear_composition(sid);
    Type(base);
    Preferred(learned, model);
    api->clear_composition(sid);

    Type("nihc");
    First("你好");
    const auto tap = PickAlternative(1, false);
    Type("nihc");
    Preferred(tap, "你好");
    const auto digit = PickAlternative(2, true);
    Type("nihc");
    Preferred(digit, "你好");  // Latest explicit choice wins.
  } else if (mode == "no-correction") {
    Type("/xp");
    Key(' ');
    Committed("她有权利");
    Type(base);
    Preferred(learned, model);
    api->clear_composition(sid);

    // Selection still works up to eight double-pinyin pairs, not nine.
    const string eight = base + base;
    const auto nine = Lookup(eight + "de");
    Type(eight);
    const auto first = Menu().at(0);
    const auto pick = PickAlternative(1, false);
    Type(eight);
    Preferred(pick, first);
    Type("de");
    Check(Menu() == nine, "Extended input retained an eight-character preference");
    PickAlternative(1, true);
    Check(Lookup(eight + "de") == nine, "Learned a nine-character selection");
  } else if (mode == "no-selection") {
    PickAlternative(2, true);
    Type(base);
    Preferred(learned, model);
    api->clear_composition(sid);
    Type("mm/wp1");  // Wanxiang's two-key auxiliary code for 免.
    Draft("mm", "免");
    Key(' ');
    Committed("免");
    Type("mm");
    Preferred("免", "面");
  } else {
    Check(mode == "forget", "Unknown mode: " + mode);
    Check(api->delete_candidate(sid, 0), "Delete learned first");
    Draft(base, model);
  }
}
void Run(const string& mode) {
  if (mode == "extras") {
    EmojiExtras();
    return ShortcutExtras();
  }
  if (mode == "extras-learn") return LearnWithExtras();
  if (mode != "normal" && mode != "custom" && mode != "broken") return Learning(mode);
  const string keys = "gsmbdeqrli";
  Type(keys);
  if (mode == "broken") {
    First("");
    Type(" ");
    Check(Raw() == keys, "Missing resources caused implicit commit");
    Key(esc);
    return;
  }
  if (mode == "custom") {
    Key(back);
    Draft("gsm", "");
    Type("b");
    Check(Raw() == "gsmb", "Length override not applied");
    First("公民");
    Check(Menu().size() == 2, "Candidate override not applied");
    Key('/');
    Check(Commit() == "公民" && Raw() == "/", "Slash not returned to punctuator");
    First("、");
    Key('2');
    Committed("/");
    return;
  }
  First("公民的权利");
  auto menu = Menu(/*expect_no_comments=*/true);
  Check(menu.size() == 12, "Expected 12 choices");
  Check(api->select_candidate(sid, 7), "Global index");
  Committed(menu[7]);
  Type(keys + "/sl");
  First("公民的权力", /*expect_no_comments=*/true);
  Type(",.");
  Key(0xff0d);
  Draft(keys + "/sl", "公民的权力");
  Key(' ');
  Committed("公民的权力");
  ContinuousRepair();
  CaretEdits();
  RepeatedPair();
  Type(keys);
  api->set_caret_pos(sid, 4);
  Key(',');
  Committed("公民的权利，");
  Type(keys + "/sl");
  api->commit_composition(sid);  // e.g. switching to the number keyboard
  Committed("");
  Type("nih");
  api->commit_composition(sid);
  Committed("");
  Type(keys);
  api->commit_composition(sid);
  Committed("公民的权利");
  Type(keys + "/sl");
  api->process_key(sid, 0xffe2, 0);  // Shift_R press / release
  api->process_key(sid, 0xffe2, 1 << 30);
  Committed("");
  Check(api->get_option(sid, "ascii_mode"), "Shift did not switch to ASCII");
  api->set_option(sid, "ascii_mode", False);
  Type(keys + "/sl/");
  Draft(keys + "/", "");
  Key(esc);
  Draft(keys, "公民的权力");
  Key(back);
  Draft(keys, "公民的权利");
  Type("/sl");
  Key(esc);
  Draft(keys, "公民的权利");
  Key(back);
  First("公民的权利");
  Type(",/");
  Check(Raw() == "gsmbdeqrl", "Incomplete pair");
  Type("i");
  Key(' ');
  Committed("公民的权利");
  Type("nihc");
  First("你好");
  Key(',');
  Committed("你好，");
  Type("nihc");
  Key('1');
  Committed("你好");
  Type("nih");
  Key(esc);
  Check(Raw().empty() && Commit().empty(), "Cancel incomplete");
  api->set_option(sid, "ascii_mode", True);
  api->process_key(sid, 'a', 0);
  Check(Raw().empty() && Menu().empty(), "ASCII intercepted");
  api->set_option(sid, "ascii_mode", False);
  InitialCandidates();
  RawReturn();
  SlashPunctuation();  // Switches schemas; run last.
}
}  // namespace

int main(int argc, char** argv) try {
  Check(argc == 5, "Need plugin shared-dir user-dir mode");
  if (!dlopen(argv[1], RTLD_NOW | RTLD_LOCAL)) throw std::runtime_error(dlerror());
  const char* modules[] = {"default", "echo", nullptr};
  RIME_STRUCT(RimeTraits, traits);
  traits.shared_data_dir = argv[2];
  traits.user_data_dir = argv[3];
  traits.app_name = "rime.echo-test";
  traits.log_dir = "";
  traits.min_log_level = 2;
  traits.modules = modules;
  api->setup(&traits);
  Check(api->find_module("echo"), "Module not registered");
  api->initialize(&traits);
  if (api->start_maintenance(True)) api->join_maintenance_thread();
  sid = api->create_session();
  Check(sid && api->select_schema(sid, "echo_flypy"), "Echo schema selection");
  Run(argv[4]);
  api->destroy_session(sid);
  api->finalize();
  std::cout << "librime " << api->get_version() << " / " << argv[4] << ": PASS\n";
} catch (const std::exception& e) {
  std::cerr << "FAIL: " << (argc == 5 ? argv[4] : "setup") << ": " << e.what() << '\n';
  return 1;
}
