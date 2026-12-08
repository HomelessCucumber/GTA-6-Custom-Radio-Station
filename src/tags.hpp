#pragma once

#include <string>

namespace fm {

// Title and artist (UTF-8) from the file's tags, else from its name ("Artist - Title").
void read_tags(const std::wstring& path, std::string& title, std::string& artist);

} // namespace fm
