#pragma once
#include <string>

namespace afm {
// Explicit developer/test opt-in. Does not enable crash reporting or uploads.
bool enableCrashDiagnostics(const std::wstring& directory);
}
