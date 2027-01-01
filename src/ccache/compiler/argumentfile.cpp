// Copyright (C) 2027 Ccache contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "argumentfile.hpp"

#include <ccache/util/direntry.hpp>
#include <ccache/util/expected.hpp>
#include <ccache/util/logging.hpp>
#include <ccache/util/string.hpp>

namespace compiler {

static tl::expected<util::Args, core::Statistic>
read_argument_file(const std::string& path,
                   util::Args::ResponseFileFormat format)
{
  const util::DirEntry entry(path, util::DirEntry::LogOnError::yes);
  if (!entry.exists()) {
    return tl::unexpected(core::Statistic::bad_compiler_arguments);
  }
  if (!entry.is_regular_file()) {
    LOG("Not a regular argument file: {}", path);
    return tl::unexpected(core::Statistic::unsupported_compiler_option);
  }

  auto args = util::Args::from_response_file(path, format);
  if (!args) {
    return tl::unexpected(core::Statistic::bad_compiler_arguments);
  }
  return std::move(*args);
}

std::optional<core::Statistic>
expand_argument_file(util::Args& args,
                     size_t& i,
                     std::string_view arg,
                     util::Args::ResponseFileFormat format,
                     bool allow_nvcc_options_file)
{
  if (arg.starts_with("@") || arg.starts_with("-@")) {
    const std::string filename(arg.substr(arg.starts_with("@") ? 1 : 2));
    const auto file_args = read_argument_file(filename, format);
    if (!file_args) {
      return file_args.error();
    }

    args.replace(i, *file_args);
    --i;
    return core::Statistic::none;
  }

  if (allow_nvcc_options_file) {
    const auto [option, value] = util::split_once_into_views(arg, '=');
    if (option != "-optf" && option != "--options-file") {
      return std::nullopt;
    }
    if (!value) {
      if (i == args.size() - 1) {
        LOG("Expected argument after {}", args[i]);
        return core::Statistic::bad_compiler_arguments;
      }
      ++i;
    }

    util::Args expanded_args;
    for (const auto& path :
         util::split_into_strings(value.value_or(args[i]), ",")) {
      auto file_args =
        read_argument_file(path, util::Args::ResponseFileFormat::posix);
      if (!file_args) {
        return file_args.error();
      }
      expanded_args.push_back(*file_args);
    }
    args.insert(i + 1, expanded_args);
    return core::Statistic::none;
  }

  return std::nullopt;
}

} // namespace compiler
