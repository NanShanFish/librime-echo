#include "decoder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace echo {
namespace {

constexpr size_t kMaxPairs = 48;
constexpr size_t kMaxWord = 4;
constexpr size_t kLetters = 26;
using Table = std::unordered_map<uint32_t, Row>;
using Slots = std::vector<size_t>;

struct Initial {
  Row row;
  // Indexed by the missing letter (1..26), then by the original pair's slot.
  std::array<Slots, kLetters + 1> slots;
};

struct Edge {
  uint64_t key;
  double logp;
  std::array<uint16_t, kMaxWord> slots;
};

// ELX1 numbers are big endian. Never alias or assume alignment of file data.
uint64_t Read(std::istream& in, size_t width) {
  unsigned char bytes[8];
  in.read(reinterpret_cast<char*>(bytes), width);
  uint64_t value = 0;
  for (size_t i = 0; i < width; ++i) value = (value << 8) | bytes[i];
  return value;
}

uint64_t Key(std::string_view code) {
  uint64_t key = 0;
  for (char c : code) {
    if (c < 'a' || c > 'z') return 0;
    key = (key << 5) + (c - 'a' + 1);
  }
  return key;
}

Table ReadTable(std::istream& in, bool tiger) {
  const size_t count = Read(in, 4);
  if (!count || count > (tiger ? 100000u : 26u * 26u))
    throw std::runtime_error("Invalid ELX1 table size");
  Table table;
  table.reserve(count);
  size_t remaining = 200000;
  for (size_t i = 0; i < count; ++i) {
    const size_t length = Read(in, 2);
    if (tiger ? (length < 1 || length > 4) : length != 2)
      throw std::runtime_error("Invalid ELX1 code length");
    char code[4];
    in.read(code, length);
    const uint32_t key = Key({code, length});
    const size_t width = Read(in, 2);
    if (!key || !width || width > remaining)
      throw std::runtime_error("Invalid ELX1 row");
    remaining -= width;
    Row row(width);
    for (auto& cp : row) {
      cp = Read(in, 4);
      if (!cp || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
        throw std::runtime_error("Invalid ELX1 character");
    }
    if (width > 1) {
      Row sorted = row;
      std::sort(sorted.begin(), sorted.end());
      if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end())
        throw std::runtime_error("Duplicate ELX1 character");
    }
    if (!table.emplace(key, std::move(row)).second)
      throw std::runtime_error("Duplicate ELX1 code");
  }
  return table;
}

std::vector<Edge> ReadEdges(std::istream& in, const Table& groups) {
  static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
  const size_t count = Read(in, 4);
  if (!count || count > 500000) throw std::runtime_error("Invalid ELX1 edge count");
  std::vector<Edge> edges(count);
  uint64_t previous = 0;
  size_t unigrams = 0;
  for (Edge& e : edges) {
    e.key = Read(in, 8);
    const uint64_t bits = Read(in, 8);
    std::memcpy(&e.logp, &bits, sizeof(bits));
    for (auto& slot : e.slots) slot = Read(in, 2);
    // Reject extreme exponents that would swamp log-sum-exp corrections.
    if (!e.key || e.key < previous || e.key >> (10 * kMaxWord) ||
        !std::isfinite(e.logp) || e.logp > 0 || e.logp < -1e6)
      throw std::runtime_error("Invalid ELX1 edge");
    size_t length = 0;
    for (auto key = e.key; key; key >>= 10) ++length;
    if (length == 1 && e.key != previous) ++unigrams;
    previous = e.key;
    for (size_t i = 0; i < length; ++i) {
      const auto pair = (e.key >> (10 * (length - 1 - i))) & 1023;
      const auto group = groups.find(pair);
      if (group == groups.end() || e.slots[i] >= group->second.size())
        throw std::runtime_error("Invalid ELX1 group or slot");
    }
    for (size_t i = length; i < kMaxWord; ++i)
      if (e.slots[i]) throw std::runtime_error("Invalid ELX1 padding");
  }
  // Every known pair must have a path, even when decoded on its own.
  if (unigrams != groups.size()) throw std::runtime_error("Missing ELX1 unigram");
  if (in.peek() != std::istream::traits_type::eof())
    throw std::runtime_error("Trailing ELX1 data");
  return edges;
}

// Merge once in key order, keeping the first occurrence of each character for ties.
Initial MergeInitial(const Table& groups, uint32_t first) {
  Initial result;
  std::unordered_map<uint32_t, size_t> merged;
  for (uint32_t last = 1; last <= kLetters; ++last) {
    const auto group = groups.find((first << 5) | last);
    if (group == groups.end()) continue;
    auto& slots = result.slots[last];
    slots.reserve(group->second.size());
    for (auto cp : group->second) {
      const auto [it, added] = merged.emplace(cp, result.row.size());
      if (added) result.row.push_back(cp);
      slots.push_back(it->second);
    }
  }
  return result;
}

// Store one range per matching substring, not one allocation per word/path.
Scores Priors(std::string_view raw, const Groups& rows, const std::vector<Edge>& edges,
              const Initial* partial = nullptr) {
  struct Range {
    size_t start;
    std::vector<Edge>::const_iterator first, last;
  };
  const size_t n = rows.size();
  std::vector<std::vector<Range>> incoming(n + 1);
  std::vector<double> forward(n + 1);
  std::vector<std::vector<double>> posterior(n);
  for (size_t end = 1; end <= n; ++end) {
    posterior[end - 1].resize(rows[end - 1].size());
    double high = -std::numeric_limits<double>::infinity();
    // Only words ending at the lone initial have five unknown low bits.
    const int missing = partial && end == n ? 5 : 0;
    for (size_t start = end - std::min(end, kMaxWord); start < end; ++start) {
      const auto key = Key(raw.substr(start * 2, (end - start) * 2));
      const auto stop = (key + 1) << missing;
      auto first = std::lower_bound(edges.begin(), edges.end(), key << missing,
                                   [](const Edge& e, uint64_t k) { return e.key < k; });
      auto last = first;
      while (last != edges.end() && last->key < stop) {
        high = std::max(high, forward[start] + last->logp);
        ++last;
      }
      if (first != last) incoming[end].push_back({start, first, last});
    }
    double total = 0;
    for (const auto& range : incoming[end])
      for (auto it = range.first; it != range.last; ++it)
        total += std::exp(forward[range.start] + it->logp - high);
    forward[end] = high + std::log(total);
  }

  std::vector<double> mass(n + 1);
  mass[n] = 1;
  Scores result(n);
  for (size_t end = n; end > 0; --end) {
    for (const auto& range : incoming[end]) {
      for (auto it = range.first; it != range.last; ++it) {
        const double p = mass[end] * std::exp(forward[range.start] + it->logp - forward[end]);
        mass[range.start] += p;
        for (size_t i = range.start; i < end; ++i) {
          size_t slot = it->slots[i - range.start];
          if (partial && i + 1 == n) slot = partial->slots[it->key & 31][slot];
          posterior[i][slot] += p;
        }
      }
    }
    const auto& row = posterior[end - 1];
    result[end - 1].assign(row.begin(), row.end());
  }
  return result;
}

std::string Utf8(uint32_t cp) {
  std::string s;
  if (cp < 0x80) {
    s += static_cast<char>(cp);
    return s;
  }
  if (cp < 0x800) {
    s += static_cast<char>(0xc0 | (cp >> 6));
  } else if (cp < 0x10000) {
    s += static_cast<char>(0xe0 | (cp >> 12));
  } else {
    s += static_cast<char>(0xf0 | (cp >> 18));
    s += static_cast<char>(0x80 | ((cp >> 12) & 63));
  }
  if (cp >= 0x800) s += static_cast<char>(0x80 | ((cp >> 6) & 63));
  s += static_cast<char>(0x80 | (cp & 63));
  return s;
}

// Match canonical encodings from the validated dictionary, including at locked
// positions. Only a complete match supplies slots; never display the input bytes.
Slots PreferredSlots(const Groups& rows, std::string_view text) {
  if (text.size() < rows.size() || text.size() > 4 * rows.size()) return {};
  Slots slots;
  slots.reserve(rows.size());
  for (const auto& row : rows) {
    size_t j = 0;
    for (; j < row.size(); ++j) {
      const auto bytes = Utf8(row[j]);
      if (text.substr(0, bytes.size()) != bytes) continue;
      text.remove_prefix(bytes.size());
      break;
    }
    if (j == row.size()) return {};
    slots.push_back(j);
  }
  if (!text.empty()) return {};
  return slots;
}

template <typename T>
struct Choice {
  T value;
  double score;
};

// Insert after equal scores (including signed zeros), retaining at most k entries.
template <typename T>
void Keep(std::vector<Choice<T>>& best, T value, double score, size_t k) {
  if (best.size() == k && score <= best.back().score) return;
  auto at = std::upper_bound(best.begin(), best.end(), score,
                             [](double s, const Choice<T>& c) { return s > c.score; });
  best.insert(at, {std::move(value), score});
  if (best.size() > k) best.pop_back();
}

uint32_t LockAt(const Row& locks, size_t i) {
  return i < locks.size() ? locks[i] : 0;
}

Groups PairRows(std::string_view code, const Table& groups, const Row& locks,
                const Initial* partial = nullptr) {
  Groups rows;
  rows.reserve((code.size() + 1) / 2);
  for (size_t i = 0; i < code.size() / 2; ++i) {
    auto group = groups.find(Key(code.substr(2 * i, 2)));
    if (group == groups.end()) return {};
    const auto& row = group->second;
    const auto cp = LockAt(locks, i);
    if (cp && std::find(row.begin(), row.end(), cp) == row.end()) return {};
    rows.push_back(row);
  }
  if (partial) {
    if (partial->row.empty() || LockAt(locks, rows.size())) return {};
    rows.push_back(partial->row);
  }
  return rows;
}

Scores CheckedPredict(Projector& net, const Groups& rows, const Scores& priors) {
  auto logits = net.Predict(rows, priors);
  if (logits.size() != rows.size()) throw std::runtime_error("Wrong logit row count");
  for (size_t i = 0; i < rows.size(); ++i) {
    if (logits[i].size() != rows[i].size()) throw std::runtime_error("Wrong logit width");
    for (float x : logits[i])
      if (!std::isfinite(x)) throw std::runtime_error("Invalid logit");
  }
  return logits;
}

std::vector<std::string> Sentences(const Groups& rows, const Scores& logits, size_t k,
                                   const Row& locks) {
  std::vector<Choice<std::string>> best = {{"", 0}};
  for (size_t i = 0; i < rows.size(); ++i) {
    if (auto cp = LockAt(locks, i)) {
      // A forced character adds the same score to every path.
      const auto text = Utf8(cp);
      for (auto& prefix : best) prefix.value += text;
      continue;
    }
    std::vector<Choice<uint32_t>> options;
    for (size_t j = 0; j < rows[i].size(); ++j)
      Keep(options, rows[i][j], logits[i][j], k);
    std::vector<Choice<std::string>> next;
    for (const auto& prefix : best)
      for (const auto& c : options)
        Keep(next, prefix.value + Utf8(c.value), prefix.score + c.score, k);
    best = std::move(next);
  }
  std::vector<std::string> result;
  for (auto& c : best) result.push_back(std::move(c.value));
  return result;
}

std::vector<std::string> Repairs(const Groups& rows, const Scores& logits,
                                 const Row& replacements, size_t k, const Row& locks,
                                 const Slots& preferred, std::vector<Patch>* changes) {
  Row draft;
  std::vector<Choice<Patch>> best;
  for (size_t i = 0; i < rows.size(); ++i) {
    if (auto cp = LockAt(locks, i)) {
      draft.push_back(cp);
      continue;
    }
    const auto& scores = logits[i];
    const size_t shown = preferred.empty()
                             ? std::max_element(scores.begin(), scores.end()) - scores.begin()
                             : preferred[i];
    draft.push_back(rows[i][shown]);
    std::unordered_map<uint32_t, size_t> slots;
    slots.reserve(rows[i].size());
    for (size_t j = 0; j < rows[i].size(); ++j) slots.emplace(rows[i][j], j);
    for (auto cp : replacements) {
      if (cp == draft[i]) continue;
      auto slot = slots.find(cp);
      if (slot != slots.end())
        Keep(best, Patch{i, cp}, static_cast<double>(scores[slot->second]) - scores[shown], k);
    }
  }
  std::vector<std::string> result;
  for (const auto& c : best) {
    std::string text;
    for (size_t i = 0; i < draft.size(); ++i)
      text += Utf8(i == c.value.position ? c.value.cp : draft[i]);
    result.push_back(std::move(text));
    if (changes) changes->push_back(c.value);
  }
  return result;
}

}  // namespace

