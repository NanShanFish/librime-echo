#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace echo {
using Row = std::vector<uint32_t>;
using Groups = std::vector<Row>;
using Scores = std::vector<std::vector<float>>;

struct Patch {
  size_t position;
  uint32_t cp;
};

class Projector {
 public:
  virtual ~Projector() = default;
  virtual Scores Predict(const Groups& groups, const Scores& priors) = 0;
};

// All paths use UTF-8. No shared mutable state; call from one Rime session thread.
std::unique_ptr<Projector> OpenModel(const std::string& model,
                                     const std::string& vectors, int threads);

class Lexicon {
 public:
  explicit Lexicon(const std::string& path);
  ~Lexicon();
  // 'raw' = lowercase double-pinyin pairs and optional / + exact tiger code.
  // Locks are indexed by pair; zero or missing means unlocked. Ignore trailing locks.
  // A UTF-8 preference must match every pair, even at locked positions; otherwise ignore it.
  // Locks override a valid preference in both the first sentence and the draft for repairs.
  // Return one patch per repair in order; otherwise clear changes.
  // Return an empty list for incomplete/unknown input or illegal locks. Throw on invalid resources.
  std::vector<std::string> Decode(const std::string& raw, Projector& net, int limit,
                                  const Row& locks = {}, std::vector<Patch>* changes = nullptr,
                                  const std::string& preferred = {}) const;
  // Complete 1..95 lowercase letters: exact pairs followed by one unlocked initial.
  // No tiger suffix or preference. Locks on complete pairs work as in Decode.
  std::vector<std::string> Complete(const std::string& raw, Projector& net, int limit,
                                    const Row& locks = {}) const;

 private:
  struct Data;
  std::unique_ptr<Data> data_;
};
}  // namespace echo
