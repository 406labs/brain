#pragma once

#include <QString>

namespace brain {

// The Brain version, from the CMake project version.
QString version();

// The version of the vendored SQLite, for `brain doctor`.
QString sqliteVersion();

} // namespace brain
