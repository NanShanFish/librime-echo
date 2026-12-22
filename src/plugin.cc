// librime extension. No Android or frontend API on the input path.
#include "decoder.h"
#include <rime/common.h>
#include <rime/config.h>
#include <rime/context.h>
#include <rime/engine.h>
#include <rime/filter.h>
#include <rime/key_event.h>
#include <rime/processor.h>
#include <rime/schema.h>
#include <rime/translation.h>
#include <rime/translator.h>
#include <rime_api.h>
#include "personal.h"
#include "extras.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <stdexcept>

namespace {
using namespace rime;
namespace fs = std::filesystem;

struct Settings {
  int candidates = 12, length = 48, threads = 3;
  bool correction = true, emoji = false, shortcuts = false, initial_candidates = false;
  bool enable_user_dict = false, learn_correction = true, learn_selection = true,
       learn_auto_commit = false;
  string directory = "echo", user_dict = "echo";

  explicit Settings(const Ticket& ticket) {
    auto* c = ticket.schema ? ticket.schema->config() : nullptr;
    if (!c) return;
    const auto prefix = ticket.name_space + "/";
    c->GetString(prefix + "directory", &directory);
    c->GetInt(prefix + "max_candidates", &candidates);
    c->GetInt(prefix + "max_length", &length);
    c->GetInt(prefix + "threads", &threads);
    c->GetBool(prefix + "correction", &correction);
    c->GetBool(prefix + "emoji", &emoji);
    c->GetBool(prefix + "shortcuts", &shortcuts);
    c->GetBool(prefix + "initial_candidates", &initial_candidates);
    c->GetBool(prefix + "enable_user_dict", &enable_user_dict);
    c->GetString(prefix + "user_dict", &user_dict);
    c->GetBool(prefix + "learn_correction", &learn_correction);
    c->GetBool(prefix + "learn_selection", &learn_selection);
    c->GetBool(prefix + "learn_auto_commit", &learn_auto_commit);
    enable_user_dict = enable_user_dict && echo::Personal::ValidName(user_dict);
    length = std::clamp(length, 1, 48);
    candidates = std::clamp(candidates, 1, 12);
    threads = std::clamp(threads, 1, 4);
  }
};

// Keep the native punctuation table, including its shape-specific order. The
// two width labels overlap the text in themes using overlay comments.
class PlainPunctuation final : public Translation {
 public:
  explicit PlainPunctuation(an<Translation> source) : source_(std::move(source)) {
    set_exhausted(source_->exhausted());
  }
  bool Next() override {
    const bool advanced = source_->Next();
    set_exhausted(source_->exhausted());
    return advanced;
  }
  an<Candidate> Peek() override {
    auto item = source_->Peek();
    if (item && item->type() == "punct") {
      const auto label = item->comment();
      if (label == "〔全角〕" || label == "〔半角〕")
        return New<ShadowCandidate>(item, item->type(), "", "", false);
    }
    return item;
  }
 private:
  an<Translation> source_;
};

class EchoPunctuation final : public Filter {
 public:
  using Filter::Filter;
  bool AppliesToSegment(Segment* seg) override {
    return seg->HasTag("punct") || seg->HasTag("punct_number");
  }
  an<Translation> Apply(an<Translation> input, CandidateList*) override {
    return New<PlainPunctuation>(std::move(input));
  }
};

// All matches in a size-bounded table are reachable. Allocate candidates only
// as Rime requests pages, independently of the model's beam width.
class ShortcutList final : public Translation {
 public:
  ShortcutList(const string& raw, std::vector<string> rows)
      : raw_(raw), rows_(std::move(rows)) { set_exhausted(rows_.empty()); }

