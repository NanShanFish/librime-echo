#include "decoder.h"

#include <cassert>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using echo::Groups;
using echo::Lexicon;
using echo::Row;
using echo::Scores;
using Texts = std::vector<std::string>;

const Row a = {U'利', U'力', U'立', U'𠀀'};
const Row b = {U'一', U'二'};

std::string Big(uint64_t value, int width) {
  std::string bytes(width, '\0');
  while (width) {
    bytes[--width] = static_cast<char>(value & 255);
    value >>= 8;
  }
  return bytes;
}

std::string Double(double value) {
  uint64_t bits;
  std::memcpy(&bits, &value, sizeof(bits));
  return Big(bits, 8);
}

struct Dictionary {
  std::string bytes = "ELX1";

  void AddRow(const std::string& code, const Row& row) {
    bytes += Big(code.size(), 2) + code + Big(row.size(), 2);
    for (auto cp : row) bytes += Big(cp, 4);
  }

  void Edge(const std::string& code, double p, const Row& slots) {
    uint64_t key = 0;
    for (char c : code) key = 32 * key + c - 'a' + 1;
    bytes += Big(key, 8) + Double(std::log(p));
    for (size_t i = 0; i < 4; ++i) bytes += Big(i < slots.size() ? slots[i] : 0, 2);
  }
};

struct Fixture : Dictionary {
  size_t second, tiger, edges;

  explicit Fixture(const Row& first = a) {
    bytes += Big(2, 4);
    AddRow("aa", first);
    second = bytes.size();
    AddRow("bb", b);
    tiger = bytes.size();
    bytes += Big(4, 4);
    AddRow("s", {U'立', U'力'});
    AddRow("sl", {U'力'});
    AddRow("sam", {U'利'});
    AddRow("samp", {U'𠀀'});
    bytes += Big(10, 4);
    edges = bytes.size();
    for (unsigned i = 0; i < 4; ++i) Edge("aa", .25, {i});
    for (unsigned i = 0; i < 2; ++i) Edge("bb", .5, {i});
    Edge("aabb", .5, {1, 0});
    Edge("aabb", .25, {0, 1});
    Edge("aabbaa", .25, {3, 1, 0});
    Edge("aabbaabb", .5, {2, 0, 1, 1});
  }
};

void Save(const std::string& path, const std::string& bytes) {
  std::ofstream out(std::filesystem::u8path(path), std::ios::binary);
  out.exceptions(std::ios::badbit | std::ios::failbit);
  out << bytes;
  out.close();
}

template <typename F>
void Throws(F f) {
  try {
    f();
  } catch (const std::exception&) {
    return;
  }
  assert(false && "expected exception");
}

void Malformed(const std::string& path, const Fixture& f) {
  auto reject = [&](const std::string& bytes) {
    Save(path, bytes);
    Throws([&] { Lexicon bad(path); });
  };
  auto corrupt = [&](size_t offset, const std::string& replacement) {
    auto bytes = f.bytes;
    reject(bytes.replace(offset, replacement.size(), replacement));
  };
  for (size_t size : {size_t{0}, f.second - 1, f.tiger + 6, f.edges, f.bytes.size() - 1})
    reject(f.bytes.substr(0, size));
  reject(f.bytes + "!");
  corrupt(0, "ELX2");
  corrupt(4, Big(0, 4));
  corrupt(4, Big(0xffffffff, 4));
  corrupt(8, Big(1, 2));
  corrupt(10, "A");
  corrupt(12, Big(0, 2));
  corrupt(14, Big(0xd800, 4));
  corrupt(14, Big(0x110000, 4));
  corrupt(14, Big(U'力', 4));
  corrupt(f.second + 2, "aa");
  corrupt(f.tiger, Big(100001, 4));
  corrupt(f.tiger + 4, Big(5, 2));
  corrupt(f.edges - 4, Big(0, 4));
  corrupt(f.edges - 4, Big(500001, 4));
  auto missing = f.bytes;
  missing.replace(f.edges - 4, 4, Big(8, 4));
  reject(missing.erase(f.edges + 4 * 24, 2 * 24));  // no bb unigram
  corrupt(f.edges, Big(0, 8));
  corrupt(f.edges, Big(34, 8));  // unknown pair ab
  corrupt(f.edges, Big(66, 8));  // bb before aa
  corrupt(f.edges + 16, Big(4, 2));
  corrupt(f.edges + 18, Big(1, 2));  // nonzero padding
  corrupt(f.bytes.size() - 24, Big(1ULL << 40, 8));
  corrupt(f.bytes.size() - 2, Big(2, 2));  // fourth slot belongs to bb, not aa
  for (double x : {std::numeric_limits<double>::quiet_NaN(),
                   std::numeric_limits<double>::infinity(), -1e300, 1.0})
    corrupt(f.edges + 8, Double(x));
}

