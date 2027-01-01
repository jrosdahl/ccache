// Copyright (C) 2027 Ccache contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <ccache/config.hpp>
#include <ccache/core/statistic.hpp>
#include <ccache/util/expected.hpp>

#include <compare>
#include <filesystem>
#include <optional>

class Context;

namespace compiler {

struct CompilerVersion
{
  unsigned major;
  unsigned minor;
  unsigned patch;

  // clang-format off
  auto operator<=>(const CompilerVersion&) const = default;
  // clang-format on
};

struct CompilerIdentification
{
  CompilerType type = CompilerType::other;
  std::optional<CompilerVersion> version;
  bool apple_clang = false;
};

CompilerType guess_compiler(const std::filesystem::path& path);

tl::expected<CompilerIdentification, core::Statistic>
identify(Context& ctx, CompilerType guessed_type);

} // namespace compiler
