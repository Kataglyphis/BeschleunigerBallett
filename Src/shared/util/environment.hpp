// SPDX-License-Identifier: MIT
#ifndef ANT_INFRASTRUCTURE_ENVIRONMENT_HPP
#define ANT_INFRASTRUCTURE_ENVIRONMENT_HPP

#include <cstddef>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>

// This process's environment variables, one behaviour on every platform; a path comes from install_paths.hpp instead.
namespace antfrastructure::environment {

/// The variable's value, nothing when it is unset; on Windows as text of the ANSI code page.
[[nodiscard]] inline auto variable(const std::string &name) -> std::optional<std::string>
{
#if defined(_WIN32)
    // clang-cl -Werror rejects the deprecated getenv.
    std::size_t size = 0;
    if (::getenv_s(&size, nullptr, 0, name.c_str()) != 0 || size == 0) { return std::nullopt; }
    std::string value(size, '\0');
    if (::getenv_s(&size, value.data(), value.size(), name.c_str()) != 0 || size == 0) { return std::nullopt; }
    value.resize(size - 1);
    return value;
#else
    const char *value = std::getenv(name.c_str());
    if (value == nullptr) { return std::nullopt; }
    return std::string(value);
#endif
}

/// Whether the variable holds anything; an empty one counts as unset.
[[nodiscard]] inline auto flag(const std::string &name) -> bool
{ return !variable(name).value_or(std::string()).empty(); }

/// Sets the variable for this process and what it starts; an empty value removes it, as Windows always does.
inline auto set_variable(const std::string &name, const std::string &value) -> bool
{
#if defined(_WIN32)
    return ::_putenv_s(name.c_str(), value.c_str()) == 0;
#else
    return value.empty() ? ::unsetenv(name.c_str()) == 0 : ::setenv(name.c_str(), value.c_str(), 1) == 0;
#endif
}

/// One variable with another value for a scope; what was there before comes back at its end.
class ScopedVariable
{
  public:
    ScopedVariable(std::string name, const std::string &value) : name_(std::move(name)), previous_(variable(name_))
    { set_variable(name_, value); }
    ScopedVariable(const ScopedVariable &) = delete;
    auto operator=(const ScopedVariable &) -> ScopedVariable & = delete;
    ScopedVariable(ScopedVariable &&) = delete;
    auto operator=(ScopedVariable &&) -> ScopedVariable & = delete;
    ~ScopedVariable() { set_variable(name_, previous_.value_or(std::string())); }

  private:
    std::string name_;
    std::optional<std::string> previous_;
};

}// namespace antfrastructure::environment

#endif
