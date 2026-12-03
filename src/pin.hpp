#pragma once
#include <chrono>
#include <string>
#include <nlohmann/json.hpp>
struct Pin { std::string value; std::chrono::sys_days next; };
Pin resolve_pin(const nlohmann::json& fields, std::chrono::sys_days today, const std::string& directField = "");
bool valid_pin(const std::string& value);
