#pragma once
#include <string>

namespace leonida {

void init_logger(const std::string& log_path);
void shutdown_logger();
void log_line(const char* level, const char* fmt, ...);

}  // namespace leonida
