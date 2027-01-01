// Copyright (C) 2027 Ccache contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "argumentfile.hpp"

#include <ccache/util/logging.hpp>
#include <ccache/util/string.hpp>

namespace compiler {

std::optional<core::Statistic>
expand_argument_file(util::Args& args,
                     size_t& i,
                     std::string_view arg,
                     util::Args::ResponseFileFormat format,
                     bool allow_nvcc_options_file)
{
  if (arg.starts_with("@") || arg.starts_with("-@")) {
    const std::string filename(arg.substr(arg.starts_with("@") ? 1 : 2));
    const auto file_args = util::Args::from_response_file(filename, format);
    if (!file_args) {
      LOG("Couldn't read arg file {}", filename);
      return core::Statistic::bad_compiler_arguments;
    }

    args.replace(i, *file_args);
    --i;
    return core::Statistic::none;
  }

  if (allow_nvcc_options_file && (arg == "-optf" || arg == "--options-file")) {
    if (i == args.size() - 1) {
      LOG("Expected argument after {}", args[i]);
      return core::Statistic::bad_compiler_arguments;
    }
    ++i;

    util::Args expanded_args;
    for (const auto& path : util::split_into_strings(args[i], ",")) {
      auto file_args = util::Args::from_response_file(
        path, util::Args::ResponseFileFormat::posix);
      if (!file_args) {
        LOG("Couldn't read CUDA options file {}", path);
        return core::Statistic::bad_compiler_arguments;
      }
      expanded_args.push_back(*file_args);
    }
    args.insert(i + 1, expanded_args);
    return core::Statistic::none;
  }

  return std::nullopt;
}

} // namespace compiler
