// Copyright (C) 2027 Ccache contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "identification.hpp"

#include <ccache/ccache.hpp>
#include <ccache/compiler/argumentfile.hpp>
#include <ccache/compiler/check.hpp>
#include <ccache/compiler/metadatacache.hpp>
#include <ccache/compopt.hpp>
#include <ccache/context.hpp>
#include <ccache/execute.hpp>
#include <ccache/util/direntry.hpp>
#include <ccache/util/environment.hpp>
#include <ccache/util/exec.hpp>
#include <ccache/util/file.hpp>
#include <ccache/util/filesystem.hpp>
#include <ccache/util/format.hpp>
#include <ccache/util/logging.hpp>
#include <ccache/util/path.hpp>
#include <ccache/util/string.hpp>
#include <ccache/util/temporaryfile.hpp>
#include <ccache/util/time.hpp>
#include <ccache/util/umaskscope.hpp>

#include <chrono>
#include <cstdlib>
#include <limits>
#include <tuple>

// To identify a compiler, ccache asks it to preprocess a small C file. The file
// uses predefined macros to emit the compiler type and version.
//
// Compiler identification uses two kinds of records in the temporary directory:
//
// - compiler-probe-<key>: the result of a compiler probe
// - compiler-digest-<key>: a hash digest of the compiler's content
//
// Each filename contains a hash of the inputs needed to look up that record.
//
// compiler-probe-<key> contains compiler type and version fields extracted from
// the preprocessor output, or "-" for a recent failed probe. Its key includes:
//
// - the C source code sent to the preprocessor
// - the ccache version and the probe record format version
// - the compiler invocation path, the executable selected by that path and
//   the type used to interpret the probe
// - the command-line prefix and arguments used when running the probe (such as
//   -E and the host compiler selected with -ccbin)
// - selected environment variables
// - the compiler_check identity, which comes from the executable digest for
//   "content", file metadata for "mtime" (the default) and "none", the
//   configured value for "string:" or the output of a custom check command.
//
// compiler-digest-<key> contains the hexadecimal digest of the executable's
// contents. Its key includes:
//
// - hostname
// - compiler device
// - compiler inode
// - compiler size
// - compiler modification time
// - compiler change time
//
// Reusing the digest avoids rereading an unchanged executable. The digest
// contributes to both the compilation cache key and the probe key with
// "content".
//
// On a cache miss, a writer locks the adjacent .lock file and checks again
// before doing the work. It publishes the record atomically. If the lock
// cannot be acquired, the invocation probes independently.

namespace fs = util::filesystem;
using namespace std::chrono_literals;

namespace compiler {

static constexpr uint8_t k_format_version = 1;
static constexpr auto k_successful_probe_max_age = 24h;
static constexpr auto k_failed_probe_max_age = 5s;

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
  } else if (name == "icx" || name == "icpx") {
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

static constexpr std::string_view k_probe_marker = "ccache_compiler_probe ";
static constexpr std::string_view k_probe_source = R"(
#if defined(__NVCC__)
ccache_compiler_probe nvcc __CUDACC_VER_MAJOR__ __CUDACC_VER_MINOR__ __CUDACC_VER_BUILD__
#elif defined(__INTEL_LLVM_COMPILER)
ccache_compiler_probe intel-llvm __INTEL_LLVM_COMPILER 0 0
#elif defined(__INTEL_COMPILER)
#  if defined(_MSC_VER)
#    define CCACHE_INTEL_CLASSIC_TYPE icl
#  else
#    define CCACHE_INTEL_CLASSIC_TYPE icc
#  endif
#  if defined(__INTEL_COMPILER_UPDATE)
ccache_compiler_probe CCACHE_INTEL_CLASSIC_TYPE __INTEL_COMPILER __INTEL_COMPILER_UPDATE 1
#  else
ccache_compiler_probe CCACHE_INTEL_CLASSIC_TYPE __INTEL_COMPILER 0 0
#  endif
#elif defined(__CUDACC__) || defined(__NVCOMPILER)
ccache_compiler_probe unknown
#elif defined(__QNX__) || defined(__QNXNTO__)
#  if defined(__clang__)
ccache_compiler_probe qnx-clang __clang_major__ __clang_minor__ __clang_patchlevel__
#  elif defined(__GNUC__) && defined(__GNUC_PATCHLEVEL__)
ccache_compiler_probe qnx-gcc __GNUC__ __GNUC_MINOR__ __GNUC_PATCHLEVEL__
#  else
ccache_compiler_probe unknown
#  endif
#elif defined(__apple_build_version__) && defined(__clang__)
ccache_compiler_probe apple-clang __clang_major__ __clang_minor__ __clang_patchlevel__
#elif defined(__clang__) && defined(_MSC_VER)
ccache_compiler_probe clang-msvc __clang_major__ __clang_minor__ __clang_patchlevel__
#elif defined(__clang__)
ccache_compiler_probe clang __clang_major__ __clang_minor__ __clang_patchlevel__
#elif defined(_MSC_VER) && defined(_MSC_FULL_VER)
ccache_compiler_probe msvc _MSC_VER _MSC_FULL_VER 0
#elif defined(__GNUC__) && defined(__GNUC_PATCHLEVEL__)
ccache_compiler_probe gcc __GNUC__ __GNUC_MINOR__ __GNUC_PATCHLEVEL__
#else
ccache_compiler_probe unknown
#endif
)";

