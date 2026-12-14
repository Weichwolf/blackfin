// SPDX-License-Identifier: GPL-3.0-only
#include "jit/llvm/artifact.hpp"

#include "blackfin/core.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <llvm/ADT/ArrayRef.h>
#include <llvm/Support/SHA256.h>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace blackfin {
namespace {

constexpr std::string_view magic = "blackfin-native-v1";
constexpr std::size_t digest_size = 32;
constexpr auto header_size = magic.size() + digest_size;

std::span<const std::byte> bytes(std::string_view text) {
  return std::as_bytes(std::span(text.data(), text.size()));
}

std::array<std::byte, 8> encode(std::uint64_t value) {
  if constexpr (std::endian::native == std::endian::big) { value = std::byteswap(value); }
  return std::bit_cast<std::array<std::byte, sizeof(value)>>(value);
}

void hash_bytes(llvm::SHA256 &hash, std::span<const std::byte> data) {
  hash.update(llvm::ArrayRef(reinterpret_cast<const std::uint8_t *>(data.data()), data.size()));
}

void hash_field(llvm::SHA256 &hash, std::span<const std::byte> data) {
  hash_bytes(hash, encode(data.size()));
  hash_bytes(hash, data);
}

auto fingerprint(const CodeImage &image, const CompileOptions &options, std::string_view target) {
  llvm::SHA256 hash;
  hash_field(hash, bytes(Core::compiler_identity()));
  hash_field(hash, bytes(target));
  hash_field(hash, bytes(image.identity));
  hash_bytes(hash, encode(static_cast<std::uint8_t>(options.selection)));
  hash_bytes(hash, encode(options.block_instruction_limit));
  hash_bytes(hash, encode(static_cast<std::uint64_t>(options.stop_before.has_value())));
  hash_bytes(hash, encode(options.stop_before.value_or(0)));
  hash_bytes(hash, encode(static_cast<std::uint64_t>(options.use_ram_page_table)));
  hash_bytes(hash, encode(static_cast<std::uint64_t>(options.link_spans)));
  hash_bytes(hash, encode(image.variants.size()));
  for (const auto &variant : image.variants) {
    hash_bytes(hash, encode(variant.id));
    hash_bytes(hash, encode(variant.spans.size()));
    for (const auto &span : variant.spans) {
      hash_bytes(hash, encode(span.address));
      hash_field(hash, span.bytes);
    }
  }
  return hash.final();
}

void append(std::vector<std::byte> &artifact, std::span<const std::byte> data) {
  artifact.insert(artifact.end(), data.begin(), data.end());
}

}

std::vector<std::byte>
begin_artifact(const CodeImage &image, const CompileOptions &options, std::string_view target) {
  std::vector<std::byte> artifact;
  const auto key = fingerprint(image, options, target);
  append(artifact, bytes(magic));
  append(artifact, std::as_bytes(std::span(key)));
  return artifact;
}

void append_artifact_object(std::vector<std::byte> &artifact, std::span<const std::byte> object) {
  append(artifact, encode(object.size()));
  append(artifact, object);
}

void finish_artifact(std::vector<std::byte> &artifact) {
  llvm::SHA256 hash;
  hash_bytes(hash, artifact);
  const auto digest = hash.final();
  append(artifact, std::as_bytes(std::span(digest)));
}

std::optional<std::span<const std::byte>> read_artifact(const CodeImage &image,
                                                        const CompileOptions &options,
                                                        std::string_view target,
                                                        std::span<const std::byte> artifact) {
  if (artifact.size() < header_size + digest_size ||
      !std::ranges::equal(artifact.first(magic.size()), bytes(magic))) {
    return std::nullopt;
  }
  const auto key = fingerprint(image, options, target);
  if (!std::ranges::equal(artifact.subspan(magic.size(), digest_size),
                          std::as_bytes(std::span(key)))) {
    return std::nullopt;
  }
  const auto body = artifact.first(artifact.size() - digest_size);
  llvm::SHA256 hash;
  hash_bytes(hash, body);
  const auto digest = hash.final();
  if (!std::ranges::equal(artifact.last(digest_size), std::as_bytes(std::span(digest)))) {
    return std::nullopt;
  }
  return body.subspan(header_size);
}

std::optional<std::span<const std::byte>> take_artifact_object(std::span<const std::byte> &data) {
  std::array<std::byte, sizeof(std::uint64_t)> encoded{};
  if (data.size() < encoded.size()) { return std::nullopt; }
  std::ranges::copy(data.first(encoded.size()), encoded.begin());
  auto size = std::bit_cast<std::uint64_t>(encoded);
  if constexpr (std::endian::native == std::endian::big) { size = std::byteswap(size); }
  const auto payload = data.subspan(encoded.size());
  if (size == 0 || size > payload.size()) { return std::nullopt; }
  const auto object = payload.first(static_cast<std::size_t>(size));
  data = payload.subspan(object.size());
  return object;
}

}
