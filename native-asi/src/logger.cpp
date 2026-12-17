#include "logger.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <share.h>

namespace leonida {
namespace {

std::mutex g_log_mu;
FILE* g_log_fp = nullptr;

}  // namespace

void init_logger(const std::string& log_path) {
    std::lock_guard<std::mutex> lock(g_log_mu);
    if (g_log_fp) {
        std::fclose(g_log_fp);
        g_log_fp = nullptr;
    }
    if (log_path.empty()) return;
    g_log_fp = _fsopen(log_path.c_str(), "w", _SH_DENYNO);
    if (g_log_fp) {
        std::setvbuf(g_log_fp, nullptr, _IOLBF, 4096);
        std::fprintf(g_log_fp, "=== Leonida Alive v1.3.0 Native Log ===\n");
        std::fflush(g_log_fp);
    }
}

void shutdown_logger() {
    std::lock_guard<std::mutex> lock(g_log_mu);
    if (g_log_fp) {
        std::fprintf(g_log_fp, "=== Leonida Alive Shutdown ===\n");
        std::fflush(g_log_fp);
        std::fclose(g_log_fp);
        g_log_fp = nullptr;
    }
}

void log_line(const char* level, const char* fmt, ...) {
    std::lock_guard<std::mutex> lock(g_log_mu);
    if (!g_log_fp || !fmt) return;

    const auto now = std::chrono::system_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_now{};
    localtime_s(&tm_now, &tt);

    std::fprintf(g_log_fp, "[%02d:%02d:%02d.%03lld] [%s] ",
                 tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec,
                 static_cast<long long>(ms),
                 level ? level : "INFO");

    va_list args;
    va_start(args, fmt);
    std::vfprintf(g_log_fp, fmt, args);
    va_end(args);

    std::fputc('\n', g_log_fp);
    std::fflush(g_log_fp);
}

}  // namespace leonida
