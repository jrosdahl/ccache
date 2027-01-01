// Copyright (C) 2027 Ccache contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "testutil.hpp"

#include <ccache/compiler/check.hpp>
#include <ccache/util/file.hpp>
#include <ccache/util/format.hpp>

#include <doctest/doctest.h>

#include <sys/stat.h>

#include <vector>

using TestUtil::TestContext;

static std::vector<std::string>
get_output(const std::string& command)
{
#ifdef _WIN32
  REQUIRE(util::write_file("command.bat", FMT("@echo off\r\n{}\r\n", command)));
  auto outputs = compiler::get_compiler_check_output("command.bat", "not used");
#else
  REQUIRE(util::write_file("command.sh", FMT("#!/bin/sh\n{}\n", command)));
  chmod("command.sh", 0555);
  auto outputs =
    compiler::get_compiler_check_output("./command.sh", "not used");
#endif
  REQUIRE(outputs);
  return *outputs;
}

TEST_SUITE_BEGIN("compiler_check");

TEST_CASE("get_compiler_check_output_simple")
{
  TestContext test_context;

  const auto output = get_output("echo");
  CHECK(output == get_output("echo"));
}

TEST_CASE("get_compiler_check_output_space_removal")
{
  TestContext test_context;

  const auto output = get_output("echo");
  CHECK(output == get_output(" echo "));
}

TEST_CASE("get_compiler_check_output_inequality")
{
  TestContext test_context;

  const auto output = get_output("echo foo");
  CHECK(output != get_output("echo bar"));
}

TEST_CASE("get_compiler_check_output_compiler_substitution")
{
  TestContext test_context;

  const auto expected = get_output("echo foo");
#ifdef _WIN32
  REQUIRE(util::write_file("command.bat", "@echo off\r\necho foo\r\n"));
  const auto output =
    compiler::get_compiler_check_output("%compiler%", "command.bat");
#else
  const auto output =
    compiler::get_compiler_check_output("%compiler% foo", "echo");
#endif
  REQUIRE(output);
  CHECK(*output == expected);
}

TEST_CASE("get_compiler_check_output_stdout_versus_stderr")
{
  TestContext test_context;

#ifdef _WIN32
  REQUIRE(util::write_file("stderr.bat", "@echo off\r\necho foo>&2\r\n"));
  const auto output = get_output("echo foo");
  CHECK(output == get_output("stderr.bat"));
#else
  const auto output = get_output("echo foo");
  CHECK(output == get_output("echo foo >&2"));
#endif
}

TEST_CASE("get_compiler_check_output_multiple_commands")
{
  TestContext test_context;

#ifdef _WIN32
  REQUIRE(util::write_file("foo.bat", "@echo off\r\necho foo\r\n"));
  REQUIRE(util::write_file("bar.bat", "@echo off\r\necho bar\r\n"));
  const auto output =
    compiler::get_compiler_check_output("foo.bat; bar.bat", "not used");
  const std::vector<std::string> expected = {"foo\r\n", "bar\r\n"};
#else
  const auto output =
    compiler::get_compiler_check_output("echo foo; echo bar", "not used");
  const std::vector<std::string> expected = {"foo\n", "bar\n"};
#endif
  REQUIRE(output);
  CHECK(*output == expected);
}

TEST_CASE("get_compiler_check_output_error_handling")
{
  TestContext test_context;

  CHECK(!compiler::get_compiler_check_output("false; true", "not used"));
}

TEST_SUITE_END();
