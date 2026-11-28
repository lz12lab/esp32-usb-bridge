#pragma once
#include <atomic>
namespace test_logging {
inline std::atomic<unsigned> info_calls{0}, warning_calls{0}, error_calls{0}, debug_calls{0};
}
namespace spdlog {
template<class... T> void info(T&&...) { ++test_logging::info_calls; }
template<class... T> void warn(T&&...) { ++test_logging::warning_calls; }
template<class... T> void error(T&&...) { ++test_logging::error_calls; }
template<class... T> void debug(T&&...) { ++test_logging::debug_calls; }
template<class... T> void trace(T&&...) {}
template<class... T> void critical(T&&...) {}
}
#define SPDLOG_INFO(...) ::spdlog::info(__VA_ARGS__)
#define SPDLOG_WARN(...) ::spdlog::warn(__VA_ARGS__)
#define SPDLOG_ERROR(...) ::spdlog::error(__VA_ARGS__)
// Match the firmware component's SPDLOG_ACTIVE_LEVEL=SPDLOG_LEVEL_INFO:
// DEBUG/TRACE macros must not evaluate arguments or reach a synchronous sink.
#define SPDLOG_DEBUG(...) ((void)0)
#define SPDLOG_TRACE(...) ((void)0)
#define SPDLOG_CRITICAL(...) ::spdlog::critical(__VA_ARGS__)