static std::optional<CompilerIdentification>
parse_intel_probe(std::string_view family,
                  CompilerType guess,
                  const CompilerVersion& version)
{
  if (family == "intel-llvm") {
    // The Intel LLVM compiler version follows CMake's implementation:
    // <https://github.com/Kitware/CMake/blob/v3.28.0/Modules/Compiler/
    // IntelLLVM-DetermineCompiler.cmake>
    //
    // __INTEL_LLVM_COMPILER uses YYYYMP before 2021.2 and YYYYMMPP
    // thereafter.
    const unsigned base = version.major < 1000000 ? 10 : 100;
    const auto decoded_version = CompilerVersion{
      .major = version.major / (base * base),
      .minor = version.major / base % base,
      .patch = version.major % base,
    };
    return CompilerIdentification{
      guess == CompilerType::icx_cl ? guess : CompilerType::icx,
      decoded_version};
  }

  // The Intel compiler version follows CMake's implementation:
  // <https://github.com/Kitware/CMake/blob/v3.28.0/Modules/Compiler/
  // Intel-DetermineCompiler.cmake>
  //
  // __INTEL_COMPILER uses VRP before 2021, VVVV from 2021 onward and VVVVRP
  // for some 2021 beta releases. The third field says whether
  // __INTEL_COMPILER_UPDATE is defined.
  if (version.patch > 1 || (version.patch == 0 && version.minor != 0)) {
    return std::nullopt;
  }
  const auto type = family == "icl" ? CompilerType::icl : CompilerType::other;
  if (version.major < 2021 || version.major == 202110
      || version.major == 202111) {
    const auto decoded_version = CompilerVersion{
      .major = version.major / 100,
      .minor = version.major / 10 % 10,
      .patch = version.patch ? version.minor : version.major % 10,
    };
    return CompilerIdentification{type, decoded_version};
  }
  const auto decoded_version = CompilerVersion{
    .major = version.major,
    .minor = version.minor,
    .patch = 0,
  };
  return CompilerIdentification{type, decoded_version};
}

static std::optional<CompilerIdentification>
parse_probe(std::string_view record, CompilerType guess)
{
  const auto fields = util::split_into_views(record, " \t");

  if (record == "unknown" && guess == CompilerType::other) {
    return CompilerIdentification{guess, std::nullopt};
  }

  if (fields.size() != 4) {
    return std::nullopt;
  }

  constexpr auto max_component = std::numeric_limits<unsigned>::max();
  const auto major = util::parse_unsigned(fields[1], 0, max_component);
  const auto minor = util::parse_unsigned(fields[2], 0, max_component);
  const auto patch = util::parse_unsigned(fields[3], 0, max_component);
  if (!major || !minor || !patch) {
    return std::nullopt;
  }

  const CompilerVersion version{
    .major = static_cast<unsigned>(*major),
    .minor = static_cast<unsigned>(*minor),
    .patch = static_cast<unsigned>(*patch),
  };
  const auto family = fields[0];

  if (family == "qnx-gcc" || family == "qnx-clang") {
    // The target macros are shared by qcc and direct backend invocations.
    if (guess == CompilerType::other) {
      return CompilerIdentification{CompilerType::other, std::nullopt};
    }
    if (guess == CompilerType::qcc
        || (guess == CompilerType::gcc && family == "qnx-gcc")
        || (guess == CompilerType::clang && family == "qnx-clang")) {
      return CompilerIdentification{guess, version};
    }
    return std::nullopt;
  }

  // qcc delegates preprocessing, so backend macros without a QNX target are
  // insufficient to establish its version.
  if (guess == CompilerType::qcc) {
    return std::nullopt;
  }

  if (family == "gcc") {
    return CompilerIdentification{CompilerType::gcc, version};
  }

  if (family == "clang" || family == "apple-clang" || family == "clang-msvc") {
    if (family == "clang-msvc" && guess != CompilerType::clang
        && guess != CompilerType::clang_cl) {
      // Both compiler modes can expose the same MSVC compatibility macros.
      return CompilerIdentification{CompilerType::other, version};
    }
    return CompilerIdentification{
      .type = guess == CompilerType::clang_cl ? guess : CompilerType::clang,
      .version = version,
      .apple_clang = family == "apple-clang"};
  }

  if (family == "msvc") {
    // Older releases use four build digits in _MSC_FULL_VER.
    const auto divisor =
      version.minor / 100000 == version.major ? 100000 : 10000;
    if (version.minor / divisor != version.major) {
      return std::nullopt;
    }
    const auto decoded_version = CompilerVersion{
      .major = version.major / 100,
      .minor = version.major % 100,
      .patch = version.minor % divisor,
    };
    return CompilerIdentification{CompilerType::msvc, decoded_version};
  }

  if (family == "nvcc") {
    return CompilerIdentification{CompilerType::nvcc, version};
  }

  if (family == "intel-llvm" || family == "icl" || family == "icc") {
    return parse_intel_probe(family, guess, version);
  }

  return std::nullopt;
}