struct Lexicon::Data {
  Table groups, tiger;
  std::vector<Edge> edges;
  std::array<Initial, kLetters + 1> initials;
};

Lexicon::Lexicon(const std::string& path) : data_(std::make_unique<Data>()) {
  if (path.find('\0') != std::string::npos) throw std::runtime_error("Invalid ELX1 path");
  std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
  in.exceptions(std::ios::failbit | std::ios::badbit);
  if (Read(in, 4) != 0x454c5831) throw std::runtime_error("Not an ELX1 dictionary");
  data_->groups = ReadTable(in, false);
  data_->tiger = ReadTable(in, true);
  data_->edges = ReadEdges(in, data_->groups);
  for (uint32_t i = 1; i <= kLetters; ++i) data_->initials[i] = MergeInitial(data_->groups, i);
}

Lexicon::~Lexicon() = default;

std::vector<std::string> Lexicon::Decode(const std::string& raw, Projector& net, int limit,
                                         const Row& locks, std::vector<Patch>* changes,
                                         const std::string& preferred) const {
  if (changes) changes->clear();
  if (raw.size() > 2 * kMaxPairs + 5) return {};
  const std::string_view input(raw);
  const auto slash = input.find('/');
  const auto code = input.substr(0, slash);
  if (code.empty() || code.size() > 2 * kMaxPairs || code.size() % 2) return {};
  const Row* replacements = nullptr;
  if (slash != input.npos) {
    const auto suffix = input.substr(slash + 1);
    if (suffix.empty() || suffix.size() > 4) return {};
    auto it = data_->tiger.find(Key(suffix));
    if (it == data_->tiger.end()) return {};
    replacements = &it->second;
  }
  const auto rows = PairRows(code, data_->groups, locks);
  if (rows.empty()) return {};
  const auto logits = CheckedPredict(net, rows, Priors(code, rows, data_->edges));
  const size_t k = std::clamp(limit, 1, 12);
  const auto slots = PreferredSlots(rows, preferred);
  if (replacements) return Repairs(rows, logits, *replacements, k, locks, slots, changes);

  auto result = Sentences(rows, logits, k, locks);
  if (!slots.empty()) {
    std::string first;
    for (size_t i = 0; i < rows.size(); ++i) {
      const auto lock = LockAt(locks, i);
      first += Utf8(lock ? lock : rows[i][slots[i]]);
    }
    const auto duplicate = std::find(result.begin(), result.end(), first);
    if (duplicate != result.end()) result.erase(duplicate);
    result.insert(result.begin(), std::move(first));
    if (result.size() > k) result.pop_back();
  }
  return result;
}

std::vector<std::string> Lexicon::Complete(const std::string& raw, Projector& net, int limit,
                                           const Row& locks) const {
  if (raw.size() >= 2 * kMaxPairs || raw.size() % 2 == 0) return {};
  const std::string_view code(raw);
  const auto& partial = data_->initials[Key(code.substr(code.size() - 1))];
  const auto rows = PairRows(code, data_->groups, locks, &partial);
  if (rows.empty()) return {};
  const auto logits = CheckedPredict(net, rows, Priors(code, rows, data_->edges, &partial));
  return Sentences(rows, logits, std::clamp(limit, 1, 12), locks);
}

}  // namespace echo
