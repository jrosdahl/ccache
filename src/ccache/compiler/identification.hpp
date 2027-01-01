// Copyright (C) 2027 Ccache contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <ccache/config.hpp>

#include <filesystem>

namespace compiler {

CompilerType guess_compiler(const std::filesystem::path& path);

} // namespace compiler
