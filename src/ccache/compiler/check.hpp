// Copyright (C) 2027 Ccache contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <ccache/core/statistic.hpp>
#include <ccache/util/expected.hpp>

#include <filesystem>
#include <string>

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

// Hash the output of `command` (not executed via a shell). A "%compiler%"
// string in `command` will be replaced with `compiler`.
bool hash_command_output(Hash& hash,
                         const std::string& command,
                         const std::string& compiler);

// Like `hash_command_output` but for each semicolon-separated command in
// `command`.
bool hash_multicommand_output(Hash& hash,
                              const std::string& command,
                              const std::string& compiler);

} // namespace compiler
