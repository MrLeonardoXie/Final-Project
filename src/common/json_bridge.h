#pragma once

#include <string>

#include "common/json_value.h"

namespace project {

JsonValue readJsonFile(const std::string& path);
void writeJsonFile(const std::string& path, const JsonValue& value);

}  // namespace project
