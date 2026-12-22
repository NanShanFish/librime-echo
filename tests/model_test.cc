#include "decoder.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void ExpectInvalid(echo::Projector& model, const echo::Groups& groups, const echo::Scores& priors) {
  try {
    model.Predict(groups, priors);
  } catch (const std::invalid_argument&) {
    return;
  }
  throw std::runtime_error("Accepted invalid input");
}
}  // namespace

int main(int argc, char** argv) try {
  if (argc != 2) throw std::invalid_argument("Expected Echo assets directory");
  const std::string dir = argv[1];
  auto model = echo::OpenModel(dir + "/encoder.onnx", dir + "/vectors.bin", 1);
  const echo::Groups groups{{U'你', U'尼', U'泥'}, {U'好', U'号'}, {U'吗'}};
  const echo::Scores priors{{0.75f, 0.25f, 0}, {0.8f, 0.2f}, {1}};
  const auto scores = model->Predict(groups, priors);
  if (scores.size() != groups.size()) throw std::runtime_error("Wrong row count");
  for (size_t i = 0; i < groups.size(); ++i) {
    if (scores[i].size() != groups[i].size()) throw std::runtime_error("Wrong row width");
    for (float v : scores[i]) {
      if (!std::isfinite(v)) throw std::runtime_error("Non-finite score");
    }
  }
  if (scores[0][0] <= scores[0][1] || scores[0][0] <= scores[0][2] || scores[1][0] <= scores[1][1])
    throw std::runtime_error("Expected 你好吗 to outrank alternatives");
  const auto single = model->Predict({{U'好'}}, {{1}});
  if (single.size() != 1 || single[0].size() != 1 || !std::isfinite(single[0][0]))
    throw std::runtime_error("Invalid single-position prediction");
  if (model->Predict(groups, priors) != scores) throw std::runtime_error("Unstable scores");
  ExpectInvalid(*model, groups, {{1}, {1}, {1}});
  ExpectInvalid(*model, {{U'你'}}, {{0}});
  ExpectInvalid(*model, {{U'你'}}, {{std::numeric_limits<float>::quiet_NaN()}});
  ExpectInvalid(*model, echo::Groups(49, {U'你'}), echo::Scores(49, {1}));
  std::cout << "Echo model smoke passed: 你好吗, dynamic length and repeat scores\n";
} catch (const std::exception& e) {
  std::cerr << "Echo model smoke failed: " << e.what() << '\n';
  return 1;
}