struct Fake : echo::Projector {
  int calls = 0;
  Groups rows;
  Scores priors, scores;
  bool zeros = false;

  Scores Predict(const Groups& input, const Scores& p) override {
    ++calls;
    rows = input;
    priors = p;
    if (!zeros) return scores;
    Scores result;
    for (const auto& row : rows) result.emplace_back(row.size(), 0.f);
    return result;
  }
};

void Test(const Lexicon& lex) {
  Fake net;
  std::string full;
  for (int i = 0; i < 48; ++i) full += "aa";
  for (const char* raw : {"", "a", "aaa", "zz", "aazz", "Aa", "a1", "/s", "aa/", "aa/S",
                          "aa//s", "aa/s/", "aa/sa", "aa/sampl", "aa/1"})
    assert(lex.Decode(raw, net, 12).empty());
  assert(lex.Decode(full + "aa", net, 12).empty());
  assert(lex.Decode(full + "/sampl", net, 12).empty());
  assert(net.calls == 0);

  net.zeros = true;
  assert(lex.Decode("aabbaabb", net, 1) == Texts{"利一利一"});
  assert(net.rows == Groups({a, b, a, b}));
  // Total weight = (1 + .5 + .25)^2 + .25 + .5 = 61/16.
  const Scores numerators = {{14, 21, 15, 11}, {36, 25}, {18, 29, 7, 7}, {30, 31}};
  assert(net.priors.size() == numerators.size());
  for (size_t i = 0; i < net.rows.size(); ++i) {
    assert(net.priors[i].size() == numerators[i].size());
    for (size_t j = 0; j < net.priors[i].size(); ++j)
      assert(std::abs(net.priors[i][j] - numerators[i][j] / 61.f) < 1e-7f);
  }
  // A single continuation must give the same graph as the exact final pair.
  const auto exact = net.priors;
  assert(lex.Complete("aabbaab", net, 1) == Texts{"利一利一"});
  assert(net.rows == Groups({a, b, a, b}) && net.priors == exact);
  assert(lex.Decode(full, net, 100).size() == 12);
  assert(net.rows.size() == 48 && net.priors.back() == Scores::value_type(4, .25f));
  assert(lex.Decode(full + "/samp", net, 12).size() == 12);
  assert(lex.Decode("aa/s", net, 12) == Texts({"立", "力"}));
  assert(lex.Decode("aaaa/sl", net, 12) == Texts({"力利", "利力"}));
  assert(lex.Decode("aa/sam", net, 12).empty());
  assert(lex.Decode("aa/samp", net, 12) == Texts{"𠀀"});
  assert(lex.Decode("bb/sl", net, 12).empty());

  net.zeros = false;
  net.scores = {{-0.f, 0.f, -1, -2}, {1, 2}};
  assert(lex.Decode("aabb", net, 5) == Texts({"利二", "力二", "利一", "力一", "立二"}));
  assert(lex.Decode("aabb", net, 0) == Texts{"利二"});
  net.scores = {{10, 3, 9, 0}, {10, 4, 9, 0}, {10, 5, 9, 0}, {10, 6, 9, 0}};
  // All these repairs rank below the ordinary top twelve.
  assert(lex.Decode("aaaaaaaa/sl", net, 3) == Texts({"利利利力", "利利力利", "利力利利"}));
  for (const auto& bad : std::vector<Scores>{{}, {{0}}, {{0, 0, 0, 0}, {}},
                                            {{0, 0, 0, std::numeric_limits<float>::infinity()}},
                                            {{std::numeric_limits<float>::quiet_NaN(), 0, 0, 0}}}) {
    net.scores = bad;
    Throws([&] { lex.Decode("aa", net, 1); });
  }
}