static tl::expected<util::Args, core::Statistic>
make_probe_arguments(const Context& ctx,
                     const fs::path& path,
                     CompilerType guess)
{
  util::Args args{path.string(), "-E"};

  // For compilers except NVCC and qcc, just preprocess using -E.
  if (guess != CompilerType::qcc && guess != CompilerType::nvcc) {
    return args;
  }

  // For NVCC and qcc we need to include backend selection options:
  //
  // - nvcc: Forward -ccbin/--compiler-bindir since preprocessing can fail if
  //         the default host compiler is unavailable or incompatible with NVCC.
  // - qcc:  Forward -V to identify the selected compiler backend.
  auto compiler_args = ctx.orig_args;
  for (size_t i = 1; i < compiler_args.size(); ++i) {
    const std::string_view arg = compiler_args[i];
    if (arg == "--") {
      break;
    }
    if (arg == "--ccache-skip") {
      ++i;
      continue;
    }

    const auto rsp_format = ctx.config.response_file_format();
    if (const auto r = expand_argument_file(
          compiler_args, i, arg, rsp_format, guess == CompilerType::nvcc)) {
      if (*r != core::Statistic::none) {
        return tl::unexpected(*r);
      }
      continue;
    }

    const auto [option, value] = util::split_once_into_views(arg, '=');
    bool takes_next_argument;
    if (guess == CompilerType::qcc && arg.starts_with("-V")) {
      takes_next_argument = arg == "-V" && i + 1 < compiler_args.size();
    } else if (guess == CompilerType::nvcc
               && (option == "-ccbin" || option == "--compiler-bindir")) {
      if (!value && i + 1 == compiler_args.size()) {
        continue;
      }
      takes_next_argument = !value;
    } else {
      // Skip operands that could be mistaken for backend selection options,
      // e.g. -ccbin in "-o -ccbin".
      if (arg == "-o" || compopt_takes_arg(arg)) {
        ++i;
      }
      continue;
    }

    args.push_back(compiler_args[i]);
    if (takes_next_argument) {
      ++i;
      args.push_back(compiler_args[i]);
    }
  }
  return args;
}

static std::optional<std::string>
compute_probe_key(Context& ctx,
                  CompilerType guess,
                  const fs::path& path,
                  const util::DirEntry& entry,
                  const util::Args& args)
{
  const auto& check = ctx.config.compiler_check();

  Hash hash;
  hash.hash_delimiter("compiler_preprocessor_probe");
  hash.hash(k_format_version);
  hash.hash_delimiter("ccache_version");
  hash.hash(CCACHE_VERSION);
  hash.hash_delimiter("probe_source");
  hash.hash(k_probe_source);
  hash.hash_delimiter("compiler_type");
  hash.hash(compiler_type_to_string(guess));
  if (entry.path() != path) {
    hash.hash_delimiter("compiler_check_path");
    hash.hash(entry.path());
  }

  for (const auto& arg : args) {
    hash.hash_delimiter("argument");
    hash.hash(arg);
  }

  auto env_var_names = {
    "COMPILER_PATH",
    "DEVELOPER_DIR",
    "GCC_EXEC_PREFIX",
    "I_MPI_CC",
    "I_MPI_CXX",
    "NVCC_CCBIN",
    "PATH",
    "QCC_CONF_PATH",
    "QNX_HOST",
    "QNX_TARGET",
    "SDKROOT",
  };
  for (const char* name : env_var_names) {
    hash.hash_delimiter(name);
    if (const char* value = getenv(name)) {
      hash.hash(value);
    }
  }

  hash.hash_delimiter("compiler_check");
  hash.hash(check);

  if (check == "mtime" || check == "none") {
    hash.hash(entry.size());
    hash.hash(util::nsec_tot(entry.mtime()));
    hash.hash(util::nsec_tot(entry.ctime()));
  } else if (check == "content") {
    const auto digest = content_digest(ctx, entry);
    if (!digest) {
      return std::nullopt;
    }
    hash.hash(*digest);
  } else if (check.starts_with("string:")) {
    // The full compiler_check value was added above.
  } else {
    auto outputs = get_compiler_check_output(check, ctx.orig_args[0]);
    if (!outputs) {
      LOG("Error executing compiler check command '{}': {}",
          check,
          outputs.error());
      return std::nullopt;
    }
    ctx.compiler_check_output = std::move(*outputs);
    for (const auto& output : ctx.compiler_check_output) {
      hash.hash_delimiter("command_output");
      hash.hash(output);
    }
  }
  return util::format_base16(hash.digest());
}

