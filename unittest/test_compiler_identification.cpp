// Copyright (C) 2027 Ccache contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "testutil.hpp"

#include <ccache/compiler/identification.hpp>
#include <ccache/util/file.hpp>
#include <ccache/util/filesystem.hpp>

#include <doctest/doctest.h>

namespace fs = util::filesystem;
using TestUtil::TestContext;

TEST_SUITE_BEGIN("compiler_identification");

TEST_CASE("guess_compiler")
{
  TestContext test_context;

  SUBCASE("Compiler not in file system")
  {
    CHECK(compiler::guess_compiler("/test/prefix/clang")
          == CompilerType::clang);
    CHECK(compiler::guess_compiler("/test/prefix/clang-3.8")
          == CompilerType::clang);
    CHECK(compiler::guess_compiler("/test/prefix/clang++")
          == CompilerType::clang);
    CHECK(compiler::guess_compiler("/test/prefix/clang++-10")
          == CompilerType::clang);

    CHECK(compiler::guess_compiler("/test/prefix/gcc") == CompilerType::gcc);
    CHECK(compiler::guess_compiler("/test/prefix/gcc-4.8")
          == CompilerType::gcc);
    CHECK(compiler::guess_compiler("/test/prefix/g++") == CompilerType::gcc);
    CHECK(compiler::guess_compiler("/test/prefix/g++-9") == CompilerType::gcc);
    CHECK(compiler::guess_compiler("/test/prefix/x86_64-w64-mingw32-gcc-posix")
          == CompilerType::gcc);

    CHECK(compiler::guess_compiler("/test/prefix/nvcc") == CompilerType::nvcc);
    CHECK(compiler::guess_compiler("/test/prefix/nvcc-10.1.243")
          == CompilerType::nvcc);

    CHECK(compiler::guess_compiler("/test/prefix/qcc") == CompilerType::qcc);
    CHECK(compiler::guess_compiler("/test/prefix/q++") == CompilerType::qcc);

    CHECK(compiler::guess_compiler("/test/prefix/x") == CompilerType::other);
    CHECK(compiler::guess_compiler("/test/prefix/cc") == CompilerType::other);
    CHECK(compiler::guess_compiler("/test/prefix/c++") == CompilerType::other);
  }

#ifndef _WIN32
  SUBCASE("Follow symlink to actual compiler")
  {
    const auto cwd = *fs::current_path();
    REQUIRE(util::write_file(cwd / "gcc", ""));
    CHECK(fs::create_symlink("gcc", cwd / "intermediate"));
    const auto cc = cwd / "cc";
    CHECK(fs::create_symlink("intermediate", cc));

    CHECK(compiler::guess_compiler(cc) == CompilerType::gcc);
  }

  SUBCASE("Classify clang-cl symlink to clang")
  {
    const auto cwd = *fs::current_path();
    REQUIRE(util::write_file(cwd / "clang", ""));
    const auto clang_cl = cwd / "clang-cl";
    CHECK(fs::create_symlink("clang", clang_cl));

    CHECK(compiler::guess_compiler(clang_cl) == CompilerType::clang_cl);
  }

  SUBCASE("Probe hardlink for actual compiler, gcc")
  {
    const auto cwd = *fs::current_path();
    const auto cc = cwd / "cc";
    const auto gcc = cwd / "gcc";
    REQUIRE(util::write_file(cwd / "cc", ""));
    CHECK(fs::create_hard_link(cc, gcc));

    CHECK(compiler::guess_compiler(cc) == CompilerType::gcc);
  }

  SUBCASE("Probe hardlink for actual compiler, clang")
  {
    const auto cwd = *fs::current_path();
    const auto cc = cwd / "cc";
    const auto clang = cwd / "clang";
    REQUIRE(util::write_file(cwd / "cc", ""));
    CHECK(fs::create_hard_link(cc, clang));

    CHECK(compiler::guess_compiler(cc) == CompilerType::clang);
  }

  SUBCASE("Probe hardlink for actual compiler, gcc+clang")
  {
    const auto cwd = *fs::current_path();
    const auto cc = cwd / "cc";
    const auto gcc = cwd / "gcc";
    const auto clang = cwd / "clang";
    REQUIRE(util::write_file(cwd / "cc", ""));
    CHECK(fs::create_hard_link(cc, gcc));
    CHECK(fs::create_hard_link(cc, clang));

    CHECK(compiler::guess_compiler(cc) == CompilerType::clang);
  }
#endif
}

TEST_SUITE_END();
