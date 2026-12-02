#pragma once

#include "app/RuntimeConfig.h"

#include <string_view>

namespace app {

// Runs an already validated runtime configuration until replay completion or
// live shutdown. The caller owns CLI parsing and signal policy.
int run_runtime(const RuntimeConfig& config);

// Compatibility entry point for: lob-engine <config.conf> [live|replay].
int run_compatibility_application(int argc, char** argv);

// Role-specific entry point for: <program_name> <config.conf>.
int run_role_application(int argc,
                         char** argv,
                         RuntimeConfig::Mode required_mode,
                         std::string_view program_name);

} // namespace app
