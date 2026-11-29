#pragma once

#include <string>
#include <string_view>

namespace v8::base {

#ifndef V8TOOLKIT_VERSION_STRING
#define V8TOOLKIT_VERSION_STRING "0.1.0-dev"
#endif

inline constexpr std::string_view kProductName = "v8toolkit";
inline constexpr std::string_view kVersion = V8TOOLKIT_VERSION_STRING;

/// e.g. "MSVC 19.43" or "Clang 18.1.8".
std::string compilerInfo();

/// e.g. "Windows x64".
std::string platformInfo();

} // namespace v8::base
