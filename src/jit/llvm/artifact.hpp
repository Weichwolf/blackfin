// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "blackfin/core.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace blackfin {

std::vector<std::byte>
begin_artifact(const CodeImage &image, const CompileOptions &options, std::string_view target);
void append_artifact_object(std::vector<std::byte> &artifact, std::span<const std::byte> object);
void finish_artifact(std::vector<std::byte> &artifact);

std::optional<std::span<const std::byte>> read_artifact(const CodeImage &image,
                                                        const CompileOptions &options,
                                                        std::string_view target,
                                                        std::span<const std::byte> artifact);
std::optional<std::span<const std::byte>> take_artifact_object(std::span<const std::byte> &data);

}
