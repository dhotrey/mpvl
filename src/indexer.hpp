#pragma once
#include "core.hpp"

namespace mpvl {
Media parse_media(const fs::path& path, const Root& root);
ScanResult scan(Database& db, const Root& root, const Config& config);
} // namespace mpvl
