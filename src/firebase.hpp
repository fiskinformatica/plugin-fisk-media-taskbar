#pragma once
#include "pin.hpp"
#include <windows.h>
#include <string>
#include <future>
struct Config { std::wstring project,key; std::string directField; bool overlay=true; };
struct Result { std::string pin; std::wstring status; std::chrono::sys_seconds expires{}; };
struct TimeSync { std::chrono::sys_seconds time; std::chrono::steady_clock::time_point anchor; };
Config load_config();
TimeSync sync_external_time();
Result fetch_pin(const Config& cfg, const std::shared_future<TimeSync>& time);
void log_diagnostic(const std::wstring& message);
