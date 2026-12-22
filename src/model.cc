#include "decoder.h"

#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace echo {
namespace {
constexpr size_t kHidden = 768;
constexpr size_t kPositions = 50;
using Embedding = std::array<float, kHidden>;

struct Token {
  float bias;
  Embedding word;
};

uint32_t BigEndian(const unsigned char* p) {
  return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) |
         (uint32_t{p[2]} << 8) | p[3];
}

float DecodeFloat(uint32_t bits) {
  static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
  float value;
  std::memcpy(&value, &bits, sizeof(value));
  if (!std::isfinite(value)) throw std::runtime_error("Non-finite EV01 float");
  return value;
}

uint32_t ReadInt(std::istream& in) {
  unsigned char bytes[4];
  if (!in.read(reinterpret_cast<char*>(bytes), sizeof(bytes)))
    throw std::runtime_error("Truncated EV01 field");
  return BigEndian(bytes);
}

void ReadEmbedding(std::istream& in, Embedding& v) {
  unsigned char bytes[4 * kHidden];
  if (!in.read(reinterpret_cast<char*>(bytes), sizeof(bytes)))
    throw std::runtime_error("Truncated EV01 embedding");
  for (size_t i = 0; i < kHidden; ++i) v[i] = DecodeFloat(BigEndian(bytes + 4 * i));
}

void CheckPort(const Ort::TypeInfo& type) {
  if (type.GetONNXType() != ONNX_TYPE_TENSOR)
    throw std::runtime_error("Expected encoder tensor");
  const auto tensor = type.GetTensorTypeAndShapeInfo();
  if (tensor.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT ||
      tensor.GetShape() != std::vector<int64_t>{-1, kHidden})
    throw std::runtime_error("Expected encoder float[N,768]");
}

class Model final : public Projector {
 public:
  Model(const std::string& model, const std::string& vectors, int threads) {
    LoadVectors(vectors);
    Ort::SessionOptions options;
    options.SetIntraOpNumThreads(std::clamp(threads, 1, 4));
    options.SetInterOpNumThreads(1);
    options.AddConfigEntry("session.intra_op.allow_spinning", "0");
    options.AddConfigEntry("session.inter_op.allow_spinning", "0");
    options.DisableMemPattern();
    session_ = Ort::Session(env_, std::filesystem::u8path(model).c_str(), options);

    Ort::AllocatorWithDefaultOptions allocator;
    if (session_.GetInputCount() != 1 || session_.GetOutputCount() != 1 ||
        std::strcmp(session_.GetInputNameAllocated(0, allocator).get(), "x") != 0 ||
        std::strcmp(session_.GetOutputNameAllocated(0, allocator).get(), "y") != 0)
      throw std::runtime_error("Expected encoder ports x -> y");
    CheckPort(session_.GetInputTypeInfo(0));
    CheckPort(session_.GetOutputTypeInfo(0));
  }

