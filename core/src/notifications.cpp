#include "brain/notifications.h"

#include "brain/provider.h"
#include "brain/store.h"
#include "internal_p.h"

#include <QMap>

namespace brain {

namespace {

constexpr int kPreviewLength = 80;

// The most protected level among the proposal and the memory it changes.
Sensitivity sensitivity(const Proposal &p, Store &store)
{
    auto level = p.fields.sensitivity.value_or(store.defaultSensitivity(p.effectiveArea));
    if (p.targetId) {
        auto target = store.get(*p.targetId);
        if (!target)
            return Sensitivity::Sealed;
        level = std::max(level, target->sensitivity);
    }
    return level;
}

QString preview(const Proposal &p)
{
    auto text = p.fields.title.value_or(p.fields.body.value_or(QString()).section('\n', 0, 0)).simplified();
    if (text.size() > kPreviewLength)
        text = text.left(kPreviewLength - 1).trimmed() + QChar(0x2026);
    return text;
}

QString agentName(const QString &agent)
{
    if (const auto spec = providerFor(agent))
        return spec->name;
    return agent.isEmpty() ? QStringLiteral("an agent") : agent;
}

struct Group
{
    QString agent, project, preview;
    QStringList ids;
};

} // namespace

bool Notifications::enabled()
{
    const auto value = Store(db).setting(enabledKey(), QStringLiteral("1"));
    return !value || *value != QLatin1String("0");
}

// An unreadable setting falls back to the private default.
bool Notifications::previews()
{
    const auto value = Store(db).setting(previewsKey(), QStringLiteral("0"));
    return value && *value == QLatin1String("1");
}

Outcome Notifications::setEnabled(bool on)
{
    return Store(db).setSetting(enabledKey(), on ? QStringLiteral("1") : QStringLiteral("0"));
}

Outcome Notifications::setPreviews(bool on)
{
    return Store(db).setSetting(previewsKey(), on ? QStringLiteral("1") : QStringLiteral("0"));
}

Result<QList<Announcement>> Notifications::collect()
{
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    Store store(db);
    qint64 latest = 0;
    {
        auto last = db.prepare("SELECT coalesce(max(rowid), 0) FROM proposals");
        if (!last.next())
            return last.outcome();
        latest = last.int64Value(0);
    }
    auto saved = store.setting(cursorKey());
    if (!saved)
        return saved.outcome();
    // Missing only when no suggestion existed before this feature.
    const qint64 cursor = saved->toLongLong();
    QList<Announcement> out;
    if (cursor < latest && enabled()) {
        const bool withText = previews();
        QStringList ids;
        {
            auto rows = db.prepare("SELECT id FROM proposals WHERE rowid > ? AND rowid <= ? AND origin = 'agent' "
                                   "AND status = 'pending' ORDER BY rowid");
            rows.bind(1, cursor).bind(2, latest);
            while (rows.next())
                ids << rows.text(0);
            BRAIN_TRY(rows.outcome());
        }
        QMap<QString, Group> groups;
        QStringList order;
        for (const auto &id : std::as_const(ids)) {
            auto p = store.proposal(id);
            if (!p)
                return p.outcome();
            const auto agent = p->sourceAgent.value_or(QString());
            const auto session = p->sourceSession.value_or(QString());
            const auto key = p->importBatchId.value_or(session.isEmpty() ? p->id : agent + '/' + session);
            if (!groups.contains(key))
                order << key;
            auto &g = groups[key];
            g.agent = agent;
            g.ids << p->id;
            // Area names and text stay out unless the suggestion itself may be shown to anyone.
            if (sensitivity(*p, store) != Sensitivity::Normal)
                continue;
            if (g.project.isEmpty() && p->effectiveArea.startsWith(QLatin1String("project/")))
                g.project = p->effectiveArea.section('/', 1, 1);
            if (withText && g.preview.isEmpty())
                g.preview = preview(*p);
        }
        for (const auto &key : std::as_const(order)) {
            const auto &g = groups[key];
            const auto n = g.ids.size();
            Announcement a;
            a.key = key;
            a.proposalIds = g.ids;
            a.title = n == 1 ? QStringLiteral("New suggestion from %1").arg(agentName(g.agent))
                             : QStringLiteral("%1 new suggestions from %2").arg(n).arg(agentName(g.agent));
            if (!g.preview.isEmpty())
                a.body = QStringLiteral("\u201C%1\u201D").arg(g.preview) +
                         (n > 1 ? QStringLiteral(" and %1 more").arg(n - 1) : QString());
            else
                a.body = (g.project.isEmpty() ? QString() : g.project + QStringLiteral(" \u00B7 ")) +
                         QStringLiteral("Open Activity to review.");
            out << a;
        }
    }
    if (cursor < latest)
        BRAIN_TRY(store.setSetting(cursorKey(), QString::number(latest)));
    BRAIN_TRY(tx.commit());
    return out;
}

} // namespace brain
