#pragma once

#include "brain/database.h"
#include "brain/result.h"

#include <QList>
#include <QStringList>

namespace brain {

// One desktop notification: every new suggestion from one learning batch, or from one agent
// session when there is no batch.
struct Announcement
{
    QString key;             // batch id, "agent/session", or the proposal id
    QStringList proposalIds; // oldest first; the first one opens the Activity group
    QString title;
    QString body; // carries memory text only when previews are on
};

// Desktop notifications for suggestions that reach the inbox. On by default; previews off by
// default so memory text stays out of the notification. Only agent suggestions are announced:
// imports and the owner's own changes happen in front of the owner.
class Notifications
{
public:
    explicit Notifications(Database &db) : db(db) {}

    static QString enabledKey() { return QStringLiteral("notify/enabled"); }
    static QString previewsKey() { return QStringLiteral("notify/previews"); }
    // The highest proposals rowid already considered; missing means 0. Migration 6 seeds it
    // when suggestions already exist, so an existing backlog is never announced.
    static QString cursorKey() { return QStringLiteral("notify/cursor"); }

    bool enabled();
    bool previews();
    Outcome setEnabled(bool on);
    Outcome setPreviews(bool on);

    // Takes every suggestion that arrived since the last call and groups it. Each suggestion is
    // returned at most once across processes. With notifications off the suggestions are still
    // taken, so turning them on later doesn't announce a backlog.
    Result<QList<Announcement>> collect();

private:
    Database &db;
};

} // namespace brain
