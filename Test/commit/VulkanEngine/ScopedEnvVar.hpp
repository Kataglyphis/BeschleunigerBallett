#pragma once

#include "shared/util/environment.hpp"

namespace Kataglyphis::TestSupport {

// An empty value removes the variable: the engine treats empty and unset alike.
using ScopedEnvVar = antfrastructure::environment::ScopedVariable;

}// namespace Kataglyphis::TestSupport
