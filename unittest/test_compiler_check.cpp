// Copyright (C) 2027 Ccache contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "testutil.hpp"

#include <ccache/compiler/check.hpp>
#include <ccache/hash.hpp>
#include <ccache/util/file.hpp>
#include <ccache/util/format.hpp>

#include <doctest/doctest.h>

#include <sys/stat.h>

using TestUtil::TestContext;

static bool
hco(Hash& hash, const std::string& command, const std::string& compiler)
{
#ifdef _WIN32
  REQUIRE(util::write_file("command.bat", FMT("@echo off\r\n{}\r\n", command)));
  return compiler::hash_command_output(hash, "command.bat", compiler);
#else
  REQUIRE(util::write_file("command.sh", FMT("#!/bin/sh\n{}\n", command)));
  chmod("command.sh", 0555);
  return compiler::hash_command_output(hash, "./command.sh", compiler);
#endif
}

TEST_SUITE_BEGIN("compiler_check");

TEST_CASE("hash_command_output_simple")
{
  TestContext test_context;

  Hash h1;
  Hash h2;

  CHECK(hco(h1, "echo", "not used"));
  CHECK(hco(h2, "echo", "not used"));
  CHECK(h1.digest() == h2.digest());
}

TEST_CASE("hash_command_output_space_removal")
{
  TestContext test_context;

  Hash h1;
  Hash h2;

  CHECK(hco(h1, "echo", "not used"));
  CHECK(hco(h2, " echo ", "not used"));
  CHECK(h1.digest() == h2.digest());
}

TEST_CASE("hash_command_output_hash_inequality")
{
  TestContext test_context;

  Hash h1;
  Hash h2;

  CHECK(hco(h1, "echo foo", "not used"));
  CHECK(hco(h2, "echo bar", "not used"));
  CHECK(h1.digest() != h2.digest());
}

TEST_CASE("hash_command_output_compiler_substitution")
{
  TestContext test_context;

  Hash h1;
  Hash h2;

  CHECK(hco(h1, "echo foo", "not used"));
#ifdef _WIN32
  REQUIRE(util::write_file("command.bat", "@echo off\r\necho foo\r\n"));
  CHECK(compiler::hash_command_output(h2, "%compiler%", "command.bat"));
#else
  CHECK(compiler::hash_command_output(h2, "%compiler% foo", "echo"));
#endif
  CHECK(h1.digest() == h2.digest());
}

TEST_CASE("hash_command_output_stdout_versus_stderr")
{
  TestContext test_context;

  Hash h1;
  Hash h2;

#ifdef _WIN32
  REQUIRE(util::write_file("stderr.bat", "@echo off\r\necho foo>&2\r\n"));
  CHECK(hco(h1, "echo foo", "not used"));
  CHECK(hco(h2, "stderr.bat", "not used"));
#else
  CHECK(hco(h1, "echo foo", "not used"));
  CHECK(hco(h2, "echo foo >&2", "not used"));
#endif
  CHECK(h1.digest() == h2.digest());
}

TEST_CASE("hash_multicommand_output")
{
  TestContext test_context;

  Hash h1;
  Hash h2;

#ifdef _WIN32
  h2.hash("foo\r\nbar\r\n");
  REQUIRE(util::write_file("foo.bat", "@echo off\r\necho foo\r\n"));
  REQUIRE(util::write_file("bar.bat", "@echo off\r\necho bar\r\n"));
  CHECK(compiler::hash_multicommand_output(h1, "foo.bat; bar.bat", "not used"));
#else
  h2.hash("foo\nbar\n");
  CHECK(
    compiler::hash_multicommand_output(h1, "echo foo; echo bar", "not used"));
  CHECK(h1.digest() == h2.digest());
#endif
}

TEST_CASE("hash_multicommand_output_error_handling")
{
  TestContext test_context;

  Hash h1;
  Hash h2;

  CHECK(!compiler::hash_multicommand_output(h2, "false; true", "not used"));
}

TEST_SUITE_END();
