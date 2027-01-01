// Copyright (C) 2027 Ccache contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <ccache/core/statistic.hpp>
#include <ccache/util/args.hpp>

#include <cstddef>
#include <optional>
#include <string_view>

namespace compiler {

// Expand an argument file at index i, adjusting i so that the next iteration of
// the argument processing loop starts with the first expanded argument. Return
// std::nullopt if it is not an argument file option, otherwise the result of
// expanding it (Statistic::none on success).
std::optional<core::Statistic>
expand_argument_file(util::Args& args,
                     size_t& i,
                     std::string_view arg,
                     util::Args::ResponseFileFormat format,
                     bool allow_nvcc_options_file);

} // namespace compiler