void TestLocks(const Lexicon& lex) {
  Fake net;
  net.scores = {{10, 3, 9, 0}, {10, 4, 9, 0}, {10, 5, 9, 0}, {10, 6, 9, 0}};
  const Row locks = {U'𠀀', 0, U'力'};  // Four identical keys, last lock omitted.
  const std::string raw = "aaaaaaaa";
  assert(lex.Decode(raw, net, 1) == Texts{"利利利利"});
  const auto priors = net.priors;
  assert(lex.Decode(raw, net, 5, locks) ==
         Texts({"𠀀利力利", "𠀀利力立", "𠀀立力利", "𠀀立力立", "𠀀利力力"}));
  assert(net.rows == Groups({a, a, a, a}) && net.priors == priors);

  std::vector<echo::Patch> changes;
  assert(lex.Decode(raw + "/s", net, 3, locks, &changes) ==
         Texts({"𠀀立力利", "𠀀利力立", "𠀀利力力"}));
  assert(changes.size() == 3);
  assert(changes[0].position == 1 && changes[0].cp == U'立');
  assert(changes[1].position == 3 && changes[1].cp == U'立');
  assert(changes[2].position == 3 && changes[2].cp == U'力');
  assert(lex.Decode(raw, net, 1, locks, &changes) == Texts{"𠀀利力利"});
  assert(changes.empty());

  // A caret prefix ignores all later locks, even invalid codepoints.
  net.scores.resize(2);
  const Row prefix = {U'力', 0, 0x110000};
  assert(lex.Decode("aaaa/samp", net, 12, prefix, &changes) == Texts{"力𠀀"});
  assert(changes.size() == 1 && changes[0].position == 1 && changes[0].cp == U'𠀀');
  assert(lex.Decode("aaaa/s", net, 12, {U'力', U'立'}, &changes).empty());
  assert(changes.empty());
  assert(lex.Decode("aaaa", net, 12, {U'力', U'立'}) == Texts{"力立"});

  const int calls = net.calls;
  for (const char* input : {"a", "aa/", "aabb", "aabb/s"}) {
    changes.push_back({0, U'力'});
    assert(lex.Decode(input, net, 12, {0, U'利'}, &changes).empty());
    assert(changes.empty());
  }
  assert(lex.Decode("aaaa", net, 12, {0, 0x110000}).empty());
  assert(net.calls == calls);
}

void TestPreference(const Lexicon& lex) {
  Fake net;
  net.scores = {{0, 0, -1, -2}, {1, 2}};
  const Texts baseline = {"利二", "力二", "利一", "力一", "立二"};
  assert(lex.Decode("aabb", net, 5, {}, nullptr, "") == baseline);
  const auto priors = net.priors;
  assert(lex.Decode("aabb", net, 5, {}, nullptr, "力一") ==
         Texts({"力一", "利二", "力二", "利一", "立二"}));
  assert(lex.Decode("aabb", net, 5, {}, nullptr, "𠀀一") ==
         Texts({"𠀀一", "利二", "力二", "利一", "力一"}));
  assert(net.calls == 3 && net.rows == Groups({a, b}) && net.priors == priors);
  assert(lex.Decode("aabb", net, 1, {}, nullptr, "𠀀一") == Texts{"𠀀一"});
  assert(lex.Decode("aabb", net, 5, {U'立'}, nullptr, "𠀀一") == Texts({"立一", "立二"}));
  // An illegal character invalidates the whole preference, even under a lock.
  assert(lex.Decode("aabb", net, 5, {U'立'}, nullptr, "二一") == Texts({"立二", "立一"}));
  for (const auto& bad : Texts{"力", "力一A", "力立", "二力", "力\x80", "力\xe4\xb8",
                               "力\xf0\x84\xb8\x80", "力\xed\xa0\x80", "力\xf4\x90\x80\x80",
                               std::string("力一\0", 7), std::string(1024, 'a')})
    assert(lex.Decode("aabb", net, 5, {}, nullptr, bad) == baseline);
  assert(lex.Decode("aabb", net, 5) == baseline);
}

