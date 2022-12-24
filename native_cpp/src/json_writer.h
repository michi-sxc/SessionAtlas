#pragma once

#include <string>

namespace session_atlas {

std::string json_escape(const std::string& value);
std::string quote(const std::string& value);
// JSON has no NaN/Infinity, so non-finite values become null
std::string json_number(double value);

}  // namespace session_atlas
