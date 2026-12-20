#pragma once

#include <brain/store.h>

namespace brain {
// Local policy for new imports and learned suggestions. Existing privacy
// choices and area restrictions can only raise this floor.
Sensitivity classifyPrivacy(const MemoryFields &fields, bool imported);
Result<QJsonObject> classifyImports(Database &db, bool dryRun, bool undo = false);
inline QString areaPrivacyReason() { return QStringLiteral("made private by area policy"); }
Result<bool> onlyPrivacyChanges(Store &store, const Memory &memory, const Proposal &proposal);
} // namespace brain