static std::optional<std::string>
run_probe(Context& ctx, util::Args args)
{
  auto file = util::TemporaryFile::create(
    ctx.config.temporary_dir() / "compiler-probe", ".c");
  if (!file) {
    LOG("Could not create compiler identification input: {}", file.error());
    return std::nullopt;
  }
  ctx.register_pending_tmp_file(file->path);
  if (const auto written =
        util::write_fd(*file->fd, k_probe_source.data(), k_probe_source.size());
      !written) {
    LOG("Could not write compiler identification input: {}", written.error());
    return std::nullopt;
  }
  file->fd.close();

  LOG("Probing compiler with the preprocessor");
  util::UmaskScope umask_scope(ctx.original_umask);
  args.push_back(file->path.string());

  const auto output = util::exec_to_string(args);
  if (!output) {
    LOG("Compiler identification probe failed: {}", output.error());
    return std::nullopt;
  }

  std::optional<std::string> record;
  for (const auto line : util::split_into_views(*output, "\r\n")) {
    if (line.starts_with(k_probe_marker)) {
      if (record) {
        return std::nullopt;
      }
      record = line.substr(k_probe_marker.size());
    }
  }
  return record;
}

tl::expected<CompilerIdentification, core::Statistic>
identify(Context& ctx, CompilerType guess)
{
  auto path = ctx.actual_cwd / fs::path(ctx.orig_args[0]);
#ifdef _WIN32
  path = util::add_exe_suffix(path);
#endif

  TRY_ASSIGN(auto args, make_probe_arguments(ctx, path, guess));
  add_command_prefix(ctx, args, ctx.config.prefix_command_cpp());

  const util::DirEntry before(compiler_check_path(path));
  if (!before.is_regular_file()) {
    return tl::unexpected(core::Statistic::could_not_find_compiler);
  }

  const auto key = compute_probe_key(ctx, guess, path, before, args);
  if (!key) {
    return tl::unexpected(core::Statistic::compiler_check_failed);
  }

  MetadataCacheFile cache(ctx, "probe", *key);
  const auto read_probe = [&]()
    -> std::optional<tl::expected<CompilerIdentification, core::Statistic>> {
    const auto record = cache.read();
    if (!record) {
      return std::nullopt;
    }
    const auto age = util::now() - record->mtime;
    if (record->value == "-") {
      if (age < k_failed_probe_max_age) {
        LOG("Reusing recent compiler identification failure");
        return tl::unexpected(core::Statistic::compiler_identification_failed);
      }
    } else if (age < k_successful_probe_max_age) {
      if (auto r = parse_probe(record->value, guess)) {
        LOG("Reusing cached compiler identification");
        return *r;
      }
    }
    return std::nullopt;
  };

  if (auto r = read_probe()) {
    return *r;
  }

  const bool locked = cache.lock();
  if (auto r = read_probe()) {
    return *r;
  }

  const auto record = run_probe(ctx, std::move(args));
  const auto result = record ? parse_probe(*record, guess) : std::nullopt;
  const util::DirEntry after(compiler_check_path(path));
  if (!after.is_regular_file() || !before.same_inode_as(after)
      || before.size() != after.size() || before.mtime() != after.mtime()
      || before.ctime() != after.ctime()) {
    return tl::unexpected(core::Statistic::compiler_identification_failed);
  }

  if (locked) {
    cache.write(result ? std::string_view(*record) : "-");
  }
  if (!result) {
    LOG("Could not identify compiler from probe output");
    return tl::unexpected(core::Statistic::compiler_identification_failed);
  }
  return *result;
}

} // namespace compiler
