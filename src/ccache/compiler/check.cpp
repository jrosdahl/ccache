// Copyright (C) 2027 Ccache contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "check.hpp"

#include <ccache/compiler/metadatacache.hpp>
#include <ccache/context.hpp>
#include <ccache/execute.hpp>
#include <ccache/hash.hpp>
#include <ccache/hashutil.hpp>
#include <ccache/util/args.hpp>
#include <ccache/util/direntry.hpp>
#include <ccache/util/environment.hpp>
#include <ccache/util/exec.hpp>
#include <ccache/util/file.hpp>
#include <ccache/util/filesystem.hpp>
#include <ccache/util/logging.hpp>
#include <ccache/util/path.hpp>
#include <ccache/util/string.hpp>
#include <ccache/util/time.hpp>

#include <optional>

namespace fs = util::filesystem;

namespace compiler {

#ifdef __APPLE__
static fs::path
find_xcode_compiler(const fs::path& compiler_name)
{
  // Find the real compiler binary that /usr/bin/clang(++) invokes on macOS. The
  // /usr/bin/clang(++) executables are shims that redirect to different
  // compilers based on DEVELOPER_DIR or xcode-select configuration.
  //
  // Priority order, which mimics xcrun behavior:
  //
  // 1. Xcode toolchain installation
  // 2. Command Line Tools (CLT)
  //
  // If not found, fall back to /usr/bin/<compiler_name>.

  std::optional<fs::path> developer_dir = util::getenv_path("DEVELOPER_DIR");
  if (!developer_dir) {
    const fs::path xcode_select_link = "/var/db/xcode_select_link";
    if (fs::exists(xcode_select_link)) {
      auto content = util::read_file<std::string>(xcode_select_link);
      if (content) {
        developer_dir = util::strip_whitespace(*content);
      }
    }
  }

  if (developer_dir && fs::is_directory(*developer_dir)) {
    // Try Xcode toolchain installation
    const fs::path xcode_compiler =
      *developer_dir / "Toolchains/XcodeDefault.xctoolchain/usr/bin"
      / compiler_name;
    if (fs::is_regular_file(xcode_compiler)) {
      return xcode_compiler;
    }

    // Try Command Line Tools (CLT) installation
    const fs::path clt_compiler = *developer_dir / "usr/bin" / compiler_name;
    if (fs::is_regular_file(clt_compiler)) {
      return clt_compiler;
    }
  }

  // Fall back to the shim itself (shouldn't normally happen).
  return fs::path("/usr/bin") / compiler_name;
}
#endif

fs::path
compiler_check_path(const fs::path& invocation_path)
{
#ifdef _WIN32
  return util::add_exe_suffix(invocation_path);
#elif defined(__APPLE__)
  // Try to find the real compiler that /usr/bin/clang(++) runs.
  return invocation_path.native() == "/usr/bin/clang"
             || invocation_path.native() == "/usr/bin/clang++"
           ? find_xcode_compiler(invocation_path.filename())
           : invocation_path;
#else
  return invocation_path;
#endif
}

static tl::expected<std::string, std::string>
get_command_output(const std::string& command, const std::string& compiler)
{
  util::Args args = util::Args::from_string(command);
  if (args.empty()) {
    return tl::unexpected("Empty compiler check command");
  }
#ifdef _WIN32
  // CreateProcess does not search PATH.
  auto full_path =
    find_executable_in_path(args[0], util::getenv_path_list("PATH")).string();
  if (!full_path.empty()) {
    args[0] = full_path;
  }
#endif

  for (size_t i = 0; i < args.size(); i++) {
    if (args[i] == "%compiler%") {
      args[i] = compiler;
    }
  }

  return util::exec_to_string(args);
}

tl::expected<std::vector<std::string>, std::string>
get_compiler_check_output(const std::string& command,
                          const std::string& compiler)
{
  std::vector<std::string> outputs;
  for (const auto& cmd : util::split_into_strings(command, ";")) {
    auto output = get_command_output(cmd, compiler);
    if (!output) {
      return tl::unexpected(output.error());
    }
    outputs.push_back(std::move(*output));
  }
  return outputs;
}

tl::expected<void, core::Statistic>
hash_compiler(const Context& ctx,
              Hash& hash,
              const util::DirEntry& dir_entry,
              const fs::path& path,
              bool allow_command)
{
  if (ctx.config.compiler_check() == "none") {
    // Do nothing.
  } else if (ctx.config.compiler_check() == "mtime") {
    hash.hash_delimiter("cc_mtime");
    hash.hash(dir_entry.size());
    hash.hash(util::nsec_tot(dir_entry.mtime()));
  } else if (ctx.config.compiler_check().starts_with("string:")) {
    hash.hash_delimiter("cc_hash");
    hash.hash(&ctx.config.compiler_check()[7]);
  } else if (ctx.config.compiler_check() == "content") {
    const auto digest = content_digest(ctx, dir_entry);
    if (!digest) {
      return tl::unexpected(core::Statistic::compiler_check_failed);
    }
    hash.hash_delimiter("cc_content");
    hash.hash(*digest);
  } else if (!allow_command) {
    hash.hash_delimiter("cc_content");
    hash_binary_file(ctx, hash, path);
  } else { // command string
    const auto outputs =
      get_compiler_check_output(ctx.config.compiler_check(), ctx.orig_args[0]);
    if (!outputs) {
      LOG("Error executing compiler check command: {}", outputs.error());
      LOG("Failure running compiler check command: {}",
          ctx.config.compiler_check());
      return tl::unexpected(core::Statistic::compiler_check_failed);
    }
    for (const auto& output : *outputs) {
      hash.hash(output);
    }
  }
  return {};
}

} // namespace compiler
