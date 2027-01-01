// Copyright (C) 2027 Ccache contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <ccache/util/filelock.hpp>
#include <ccache/util/filestream.hpp>
#include <ccache/util/time.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

class Context;

namespace util {

class DirEntry;

}

namespace compiler {

struct MetadataRecord
{
  std::string value;
  util::TimePoint mtime;
};

// A compiler metadata record and its lock file in the temporary directory.
class MetadataCacheFile
{
public:
  MetadataCacheFile(const Context& ctx,
                    std::string_view kind,
                    std::string_view key);

  std::optional<MetadataRecord> read() const;
  bool lock();
  void write(std::string_view value) const;

private:
  std::filesystem::path m_path;
  util::FileStream m_lock_file;
  util::FileLock m_lock{-1};
};

std::optional<std::string> content_digest(const Context& ctx,
                                          const util::DirEntry& entry);

} // namespace compiler
