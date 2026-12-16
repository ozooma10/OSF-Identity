#pragma once

// REX::DEBUG eagerly formats via std::vformat before spdlog filters the log
// level. Since release builds hardcode ELogLevel::Info, compile out debug logs
// under NDEBUG so hot paths skip argument evaluation and string formatting.
#ifdef NDEBUG
#    define IDENTITY_DEBUG(...) ((void)0)
#else
#    define IDENTITY_DEBUG(...) REX::DEBUG(__VA_ARGS__)
#endif
