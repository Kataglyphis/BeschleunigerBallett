#pragma once

#include "temp_files.hpp"

namespace Kataglyphis::TestSupport {

/// An empty folder of its own under the temp directory, removed with everything in it; path() is empty without one.
using ScopedTempDir = antfrastructure::temp_files::TempFolder;

}// namespace Kataglyphis::TestSupport