  bool Next() override {
    if (exhausted()) return false;
    current_.reset();
    set_exhausted(++index_ == rows_.size());
    return true;
  }
  an<Candidate> Peek() override {
    if (!exhausted() && !current_) {
      current_ = New<SimpleCandidate>("echo_shortcut", 0, raw_.size(), rows_[index_], "", raw_);
      current_->set_quality(1.0);  // Bare backslash also has native punctuation.
    }
    return current_;
  }
 private:
  string raw_;
  std::vector<string> rows_;
  size_t index_ = 0;
  an<Candidate> current_;
};

// Unlike the model these tables never fall back to shared assets.
void LoadExtras(echo::Extras& data, bool emoji, bool shortcuts) {
  std::array<char, 4096> root{};
  rime_get_api()->get_user_data_dir_s(root.data(), root.size());
  if (root.front() && !root.back()) data.Load(fs::u8path(root.data()), emoji, shortcuts);
}

// A model is one bundle: don't combine a partial user update with shared files.
fs::path Bundle(const string& name) {
  if (name.empty() || name == "." || name == ".." || name.size() > 128 ||
      name.find_first_of("/\\:") != string::npos || name.find('\0') != string::npos)
    throw std::runtime_error("Invalid model directory");
  auto* api = rime_get_api();
  for (auto get : {api->get_user_data_dir_s, api->get_shared_data_dir_s}) {
    std::array<char, 4096> buf{};
    get(buf.data(), buf.size());
    if (!buf.front() || buf.back()) continue;
    auto root = fs::u8path(buf.data());
    auto dir = root / fs::u8path(name);
    if (!fs::exists(dir)) continue;
    if (!fs::is_directory(dir) || fs::is_symlink(dir)) break;
    for (auto file : {"lex.bin", "vectors.bin", "encoder.onnx"}) {
      auto path = dir / file;
      if (fs::is_symlink(path) || !fs::is_regular_file(path))
        throw std::runtime_error("Incomplete model bundle");
    }
    return dir;
  }
  throw std::runtime_error("No model bundle");
}

// One draft per translator/session. Positions are double-pinyin pair indices,
// never offsets in the UTF-8 display string. Nothing is saved in Rime options.
struct Draft {
  struct Edit { size_t position, code_length; };
  echo::Row locks;
  std::vector<Edit> edits;
  string previous;

  void Lock(const string& code, echo::Patch patch) {
    previous = code;
    locks.resize(code.size() / 2);
    locks[patch.position] = patch.cp;
    edits.push_back({patch.position, code.size()});
  }

  bool Undo(size_t length) {
    // Delete any keys typed after the correction before undoing the correction.
    if (edits.empty() || edits.back().code_length != length) return false;
    locks[edits.back().position] = 0;
    edits.pop_back();
    if (edits.empty()) previous.clear();
    return true;
  }

  void Track(const string& raw, size_t caret) {
    if (edits.empty() || raw == previous) return;  // moving the caret is safe
    // For repeated keys a common prefix alone is ambiguous: deleting the
    // first 'mm' of 'mmmm' must not transfer its lock to the following 'mm'.
    // After deletion the caret is at the edit; after insertion it follows it.
    const size_t added = raw.size() > previous.size() ? raw.size() - previous.size() : 0;
    const size_t boundary = std::min({caret - std::min(caret, added), previous.size(), raw.size()});
    size_t kept = 0;
    while (kept < boundary && previous[kept] == raw[kept]) ++kept;
    kept -= kept % 2;
    previous = raw;
    if (kept >= locks.size() * 2) return;
    locks.resize(kept / 2);
    edits.erase(std::remove_if(edits.begin(), edits.end(), [kept](const Edit& e) {
      return e.position >= kept / 2;
    }), edits.end());
    for (auto& e : edits) e.code_length = std::min(e.code_length, kept);
    if (edits.empty()) previous.clear();
  }
};

// Keep the exact repair with its candidate: indices can change when paging,
// and two copies of the same syllable may require different repairs.
struct EchoCandidate final : SimpleCandidate {
  EchoCandidate(const Segment& seg, const string& text, const string& raw,
                const an<Draft>& draft, echo::Patch patch)
      : SimpleCandidate(patch.cp ? "echo_tiger" : "echo", seg.start, seg.end, text, "", raw),
        draft(draft), patch(patch) {}
  an<Draft> draft;
  echo::Patch patch;
  bool implicit = false;
};

class EchoTranslator final : public Translator {
 public:
  explicit EchoTranslator(const Ticket& ticket) : Translator(ticket), cfg_(ticket) {
    track_ = engine_->context()->update_notifier().connect([this](Context* ctx) {
      draft_->Track(ctx->input(), ctx->caret_pos());
      // A hidden caret-prefix menu may become the full input after cancel or
      // Delete. Rime caches the identical prefix even though it is now complete.
      const bool prefix = ctx->caret_pos() != ctx->input().size();
      if (!ctx->input().empty() && !prefix && ctx->composition().input() == ctx->input() &&
          (!ctx->HasMenu() || was_prefix_))
        ctx->ClearNonConfirmedComposition();
      was_prefix_ = prefix;
    }, boost::signals2::at_front);
    auto* ctx = engine_->context();
    if (cfg_.enable_user_dict)
      commit_ = ctx->commit_notifier().connect([this](Context* c) { OnCommit(c); });
    forget_ = ctx->delete_notifier().connect([this](Context* c) { OnForget(c); });
  }

