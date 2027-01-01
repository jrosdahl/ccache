// Copyright (C) 2027 Ccache contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <ccache/core/statistic.hpp>
#include <ccache/util/expected.hpp>

#include <filesystem>
#include <string>
#include <vector>

class Context;
class Hash;

namespace util {
class DirEntry;
}

namespace compiler {

std::filesystem::path
compiler_check_path(const std::filesystem::path& invocation_path);

// Hash mtime or content of a file, or the output of a command, according to
// the CCACHE_COMPILERCHECK setting.
tl::expected<void, core::Statistic>
hash_compiler(const Context& ctx,
              Hash& hash,
              const util::DirEntry& dir_entry,
              const std::filesystem::path& path,
              bool allow_command);

// Run semicolon-separated commands, substituting %compiler% in each command.
tl::expected<std::vector<std::string>, std::string>
get_compiler_check_output(const std::string& command,
                          const std::string& compiler);

} // namespace compiler