void TestPreferenceRepairs(const Lexicon& lex) {
  Fake net;
  net.scores = {{10, 3, 9, 0}, {10, 4, 9, 0}, {10, 5, 9, 0}, {10, 6, 9, 0}};
  const std::string raw = "aaaaaaaa", preferred = "力立𠀀力";
  Row locks = {U'𠀀', 0, 0};
  std::vector<echo::Patch> changes;
  assert(lex.Decode(raw, net, 1, locks, &changes, preferred) == Texts{"𠀀立𠀀力"});
  // Deltas relative to the displayed characters: +9, +5, +3, -5.
  assert(lex.Decode(raw + "/s", net, 12, locks, &changes, preferred) ==
         Texts({"𠀀立立力", "𠀀立力力", "𠀀立𠀀立", "𠀀力𠀀力"}));
  assert(changes.size() == 4);
  assert(changes[0].position == 2 && changes[0].cp == U'立');
  assert(changes[1].position == 2 && changes[1].cp == U'力');
  assert(changes[2].position == 3 && changes[2].cp == U'立');
  assert(changes[3].position == 1 && changes[3].cp == U'力');
  // Correct back to model winners (+10, +4, +1), then apply and undo one lock.
  const auto repairs = lex.Decode(raw + "/sam", net, 2, locks, &changes, preferred);
  assert(repairs == Texts({"𠀀立利力", "𠀀立𠀀利"}));
  assert(net.calls == 3 && changes.size() == 2);
  assert(changes[0].position == 2 && changes[0].cp == U'利');
  assert(changes[1].position == 3 && changes[1].cp == U'利');
  locks[changes[0].position] = changes[0].cp;
  assert(lex.Decode(raw, net, 1, locks, &changes, preferred) == Texts{repairs.front()});
  assert(changes.empty());
  locks[2] = 0;
  assert(lex.Decode(raw, net, 1, locks, nullptr, preferred) == Texts{"𠀀立𠀀力"});
  assert(lex.Decode(raw + "/sam", net, 2, locks, &changes, "力立𠀀\xff").empty());
  assert(changes.empty());
}