  an<Translation> Query(const string& input, const Segment& seg) override {
    if (!seg.HasTag("abc") || input.empty()) return nullptr;
    auto* ctx = engine_->context();
    const auto& raw = ctx->input();
    if (!raw.empty() && raw.front() == '\\') {
      if (!cfg_.shortcuts || seg.start != 0 || input != raw ||
          !echo::Personal::EditorPermits(ctx)) return nullptr;
      if (!shortcuts_) {
        shortcuts_ = std::make_unique<echo::Extras>();
        LoadExtras(*shortcuts_, false, true);
      }
      auto rows = shortcuts_->Shortcuts(raw);
      if (rows.empty()) return nullptr;
      return New<ShortcutList>(raw, std::move(rows));
    }
    if (failed_) return nullptr;
    if ((!draft_->edits.empty() || raw.find('/') != string::npos) &&
        (seg.start != 0 || seg.end != raw.size())) return nullptr;
    auto slash = input.find('/');
    bool tiger = slash != string::npos;
    size_t n = tiger ? slash : input.size();
    const bool partial = n % 2 != 0;
    if (!n || n > static_cast<size_t>(2 * cfg_.length) ||
        (partial && (!cfg_.initial_candidates || tiger || seg.start || input != raw)) ||
        (tiger && (!cfg_.correction || input.size() == n + 1))) return nullptr;
    try {
      if (!net_) {
        auto dir = Bundle(cfg_.directory);
        lex_ = std::make_unique<echo::Lexicon>((dir / "lex.bin").u8string());
        net_ = echo::OpenModel((dir / "encoder.onnx").u8string(),
                              (dir / "vectors.bin").u8string(), cfg_.threads);
      }
      const auto code = input.substr(0, n);
      string preferred;
      if (seg.start == 0 && input == raw && cfg_.enable_user_dict &&
          echo::Personal::Allowed(engine_->context(), code)) {
        if (!opened_) {
          opened_ = true;
          personal_ = echo::Personal::Open(cfg_.user_dict);
        }
        if (personal_) preferred = personal_->Recall(code);
      }
      std::vector<echo::Patch> changes;
      auto texts = partial ? lex_->Complete(input, *net_, cfg_.candidates, draft_->locks)
                           : lex_->Decode(input, *net_, cfg_.candidates, draft_->locks, &changes, preferred);
      if (texts.empty()) return nullptr;
      const bool decorate = cfg_.emoji && ctx->get_option("emoji") && !tiger && !partial &&
                            draft_->edits.empty() && seg.start == 0 && input == raw;
      if (decorate && !emoji_) {
        emoji_ = std::make_unique<echo::Extras>();
        LoadExtras(*emoji_, true, false);
      }
      // Derived rows are never EchoCandidate: no repair, lock or learning.
      auto result = New<FifoTranslation>();
      int room = cfg_.candidates;
      std::vector<string> added;
      for (size_t i = 0; i < texts.size() && room; ++i) {
        result->Append(New<EchoCandidate>(seg, texts[i], input, draft_,
                                          tiger ? changes.at(i) : echo::Patch{}));
        --room;
        if (!decorate) continue;
        for (const auto& symbol : emoji_->Emoji(texts[i])) {
          if (!room) break;
          if (std::find(added.begin(), added.end(), symbol) != added.end() ||
              std::find(texts.begin(), texts.end(), symbol) != texts.end()) continue;
          result->Append(New<SimpleCandidate>("echo_emoji", seg.start, seg.end, symbol, "", input));
          added.push_back(symbol);
          --room;
        }
      }
      return result;
    } catch (const std::exception&) {
      // A broken bundle must not crash the IME or reload on every key. No key logs.
      failed_ = true;
      net_.reset();
      lex_.reset();
      std::fputs("librime-echo: decoder unavailable; verify bundle and reload schema\n", stderr);
      return nullptr;
    }
  }

