// Copyright (C) 2027 Ccache contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <ccache/compiler/metadatacache.hpp>
#include <ccache/context.hpp>
#include <ccache/core/atomicfile.hpp>
#include <ccache/core/exceptions.hpp>
#include <ccache/util/assertions.hpp>
#include <ccache/util/direntry.hpp>
#include <ccache/util/fd.hpp>
#include <ccache/util/file.hpp>
#include <ccache/util/format.hpp>
#include <ccache/util/logging.hpp>
#include <ccache/util/path.hpp>
#include <ccache/util/process.hpp>
#include <ccache/util/string.hpp>

#include <fcntl.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <utility>

using namespace std::chrono_literals;

namespace compiler {

constexpr uint8_t k_digest_format_version = 1;

MetadataCacheFile::MetadataCacheFile(const Context& ctx,
                                     std::string_view kind,
                                     std::string_view key)
  : m_path(ctx.config.temporary_dir() / FMT("compiler-{}-{}", kind, key))
{
}

std::optional<MetadataRecord>
MetadataCacheFile::read() const
{
  const util::DirEntry entry(m_path);
  if (!entry.is_regular_file()) {
    return std::nullopt;
  }
  auto data = util::read_file<std::string>(m_path);
  if (!data || !data->ends_with('\n')) {
    return std::nullopt;
  }
  data->pop_back();
  return MetadataRecord{std::move(*data), entry.mtime()};
}

bool
MetadataCacheFile::lock()
{
  // Lock a separate inode so publishing a new record never changes the lock.
  const auto lock_path =
    m_path.parent_path() / FMT("{}.lock", m_path.filename());
  m_lock_file.open(lock_path, "ab");
  if (!m_lock_file) {
    return false;
  }
  const int fd = fileno(*m_lock_file);
  util::set_cloexec_flag(fd);
  m_lock = util::FileLock(fd);

  const auto deadline = std::chrono::steady_clock::now() + 1s;
  do {
    if (m_lock.try_acquire()) {
      return true;
    }
    std::this_thread::sleep_for(10ms);
  } while (std::chrono::steady_clock::now() < deadline);
  LOG("Timed out waiting for compiler cache lock {}", lock_path);
  return false;
}

void
MetadataCacheFile::write(std::string_view value) const
{
  DEBUG_ASSERT(m_lock.acquired());
  const auto data = FMT("{}\n", value);
  try {
    core::AtomicFile file(m_path, core::AtomicFile::Mode::binary);
    file.write(data);
    file.commit();
  } catch (const core::Error& error) {
    LOG("Could not write compiler cache record: {}", error.what());
  }
}

std::optional<std::string>
content_digest(const Context& ctx, const util::DirEntry& entry)
{
  if (!entry.is_regular_file()) {
    return std::nullopt;
  }
  const auto ctime = entry.ctime();
  const auto matches_entry = [&](const util::DirEntry& current) {
    return current.is_regular_file() && entry.same_inode_as(current)
           && entry.size() == current.size() && entry.mtime() == current.mtime()
           && ctime == current.ctime();
  };
  const auto calculate = [&]() -> std::optional<std::string> {
    LOG("Hashing compiler content: {}", entry.path());
    util::Fd fd(open(util::pstr(entry.path()).c_str(), O_RDONLY | O_BINARY));
    if (!fd) {
      LOG("Could not open {}: {}", entry.path(), strerror(errno));
      return std::nullopt;
    }

    util::DirEntry opened(entry.path(), *fd);
    if (!matches_entry(opened)) {
      LOG("Compiler changed before hashing: {}", entry.path());
      return std::nullopt;
    }

    Hash hash;
    if (const auto result = hash.hash_fd(*fd); !result) {
      LOG("Could not hash {}: {}", entry.path(), result.error());
      return std::nullopt;
    }
    opened.refresh();
    if (!matches_entry(opened)
        || !matches_entry(util::DirEntry(entry.path()))) {
      LOG("Compiler changed while hashing: {}", entry.path());
      return std::nullopt;
    }
    return util::format_base16(hash.digest());
  };

  // As with the inode cache, avoid reusing digests for files that may still
  // be modified within the filesystem's timestamp resolution.
  const auto min_age = getenv("CCACHE_DISABLE_CACHE_MIN_AGE") ? 0s : 2s;
  const auto now = util::now();
  if (ctime == util::TimePoint{} || now - entry.mtime() < min_age
      || now - ctime < min_age) {
    return calculate();
  }

  Hash key;
  key.hash(k_digest_format_version);
  key.hash(util::get_hostname());
  key.hash(entry.device());
  key.hash(entry.inode());
  key.hash(entry.size());
  key.hash(util::nsec_tot(entry.mtime()));
  key.hash(util::nsec_tot(ctime));

  MetadataCacheFile cache(ctx, "digest", util::format_base16(key.digest()));
  const auto read_digest = [&]() -> std::optional<std::string> {
    auto record = cache.read();
    if (record && record->value.size() == Hash::Digest{}.size() * 2
        && std::ranges::all_of(record->value, util::is_xdigit)
        && matches_entry(util::DirEntry(entry.path()))) {
      return std::move(record->value);
    }
    return std::nullopt;
  };

  if (auto digest = read_digest()) {
    return digest;
  }
  if (!cache.lock()) {
    return calculate();
  }
  if (auto digest = read_digest()) {
    return digest;
  }
  auto digest = calculate();
  if (digest) {
    cache.write(*digest);
  }
  return digest;
}

} // namespace compiler
