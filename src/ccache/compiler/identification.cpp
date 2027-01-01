// Copyright (C) 2027 Ccache contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "identification.hpp"

#include <ccache/util/filesystem.hpp>
#include <ccache/util/format.hpp>
#include <ccache/util/logging.hpp>
#include <ccache/util/path.hpp>
#include <ccache/util/string.hpp>

namespace fs = util::filesystem;

namespace compiler {

#ifndef _WIN32

static fs::path
follow_symlinks(const fs::path& path)
{
  // Follow symlinks to the real compiler to learn its name. We're not using
  // util::real_path in order to save some unnecessary stat calls.
  fs::path p = path;
  // Stop after 40 hops to terminate symlink cycles (Linux's limit is 40).
  for (int i = 0; i < 40; ++i) {
    auto symlink_target = fs::read_symlink(p);
    if (!symlink_target) {
      // Not a symlink.
      break;
    }
    if (symlink_target->is_absolute()) {
      p = *symlink_target;
    } else {
      p = p.parent_path() / *symlink_target;
    }
  }
  return p;
}

static fs::path
probe_generic_compiler(const fs::path& path)
{
  // Detect whether a generically named compiler (e.g. /usr/bin/cc) is a hard
  // link to a compiler with a more specific name.
  auto name = util::pstr(path.filename()).str();
  if (name == "cc" || name == "c++") {
    static const char* candidate_names[] = {"clang", "clang++", "gcc", "g++"};
    for (const char* candidate_name : candidate_names) {
      fs::path candidate = path.parent_path() / candidate_name;
      if (fs::equivalent(candidate, path)) {
        LOG("Detected that {} is equivalent to {} when guessing compiler type",
            path,
            candidate);
        return candidate;
      }
    }
  }
  return path;
}

#endif

static CompilerType
do_guess_compiler(const fs::path& path)
{
  const auto filename = util::to_lowercase(util::pstr(path.filename()).str());
  std::string_view name = filename;
#ifdef _WIN32
  if (name.ends_with(".exe")) {
    name.remove_suffix(4);
  }
#endif

  if (name.find("clang-cl") != std::string_view::npos) {
    return CompilerType::clang_cl;
  } else if (name.find("clang") != std::string_view::npos) {
    return CompilerType::clang;
  } else if (name.find("gcc") != std::string_view::npos
             || name.find("g++") != std::string_view::npos) {
    return CompilerType::gcc;
  } else if (name.find("nvcc") != std::string_view::npos) {
    return CompilerType::nvcc;
  } else if (name == "qcc" || name == "q++") {
    return CompilerType::qcc;
  } else if (name == "icl") {
    return CompilerType::icl;
  } else if (name == "icx") {
    return CompilerType::icx;
  } else if (name == "icx-cl") {
    return CompilerType::icx_cl;
  } else if (name == "cl") {
    return CompilerType::msvc;
  } else {
    return CompilerType::other;
  }
}

CompilerType
guess_compiler(const fs::path& path)
{
  CompilerType type = do_guess_compiler(path);
#ifdef _WIN32
  return type;
#else
  if (type == CompilerType::other) {
    const fs::path real_path = follow_symlinks(path);
    if (real_path != path) {
      LOG("Followed symlinks from {} to {} when guessing compiler type",
          path,
          real_path);
    }
    return do_guess_compiler(probe_generic_compiler(real_path));
  } else {
    return type;
  }
#endif
}

} // namespace compiler