void TestCompletion(const std::string& path) {
  const Row aa = {U'甲', U'乙'}, az = {U'丙', U'甲', U'𠀀'};
  const Row merged = {U'甲', U'乙', U'丙', U'𠀀'};
  Dictionary d;
  d.bytes += Big(3, 4);
  d.AddRow("az", az);  // Deliberately not in key order. 甲 has different slots.
  d.AddRow("bb", b);
  d.AddRow("aa", aa);
  d.bytes += Big(1, 4);
  d.AddRow("s", {U'甲'});
  d.bytes += Big(11, 4);
  d.Edge("aa", .25, {0});
  d.Edge("aa", .25, {1});
  d.Edge("az", .25, {0});
  d.Edge("az", .5, {1});
  d.Edge("bb", 1, {0});
  d.Edge("aaaa", .25, {1, 1});
  d.Edge("aaaz", .5, {0, 0});
  d.Edge("aaaz", .25, {0, 1});
  d.Edge("aabb", 1, {1, 0});  // Neither of these words may contribute to aaa.
  d.Edge("azaa", 1, {1, 0});
  d.Edge("bbbbbbaz", .75, {1, 0, 1, 1});
  Save(path, d.bytes);
  const Lexicon lex(path);
  Fake net;
  net.zeros = true;
  for (const auto& raw : Texts{"", "aa", "aaaz", "z", "zza", "aaz", "A", "aAa", "aaA",
                               "1", "a1a", "a/a", "aa/", "aaa/s", std::string("aa\0", 3),
                               std::string(97, 'a')})
    assert(lex.Complete(raw, net, 12).empty());
  assert(lex.Complete("a", net, 12, {U'甲'}).empty());
  assert(lex.Complete("aaa", net, 12, {0, U'丙'}).empty());
  assert(lex.Complete("aaa", net, 12, {U'丙'}).empty());
  assert(lex.Decode("a", net, 12).empty() && lex.Decode("aaa", net, 12).empty());
  assert(net.calls == 0);

  assert(lex.Complete("a", net, 12) == Texts({"甲", "乙", "丙", "𠀀"}));
  assert(net.calls == 1 && net.rows == Groups{merged});
  assert(net.priors == Scores({{.6f, .2f, .2f, 0}}));

  net.zeros = false;
  net.scores = {{1, 2}, {1, 2, 3, 4}};  // Even a zero-prior character remains eligible.
  assert(lex.Complete("aaa", net, 5) == Texts({"乙𠀀", "乙丙", "甲𠀀", "乙乙", "甲丙"}));
  assert(net.calls == 2 && net.rows == Groups({aa, merged}));
  // All final keys share one normalizer: .5 * 1.25 + .25 + .5 + .25 = 26/16.
  const Scores priors = {{17 / 26.f, 9 / 26.f}, {10 / 26.f, 6 / 26.f, 10 / 26.f, 0}};
  assert(net.priors == priors);
  assert(lex.Complete("aaa", net, 12, {U'甲', 0, 0x110000}) ==
         Texts({"甲𠀀", "甲丙", "甲乙", "甲甲"}));
  assert(net.calls == 3 && net.rows == Groups({aa, merged}) && net.priors == priors);
  net.scores = {{1, 2}, {1, 2, 3}};
  assert(lex.Decode("aaaz", net, 1) == Texts{"乙𠀀"});
  assert(net.rows == Groups({aa, az}));
  assert(net.priors == Scores({{5 / 6.f, 1 / 6.f}, {5 / 9.f, 4 / 9.f, 0}}));

  net.zeros = true;
  assert(lex.Complete("bbbbbba", net, 0) == Texts{"一一一甲"});
  assert(net.rows == Groups({b, b, b, merged}));
  assert(net.priors == Scores({{.625f, .375f}, {1, 0}, {.625f, .375f}, {.75f, .125f, .125f, 0}}));
  assert(lex.Complete(std::string(95, 'a'), net, 100).size() == 12);
  assert(net.rows.size() == 48 && net.rows.front() == aa && net.rows.back() == merged);

  net.zeros = false;
  for (const auto& bad : std::vector<Scores>{{}, {{0, 0}},
                                            {{0, 0, 0, std::numeric_limits<float>::quiet_NaN()}}}) {
    net.scores = bad;
    Throws([&] { lex.Complete("a", net, 1); });
  }
}

void TestWideGroup(const std::string& path) {
  Row wide = a;
  for (uint32_t cp = U'A'; cp <= U'I'; ++cp) wide.push_back(cp);
  Save(path, Fixture(wide).bytes);
  Lexicon lex(path);
  Fake net;
  net.zeros = true;
  // Ties retain dictionary order, so the thirteenth character is normally pruned.
  const auto top = lex.Decode("aa", net, 12);
  assert(top.size() == 12 && top.back() == "H");
  auto promoted = top;
  promoted.pop_back();
  promoted.insert(promoted.begin(), "I");
  assert(lex.Decode("aa", net, 12, {}, nullptr, "I") == promoted);
  assert(lex.Decode("aa", net, 12, {}, nullptr, "\xc1\x89") == top);  // Overlong I.
  assert(lex.Decode("aabb", net, 12, {U'I'}) == Texts({"I一", "I二"}));
}
}  // namespace

int main(int argc, char** argv) {
  assert(argc == 2);
  const std::string path = std::string(argv[1]) + u8"/微型.elx";
  Throws([&] { Lexicon missing(path); });
  Fixture fixture;
  Malformed(path, fixture);
  Save(path, fixture.bytes);
  const Lexicon lex(path);
  Test(lex);
  TestLocks(lex);
  TestPreference(lex);
  TestPreferenceRepairs(lex);
  TestCompletion(path);
  TestWideGroup(path);
  std::cout << "ELX1: resources, priors, ordering, tiger, locks, preferences, completion and bounds passed\n";
}
