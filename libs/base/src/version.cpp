#include "v8/base/version.h"

#include <sstream>

namespace v8::base {
namespace {

std::string architecture() {
#if defined(_M_X64) || defined(__x86_64__)
    return "x64";
#elif defined(_M_ARM64) || defined(__aarch64__)
    return "arm64";
#elif defined(_M_IX86) || defined(__i386__)
    return "x86";
#else
    return "unknown-arch";
#endif
}

} // namespace

std::string compilerInfo() {
    std::ostringstream out;
#if defined(_MSC_VER)
    out << "MSVC " << (_MSC_VER / 100) << "." << (_MSC_VER % 100);
#elif defined(__clang__)
    out << "Clang " << __clang_major__ << "." << __clang_minor__ << "." << __clang_patchlevel__;
#elif defined(__GNUC__)
    out << "GCC " << __GNUC__ << "." << __GNUC_MINOR__ << "." << __GNUC_PATCHLEVEL__;
#else
    out << "unknown-compiler";
#endif
    return out.str();
}

std::string platformInfo() {
    std::ostringstream out;
#if defined(_WIN32)
    out << "Windows";
#elif defined(__linux__)
    out << "Linux";
#elif defined(__APPLE__)
    out << "macOS";
#else
    out << "unknown-os";
#endif
    out << " " << architecture();
    return out.str();
}

} // namespace v8::base
