#pragma once

#include "../../Core/ScheduledProfiles/LocalScheduledProfiles.h"

#include <QString>

class QWidget;
class ScheduledProfileCoordinator;

namespace ScheduledProfileDialog {

// Opens the modal editor dialog (Create / Edit / Duplicate).
// Returns true and sets outScheduleId when persisted successfully.
bool showCreate(QWidget* parent, LocalScheduledProfiles* local,
                ScheduledProfileCoordinator* coordinator,
                const QString& preselectedProfileId = {},
                QString* outScheduleId = nullptr);

bool showEdit(QWidget* parent, LocalScheduledProfiles* local,
              ScheduledProfileCoordinator* coordinator,
              const LocalScheduledProfiles::Entry& entry);

bool showDuplicate(QWidget* parent, LocalScheduledProfiles* local,
                   ScheduledProfileCoordinator* coordinator,
                   const LocalScheduledProfiles::Entry& entry,
                   QString* outScheduleId = nullptr);

} // namespace ScheduledProfileDialog
