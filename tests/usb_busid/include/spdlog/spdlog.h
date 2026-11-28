#pragma once

// Logging does not affect busid construction; avoid a host spdlog dependency.
#define SPDLOG_ERROR(...) ((void)0)