 private:
  an<EchoCandidate> WholeChoice(Context* ctx) const {
    if (!personal_ || ctx->composition().size() != 1 || ctx->caret_pos() != ctx->input().size())
      return nullptr;
    auto choice = As<EchoCandidate>(ctx->GetSelectedCandidate());
    if (!choice || choice->draft != draft_ || choice->preedit() != ctx->input()) return nullptr;
    return choice;
  }

  void OnCommit(Context* ctx) {
    // Engine::OnSelect confirms before calling Commit. A mere highlight followed
    // by a frontend commit, or a tap that only locks a repair, is not a choice.
    auto choice = WholeChoice(ctx);
    if (!choice || choice->implicit || ctx->composition().back().status != Segment::kConfirmed ||
        ctx->GetCommitText() != choice->text()) return;
    const auto code = ctx->input().substr(0, ctx->input().find('/'));
    if (!echo::Personal::Allowed(ctx, code)) return;
    const bool corrected = choice->patch.cp || !draft_->edits.empty();
    const bool alternative = ctx->composition().back().selected_index != 0;
    const bool learn = corrected ? cfg_.learn_correction
                                 : (alternative ? cfg_.learn_selection : cfg_.learn_auto_commit);
    if (learn) personal_->Save(code, choice->text());
  }

  void OnForget(Context* ctx) {
    // Context::DeleteCandidate highlights the target before notifying us.
    // A failed delete must not turn the next Space into a choice of that item.
    auto target = ctx->GetSelectedCandidate();
    if (!target || (!As<EchoCandidate>(target) && target->type() != "echo_shortcut" &&
                    target->type() != "echo_emoji")) return;
    auto& index = ctx->composition().back().selected_index;
    if (index) {
      index = 0;
      return;
    }
    auto choice = WholeChoice(ctx);
    if (!choice || choice->patch.cp || !draft_->edits.empty() ||
        !echo::Personal::Allowed(ctx, ctx->input())) return;
    if (personal_->Save(ctx->input(), choice->text(), true)) ctx->RefreshNonConfirmedComposition();
  }

  Settings cfg_;
  an<Draft> draft_ = New<Draft>();
  bool opened_ = false, was_prefix_ = false;
  std::shared_ptr<echo::Personal> personal_;
  std::unique_ptr<echo::Extras> emoji_, shortcuts_;
  boost::signals2::scoped_connection track_, commit_, forget_;
  bool failed_ = false;
  std::unique_ptr<echo::Lexicon> lex_;
  std::unique_ptr<echo::Projector> net_;
};

// Keep one unconverted Rime segment even when a pair is incomplete. Selection,
// paging, preedit and commit remain native (selector + express_editor).
class EchoProcessor final : public Processor {
 public:
  explicit EchoProcessor(const Ticket& ticket) : Processor(ticket), cfg_(ticket) {
    auto* context = engine_->context();
    // Both the Rime C API (a tap) and selector (a digit) call Context::Select.
    // Bracket Engine::OnSelect: for this selection only, let Rime confirm the
    // segment without sending it to the editor. Then recompose the base keys.
    before_ = context->select_notifier().connect([this](Context* ctx) {
      if (finishing_) return;
      const auto& raw = ctx->input();
      const auto slash = raw.find('/');
      if (slash == string::npos) return;
      const auto base = raw.substr(0, slash);
      if (!LockRepair(ctx->GetSelectedCandidate(), raw, base)) return;
      resume_ = base;
      restore_auto_ = ctx->get_option("_auto_commit");
      if (restore_auto_) ctx->set_option("_auto_commit", false);
    }, boost::signals2::at_front);
    after_ = context->select_notifier().connect([this](Context* ctx) {
      if (resume_.empty()) return;
      string base;
      base.swap(resume_);
      ctx->composition().clear();
      if (restore_auto_) ctx->set_option("_auto_commit", true);
      ctx->set_input(base);
    });
    // A direct frontend commit (e.g. switching keyboards) is not a Space.
    guard_ = context->commit_notifier().connect([this](Context* ctx) {
      const auto& raw = ctx->input();
      if (cfg_.shortcuts && !raw.empty() && raw.front() == '\\') {
        auto chosen = ctx->GetSelectedCandidate();
        if (!ShortcutChoice(ctx, chosen) || ctx->composition().back().status != Segment::kConfirmed)
          ctx->Clear();
        return;
      }
      if (raw.empty() || raw.front() < 'a' || raw.front() > 'z') return;
      if (ctx->caret_pos() != raw.size() || !ctx->GetSelectedCandidate() ||
          (raw.find('/') != string::npos && !finishing_) ||
          (raw.size() % 2 && raw.find_first_not_of("abcdefghijklmnopqrstuvwxyz") == string::npos &&
           ctx->composition().back().status != Segment::kConfirmed)) ctx->Clear();
    }, boost::signals2::at_front);
  }

