#pragma once

#include <string_view>

namespace session_atlas::catalog {

std::string_view schema_sql();
std::string_view sqlite_probe_sql();

}  // namespace session_atlas::catalog
