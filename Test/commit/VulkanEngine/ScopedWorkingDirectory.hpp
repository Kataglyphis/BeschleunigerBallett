#pragma once

#include <filesystem>
#include <system_error>

namespace Kataglyphis::TestSupport {

/// Switches the working directory and restores it at the end of the scope: it is one per process, and the resolver reads it.
class ScopedWorkingDirectory
{
  public:
    explicit ScopedWorkingDirectory(const std::filesystem::path &folder)
    {
        std::error_code error;
        previous_ = std::filesystem::current_path(error);
        std::filesystem::current_path(folder, error);
    }
    ~ScopedWorkingDirectory()
    {
        std::error_code error;
        std::filesystem::current_path(previous_, error);
    }
    ScopedWorkingDirectory(const ScopedWorkingDirectory &) = delete;
    ScopedWorkingDirectory &operator=(const ScopedWorkingDirectory &) = delete;

  private:
    std::filesystem::path previous_;
};

}// namespace Kataglyphis::TestSupport