  ProcessResult ProcessKeyEvent(const KeyEvent& key) override {
    if (key.release() || key.ctrl() || key.alt() || key.super()) return kNoop;
    auto* ctx = engine_->context();
    if (ctx->get_option("ascii_mode")) return kNoop;
    const auto& raw = ctx->input();
    if (cfg_.shortcuts && ((raw.empty() && key.keycode() == '\\') ||
                           (!raw.empty() && raw.front() == '\\')))
      return Shortcut(ctx, key);
    if (!raw.empty() && (raw.front() < 'a' || raw.front() > 'z')) return kNoop;
    const auto slash = raw.find('/');
    const bool tiger = slash != string::npos;
    int ch = key.keycode();
    if (ch == '/' && !raw.empty()) {
      if (tiger) {
        // A second slash accepts the global first repair and starts the next
        // one in a single update. Never commit or decode an intermediate base.
        auto next = raw.substr(0, slash);
        if (ctx->caret_pos() == raw.size() && ctx->HasMenu() &&
            LockRepair(ctx->composition().back().GetCandidateAt(0), raw, next))
          next += '/';
        ctx->set_input(next);  // No valid repair: cancel just this suffix.
      } else if (raw.size() % 2 == 0 && ctx->caret_pos() == raw.size() && ctx->HasMenu()) {
        if (!cfg_.correction) {
          // Slash is also an abc delimiter; finish the phrase before punctuator.
          auto choice = As<EchoCandidate>(ctx->GetSelectedCandidate());
          if (choice) choice->implicit = true;
          ctx->ConfirmCurrentSelection();
          if (choice) choice->implicit = false;
          return kNoop;
        }
        ctx->PushInput('/');
      }
      return kAccepted;
    }
    if (ch >= 'a' && ch <= 'z' && !key.shift()) {
      const auto limit = tiger ? slash + 5 : static_cast<size_t>(2 * cfg_.length);
      if (raw.size() < limit && (!tiger || ctx->caret_pos() == raw.size()))
        ctx->PushInput(static_cast<char>(ch));
      return kAccepted;
    }
    if (raw.empty()) return kNoop;
    if (ch == XK_Escape && tiger) {
      ctx->set_input(raw.substr(0, slash));
      return kAccepted;
    }
    if (ch == XK_BackSpace) {
      if (!tiger && ctx->caret_pos() == raw.size()) {
        auto choice = As<EchoCandidate>(ctx->GetSelectedCandidate());
        if (choice && choice->draft->Undo(raw.size())) {
          ctx->RefreshNonConfirmedComposition();
          return kAccepted;
        }
      }
      ctx->PopInput();
      return kAccepted;
    }
    if (ch == XK_Return || ch == XK_KP_Enter) {
      // Explicit English commit, not a frontend commit_composition. Use the
      // entire input, even at a middle caret or without a Chinese candidate.
      // A lock also survives a half-typed or unrecognized pair.
      auto draft = locked_draft_.lock();
      if (tiger || (draft && !draft->edits.empty())) return kAccepted;
      if (!key.shift() && std::all_of(raw.begin(), raw.end(),
                                    [](char c) { return c >= 'a' && c <= 'z'; })) {
        engine_->CommitText(raw);
        ctx->Clear();
        return kAccepted;
      }
    }
    // In the middle, Rime only translated the prefix. Never feed that
    // truncated composition to a punctuation key that commits and clears it.
    if (ctx->caret_pos() != raw.size() &&
        ((ch >= 0x20 && ch < 0x7f) || ch == XK_Return || ch == XK_KP_Enter)) {
      ctx->set_caret_pos(raw.size());
      // Don't select from a different menu, especially an unseen completion.
      if ((ch >= '0' && ch <= '9') || (ch == XK_space && !tiger && raw.size() % 2))
        return kAccepted;
    }
    if (ch == XK_space) {
      auto choice = As<EchoCandidate>(ctx->GetSelectedCandidate());
      if (choice && (tiger || !choice->draft->edits.empty())) {
        // Space is explicit and always commits the first complete sentence.
        if (!key.shift()) {
          finishing_ = true;
          ctx->Select(0);
          finishing_ = false;
        }
        return kAccepted;
      }
    }
    // Do not let punctuator or express_editor implicitly confirm a repair or
    // an unfinished code. Digits go to selector only when it has a menu.
    if (tiger || !ctx->HasMenu() || raw.size() % 2) {
      // Never auto-commit a guessed final syllable on punctuation. Explicit
      // Space, number or tap may accept the word as currently displayed.
      if (!tiger && ch == XK_space && !key.shift() && ctx->HasMenu()) return kNoop;
      if (ch >= '0' && ch <= '9' && ctx->HasMenu()) return kNoop;
      if ((ch >= 0x20 && ch < 0x7f) || ch == XK_Return || ch == XK_KP_Enter)
        return kAccepted;
    }
    return kNoop;
  }

