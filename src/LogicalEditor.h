#pragma once
#include "Session.h"

namespace afm {
bool isLogicalReadOnly(Session& session, const var& params);
var executeLogicalEditor(Session& session, const String& method, const var& params);
}
