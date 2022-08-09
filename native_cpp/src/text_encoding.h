#pragma once

#include <string>

namespace session_atlas {

std::string wide_to_utf8(const std::wstring& value);
std::string utc_now_iso();

}  // namespace session_atlas