 private:
  static bool ShortcutChoice(Context* ctx, const an<Candidate>& item) {
    if (!item || item->start() || item->end() != ctx->input().size()) return false;
    if (item->type() == "punct") return ctx->input() == "\\";
    return item->type() == "echo_shortcut" && item->preedit() == ctx->input() &&
           echo::Personal::EditorPermits(ctx);
  }

  ProcessResult Shortcut(Context* ctx, const KeyEvent& key) {
    const auto& raw = ctx->input();
    const int ch = key.keycode();
    if (raw.empty()) {
      if (key.shift()) return kNoop;
      ctx->PushInput('\\');
    } else if (ch == XK_Escape) {
      ctx->Clear();
    } else if (ch == XK_BackSpace) {
      ctx->PopInput();
    } else if ((ch == XK_Return || ch == XK_KP_Enter) && !key.shift()) {
      engine_->CommitText(raw);
      ctx->Clear();
    } else if (ch >= 'a' && ch <= 'z' && !key.shift()) {
      if (ctx->caret_pos() == raw.size() && raw.size() < 33) ctx->PushInput(ch);
    } else if (ch == XK_space || (ch >= '0' && ch <= '9')) {
      auto choice = ctx->GetSelectedCandidate();
      if (ShortcutChoice(ctx, choice))
        return kNoop;  // selector / express_editor; keep the usual page-relative digits
    } else if (ch < 0x20 || ch >= 0x7f) {
      return kNoop;
    }
    return kAccepted;  // no punctuation-triggered expansion of a private shortcut
  }

  bool LockRepair(const an<Candidate>& candidate, const string& raw, const string& base) {
    auto choice = As<EchoCandidate>(candidate);
    if (!choice || !choice->patch.cp || choice->preedit() != raw) return false;
    choice->draft->Lock(base, choice->patch);
    locked_draft_ = choice->draft;
    return true;
  }

  Settings cfg_;
  bool finishing_ = false, restore_auto_ = false;
  string resume_;
  weak<Draft> locked_draft_;
  boost::signals2::scoped_connection before_, after_, guard_;
};
}  // namespace

static void rime_echo_initialize() {
  auto& registry = rime::Registry::instance();
  registry.Register("echo_processor", new rime::Component<EchoProcessor>);
  registry.Register("echo_translator", new rime::Component<EchoTranslator>);
  registry.Register("echo_punctuation", new rime::Component<EchoPunctuation>);
}
static void rime_echo_finalize() {}
RIME_REGISTER_MODULE(echo)