  Scores Predict(const Groups& groups, const Scores& priors) override {
    const size_t n = groups.size();
    if (n == 0 || n > kPositions - 2 || priors.size() != n)
      throw std::invalid_argument("Invalid encoder sequence length");
    std::vector<float> x((n + 2) * kHidden);
    std::copy(cls_.begin(), cls_.end(), x.begin());
    std::copy(sep_.begin(), sep_.end(), x.begin() + (n + 1) * kHidden);
    for (size_t i = 0; i < n; ++i) {
      if (groups[i].size() != priors[i].size())
        throw std::invalid_argument("Mismatched prior width");
      float* row = x.data() + (i + 1) * kHidden;
      float sum = 0;
      for (size_t j = 0; j < groups[i].size(); ++j) {
        const auto& word = tokens_.at(groups[i][j]).word;
        const float prior = priors[i][j];
        if (!std::isfinite(prior) || prior < 0 || prior > 1)
          throw std::invalid_argument("Invalid prior probability");
        if (prior == 0) continue;
        const float p = static_cast<float>(std::pow(prior, 0.65));
        sum += p;
        for (size_t d = 0; d < kHidden; ++d) row[d] += word[d] * p;
      }
      if (!(sum > 0) || !std::isfinite(sum)) throw std::invalid_argument("Invalid prior mass");
      for (size_t d = 0; d < kHidden; ++d) row[d] = 0.5f * (row[d] / sum + mask_[d]);
    }
    for (size_t i = 0; i < x.size(); ++i) {
      x[i] += positions_[i / kHidden][i % kHidden];
      if (!std::isfinite(x[i])) throw std::runtime_error("Non-finite encoder input");
    }

    const std::vector<int64_t> shape{static_cast<int64_t>(n + 2), kHidden};
    const auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    auto input = Ort::Value::CreateTensor<float>(memory, x.data(), x.size(), shape.data(), shape.size());
    const char* inputs[] = {"x"};
    const char* outputs[] = {"y"};
    auto result = session_.Run(Ort::RunOptions{nullptr}, inputs, &input, 1, outputs, 1);
    if (result.size() != 1 || !result[0] || !result[0].IsTensor())
      throw std::runtime_error("Missing encoder output tensor");
    const auto info = result[0].GetTensorTypeAndShapeInfo();
    if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT ||
        info.GetShape() != shape || info.GetElementCount() != x.size() ||
        result[0].GetTensorMemoryInfo().GetDeviceType() != OrtMemoryInfoDeviceType_CPU)
      throw std::runtime_error("Invalid encoder output tensor");
    const float* y = result[0].GetTensorData<float>();
    if (!y || !std::all_of(y, y + x.size(), [](float v) { return std::isfinite(v); }))
      throw std::runtime_error("Invalid encoder output data");

    Scores logits(n);
    for (size_t i = 0; i < n; ++i) {
      const float* row = y + (i + 1) * kHidden;
      logits[i].reserve(groups[i].size());
      for (uint32_t cp : groups[i]) {
        const auto& token = tokens_.at(cp);
        float dot = 0;
        for (size_t d = 0; d < kHidden; ++d) dot += token.word[d] * row[d];
        const float score = dot + token.bias;
        if (!std::isfinite(score)) throw std::runtime_error("Non-finite logit");
        logits[i].push_back(score);
      }
    }
    return logits;
  }

 private:
  void LoadVectors(const std::string& path) {
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    if (!in || ReadInt(in) != 0x45563031) throw std::runtime_error("Expected EV01 vectors");
    const uint32_t count = ReadInt(in);
    if (count == 0 || count > 10000) throw std::runtime_error("Invalid EV01 count");
    for (auto& v : positions_) ReadEmbedding(in, v);
    ReadEmbedding(in, cls_);
    ReadEmbedding(in, sep_);
    ReadEmbedding(in, mask_);
    tokens_.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t cp = ReadInt(in);
      if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
        throw std::runtime_error("Invalid EV01 code point");
      auto entry = tokens_.try_emplace(cp);
      if (!entry.second) throw std::runtime_error("Duplicate EV01 code point");
      auto& token = entry.first->second;
      token.bias = DecodeFloat(ReadInt(in));
      ReadEmbedding(in, token.word);
    }
    if (in.peek() != std::istream::traits_type::eof() || in.bad())
      throw std::runtime_error("Invalid EV01 file end");
  }

  std::array<Embedding, kPositions> positions_;
  Embedding cls_, sep_, mask_;
  std::unordered_map<uint32_t, Token> tokens_;
  Ort::Env env_{ORT_LOGGING_LEVEL_WARNING, "echo"};
  Ort::Session session_{nullptr};
};
}  // namespace

std::unique_ptr<Projector> OpenModel(const std::string& model,
                                     const std::string& vectors, int threads) {
  return std::make_unique<Model>(model, vectors, threads);
}
}  // namespace echo
