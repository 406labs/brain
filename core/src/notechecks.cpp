#include <brain/notechecks.h>
#include "internal_p.h"
#include "searchterms_p.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QSet>
#include <algorithm>
#include <brain/area.h>
#include <brain/documents.h>
#include <brain/embedder.h>
#include <brain/secretfilter.h>
#include <brain/store.h>

namespace brain
{
namespace
{
const QString kEnabledKey = QStringLiteral("checks/enabled");
// Conflicts seen in practice sat within a note's four nearest neighbours, from either side.
constexpr int kNeighbours = 4;
constexpr int kPassage = 8;
constexpr int kAdvice = 300;
constexpr qint64 kKeptFor = 30 * 86400;

// The exact text: contentHash ignores case, which matters in a path or a command. Moving a note to
// another area changes where it applies, so the area is part of what was judged too.
QString version(const Memory &m)
{
    return QString::fromLatin1(QCryptographicHash::hash((m.title + '\n' + m.body).toUtf8(), QCryptographicHash::Sha256).toHex()) +
           '/' + m.area;
}

bool quotes(const Memory &m, const QString &passage)
{
    const auto part = passage.simplified();
    return part.size() >= kPassage && (m.title + ' ' + m.body).simplified().contains(part);
}

QString plain(const QString &text, int limit)
{
    const auto line = text.simplified().left(limit);
    return SecretFilter::check(line) ? line : QString();
}

// The note as it is now, or nothing if it changed, was withdrawn or gained a file.
Result<std::optional<Memory>> current(Database &db, const QString &id, const QString &judged)
{
    const std::optional<Memory> none;
    const auto m = Store(db).getForAgent(id, false);
    if (!m)
        return m.outcome().isNotFound() ? Result<std::optional<Memory>>(none) : Result<std::optional<Memory>>(m.outcome());
    if (version(*m) != judged || !SecretFilter::check(m->title) || !SecretFilter::check(m->body))
        return none;
    // Adding a file leaves the revision alone.
    const auto files = Documents(db).hasFiles(id);
    if (!files)
        return files.outcome();
    return *files ? none : std::optional<Memory>(*m);
}

// A day after the first failure, then two, four and so on up to a month.
qint64 pause(int attempts)
{
    return attempts ? qMin(qint64(30), qint64(1) << qMin(attempts - 1, 5)) * 86400 : 0;
}

Outcome forget(Database &db, const QString &note, const QString &other)
{
    auto q = db.prepare("DELETE FROM note_checks WHERE note_id=?1 AND coalesce(other_id,'')=?2");
    q.bind(1, note).bind(2, other).run();
    return q.outcome();
}

Outcome insert(Database &db, const Memory &note, const Memory *other, const QString &verdict, const QString &stale,
               const QString &reason, const QString &quote, const QString &otherQuote, const QString &agent,
               const QString &state, qint64 now)
{
    BRAIN_TRY(forget(db, note.id, other ? other->id : QStringLiteral("")));
    auto q = db.prepare("INSERT INTO note_checks(note_id,note_hash,other_id,other_hash,verdict,stale_id,reason,quote,"
                        "other_quote,agent,state,checked_at) VALUES(?1,?2,nullif(?3,''),?4,?5,?6,?7,?8,?9,?10,?11,?12)");
    q.bind(1, note.id).bind(2, version(note)).bind(3, other ? other->id : QStringLiteral(""))
        .bind(4, other ? version(*other) : QStringLiteral("")).bind(5, verdict).bind(6, stale).bind(7, reason)
        .bind(8, quote).bind(9, otherQuote).bind(10, agent)
        .bind(11, state).bind(12, now).run();
    return q.outcome();
}

Outcome miss(Database &db, const NotePair &pair, const QString &agent, qint64 now)
{
    // A flagged pair keeps its first answer. A row about older text starts over.
    auto q = db.prepare("INSERT INTO note_checks(note_id,note_hash,other_id,other_hash,verdict,agent,state,attempts,checked_at) "
                        "VALUES(?1,?2,?3,?4,'fine',?5,'unread',1,?6) ON CONFLICT(note_id,coalesce(other_id,'')) DO UPDATE SET "
                        "attempts=CASE WHEN note_hash=?2 AND other_hash=?4 THEN attempts+1 ELSE 1 END,"
                        "state=CASE WHEN note_hash=?2 AND other_hash=?4 THEN state ELSE 'unread' END,"
                        "note_hash=?2,other_hash=?4,checked_at=?6");
    q.bind(1, pair.a.id).bind(2, version(pair.a)).bind(3, pair.b.id).bind(4, version(pair.b)).bind(5, agent).bind(6, now).run();
    return q.outcome();
}
} // namespace

bool NoteChecks::enabled(Database &db)
{
    const auto value = Store(db).setting(kEnabledKey, QStringLiteral("on"));
    return value && *value != QStringLiteral("off");
}

Outcome NoteChecks::setEnabled(bool on)
{
    return Store(m_db).setSetting(kEnabledKey, on ? "on" : "off");
}

bool NoteChecks::unchanged(Database &db, const Memory &seen)
{
    const auto m = current(db, seen.id, version(seen));
    return m && *m;
}

Result<QList<NotePair>> NoteChecks::waiting(int limit, int *total, qint64 when)
{
    Store store(m_db);
    MemoryFilter filter;
    filter.status = MemoryStatus::Active;
    filter.withoutDocuments = true;
    auto saved = store.list(filter);
    if (!saved)
        return saved.outcome();
    const auto now = formatTime(QDateTime::currentDateTimeUtc());
    const auto clock = when ? when : QDateTime::currentSecsSinceEpoch();
    struct Entry {
        Memory m;
        std::vector<float> vector;
        QSet<QString> terms;
    };
    std::vector<Entry> notes;
    QHash<QString, int> at;
    for (const auto &m : *saved) {
        if (m.sensitivity != Sensitivity::Normal || m.validFrom.value_or("") > now ||
            m.validUntil.value_or("Z") < now || !SecretFilter::check(m.title) || !SecretFilter::check(m.body))
            continue;
        at.insert(m.id, int(notes.size()));
        const auto terms = detail::significantTerms(m.title + ' ' + m.body);
        notes.push_back({m, {}, {terms.cbegin(), terms.cend()}});
    }
    auto vectors = m_db.prepare("SELECT e.memory_id,e.vector FROM embeddings e JOIN memories m ON m.id=e.memory_id "
                                "WHERE m.status='active' AND m.sensitivity='normal' AND m.content_hash=e.content_hash "
                                "AND e.model_id=(SELECT value||'-q8-v1' FROM settings WHERE key='model')");
    while (vectors.next()) {
        const int i = at.value(vectors.text(0), -1);
        if (auto v = embedding::decode(vectors.blob(1)); v && i >= 0)
            notes[size_t(i)].vector = std::move(*v);
    }
    BRAIN_TRY(vectors.outcome());
    auto model = store.setting("model");
    if (!model)
        return model.outcome();
    // The models spread scores differently. Below these, neighbours are about different things.
    const double near = *model == "granite" ? .82 : .6;

    QSet<QString> done, flagged;
    QHash<QString, std::pair<int, qint64>> failed; // attempts, and when the last one was
    auto checked = m_db.prepare("SELECT note_id,note_hash,other_id,other_hash,state,attempts,checked_at FROM note_checks WHERE other_id IS NOT NULL");
    while (checked.next()) {
        const int a = at.value(checked.text(0), -1), b = at.value(checked.text(2), -1);
        if (a >= 0 && b >= 0 && version(notes[size_t(a)].m) == checked.text(1) &&
            version(notes[size_t(b)].m) == checked.text(3)) {
            const auto key = checked.text(0) + checked.text(2), state = checked.text(4);
            if (state != "unread")
                (state == "suspected" ? flagged : done).insert(key);
            if (checked.intValue(5))
                failed.insert(key, {checked.intValue(5), checked.int64Value(6)});
        }
    }
    BRAIN_TRY(checked.outcome());

    struct Candidate {
        double score;
        int a, b;
    };
    std::vector<std::vector<Candidate>> nearest(notes.size());
    for (size_t i = 0; i < notes.size(); ++i)
        for (size_t j = i + 1; j < notes.size(); ++j) {
            const auto &x = notes[i], &y = notes[j];
            // Notes that never reach the same agent cannot mislead it.
            if (!area::recalledTogether(x.m.area, y.m.area))
                continue;
            double score = 0;
            if (const auto cosine = embedding::cosine(x.vector, y.vector)) {
                if (*cosine < near)
                    continue;
                score = *cosine;
            } else {
                const auto small = std::min(x.terms.size(), y.terms.size());
                const auto &few = x.terms.size() == small ? x.terms : y.terms, &many = x.terms.size() == small ? y.terms : x.terms;
                const auto common = std::count_if(few.cbegin(), few.cend(), [&](const QString &t) { return many.contains(t); });
                if (common < 2 || common < small * .4)
                    continue;
                score = double(common) / small;
            }
            nearest[i].push_back({score, int(i), int(j)});
            nearest[j].push_back({score, int(i), int(j)});
        }
    std::vector<Candidate> picked;
    QSet<qint64> seen;
    for (auto &list : nearest) {
        std::sort(list.begin(), list.end(), [](const auto &p, const auto &q) { return p.score > q.score; });
        for (size_t k = 0; k < list.size() && k < kNeighbours; ++k) {
            const auto pair = qint64(list[k].a) << 32 | list[k].b;
            if (!seen.contains(pair)) {
                seen.insert(pair);
                picked.push_back(list[k]);
            }
        }
    }
    QList<NotePair> pairs;
    for (const auto &c : picked) {
        const auto &x = notes[size_t(c.a)].m, &y = notes[size_t(c.b)].m;
        // One order per pair, so its row is found again whichever note was listed first.
        NotePair pair = x.id < y.id ? NotePair{x, y} : NotePair{y, x};
        if (!done.contains(pair.a.id + pair.b.id))
            pairs.append(std::move(pair));
    }
    if (total)
        *total = int(pairs.size());
    const auto attempts = [&](const NotePair &p) { return failed.value(p.a.id + p.b.id).first; };
    pairs.removeIf([&](const NotePair &p) {
        const auto [count, last] = failed.value(p.a.id + p.b.id);
        return last + pause(count) > clock;
    });
    std::stable_sort(pairs.begin(), pairs.end(), [&](const auto &p, const auto &q) {
        if (attempts(p) != attempts(q))
            return attempts(p) < attempts(q);
        const bool first = flagged.contains(p.a.id + p.b.id), second = flagged.contains(q.a.id + q.b.id);
        return first != second ? first : std::max(p.a.updatedAt, p.b.updatedAt) > std::max(q.a.updatedAt, q.b.updatedAt);
    });
    // One pair may be what breaks a reply. Halving the batch each time leaves it alone in the end.
    if (const int level = pairs.isEmpty() ? 0 : attempts(pairs.first()); level && limit)
        limit = qMax(1, limit >> qMin(level, 16));
    const auto next = std::find_if(pairs.cbegin(), pairs.cend(), [&](const auto &p) { return attempts(p) != attempts(pairs.first()); });
    pairs = pairs.mid(0, qMin(limit, int(next - pairs.cbegin())));
    // Ids are random, so this mixes the flagged pairs in. A run of them at the top would give them away.
    std::sort(pairs.begin(), pairs.end(), [](const auto &p, const auto &q) {
        return p.a.id == q.a.id ? p.b.id < q.b.id : p.a.id < q.a.id;
    });
    return pairs;
}

QJsonArray NoteChecks::input(const QList<NotePair> &pairs)
{
    const auto side = [](const Memory &m) {
        return QJsonObject{{"area", m.area}, {"date", m.updatedAt.left(10)}, {"title", m.title}, {"text", m.body.left(900)}};
    };
    QJsonArray list;
    for (const auto &pair : pairs)
        list.append(QJsonObject{{"pair", list.size() + 1}, {"a", side(pair.a)}, {"b", side(pair.b)}});
    return list;
}

bool NoteChecks::valid(const QJsonObject &reply, int pairs)
{
    static const QStringList verdicts{"conflict", "outdated", "duplicate"}, sides{"a", "b", "none"};
    const auto findings = reply["findings"].toArray();
    // The count shows that the model read to the end. Without it, "no findings" proves nothing.
    if (reply.size() != 2 || !reply["findings"].isArray() || reply["checked"].toInt() != pairs || findings.size() > pairs)
        return false;
    QSet<int> answered;
    return std::all_of(findings.cbegin(), findings.cend(), [&](const QJsonValue &value) {
        const auto o = value.toObject();
        const int pair = o["pair"].toInt();
        // Two answers for one pair may mean another was mixed up with it.
        if (answered.contains(pair))
            return false;
        answered.insert(pair);
        return o.size() == 6 && pair >= 1 && pair <= pairs && verdicts.contains(o["verdict"].toString()) &&
               sides.contains(o["stale"].toString()) && o["quote_a"].isString() && o["quote_b"].isString() &&
               o["reason"].isString();
    });
}

Outcome NoteChecks::record(const QList<NotePair> &pairs, const QJsonObject &reply, const QString &agent, qint64 now)
{
    if (!valid(reply, int(pairs.size())))
        return Outcome::rejected(RejectReason::Validation, "Unexpected note check reply.");
    QHash<int, QJsonObject> found;
    for (const auto &value : reply["findings"].toArray())
        found.insert(value.toObject()["pair"].toInt() - 1, value.toObject());
    Transaction tx(m_db);
    BRAIN_TRY(tx.status());
    for (int i = 0; i < pairs.size(); ++i) {
        const auto &pair = pairs[i];
        // Edited, withdrawn or deleted while the model was reading: the answer is about something else.
        if (!unchanged(m_db, pair.a) || !unchanged(m_db, pair.b))
            continue;
        auto row = m_db.prepare("SELECT state,verdict,stale_id FROM note_checks WHERE note_id=?1 AND other_id=?2 "
                                "AND note_hash=?3 AND other_hash=?4");
        const bool known = row.bind(1, pair.a.id).bind(2, pair.b.id).bind(3, version(pair.a)).bind(4, version(pair.b)).next();
        BRAIN_TRY(row.outcome());
        const auto state = known ? row.text(0) : QString(), first = known ? row.text(1) : QString(),
                   firstStale = known ? row.text(2) : QString();
        row.reset();
        // Already decided, perhaps by the owner.
        if (known && state != "suspected" && state != "unread")
            continue;
        const bool again = state == "suspected";
        const auto doubt = [&] {
            auto q = m_db.prepare("UPDATE note_checks SET state='doubtful',checked_at=?3 WHERE note_id=?1 AND other_id=?2");
            q.bind(1, pair.a.id).bind(2, pair.b.id).bind(3, now).run();
            return q.outcome();
        };
        const auto o = found.value(i);
        if (o.isEmpty()) {
            BRAIN_TRY(again ? doubt() : insert(m_db, pair.a, &pair.b, "fine", {}, {}, {}, {}, agent, "settled", now));
            continue;
        }
        auto verdict = o["verdict"].toString();
        const auto reason = plain(o["reason"].toString(), 200), side = o["stale"].toString();
        auto stale = verdict == "conflict" ? QString() : side == "a" ? pair.a.id : side == "b" ? pair.b.id : QString();
        // The passages must be in the notes. Otherwise the model described something it made up,
        // which is no reason to call the pair fine either.
        if (reason.isEmpty() || (verdict == "outdated" && stale.isEmpty()) ||
            !quotes(pair.a, o["quote_a"].toString()) || !quotes(pair.b, o["quote_b"].toString())) {
            BRAIN_TRY(miss(m_db, pair, agent, now));
            continue;
        }
        if (again && (verdict != first || stale != firstStale)) {
            // Both reads found that the notes cannot both hold, and only one said which is older.
            // What they agree on is the conflict. Any other difference means the model is guessing.
            const QSet<QString> both{verdict, first};
            if (both == QSet<QString>{"conflict", "outdated"})
                verdict = "conflict";
            else if (both != QSet<QString>{"duplicate"}) {
                BRAIN_TRY(doubt());
                continue;
            }
            stale.clear();
        }
        BRAIN_TRY(insert(m_db, pair.a, &pair.b, verdict, stale, reason, o["quote_a"].toString().simplified().left(300),
                         o["quote_b"].toString().simplified().left(300), agent, again ? "open" : "suspected", now));
    }
    return tx.commit();
}

Outcome NoteChecks::missed(const QList<NotePair> &pairs, const QString &agent, qint64 now)
{
    Transaction tx(m_db);
    BRAIN_TRY(tx.status());
    for (const auto &pair : pairs)
        if (unchanged(m_db, pair.a) && unchanged(m_db, pair.b))
            BRAIN_TRY(miss(m_db, pair, agent, now));
    return tx.commit();
}

Outcome NoteChecks::recordChat(const Memory &note, const QString &quote, const QString &reason, const QString &agent,
                               qint64 now)
{
    const auto why = plain(reason, 200), said = plain(quote, 300);
    if (why.isEmpty() || said.size() < kPassage || !unchanged(m_db, note))
        return {};
    auto known = m_db.prepare("SELECT state,checked_at FROM note_checks WHERE note_id=?1 AND other_id IS NULL AND note_hash=?2");
    if (known.bind(1, note.id).bind(2, version(note)).next() &&
        (known.text(0) == "open" || known.int64Value(1) > now - kKeptFor))
        return {};
    BRAIN_TRY(known.outcome());
    known.reset();
    return insert(m_db, note, nullptr, "outdated", note.id, why, said, {}, agent, "open", now);
}

Result<QList<NoteFinding>> NoteChecks::open(bool hints)
{
    QList<NoteFinding> found;
    auto rows = m_db.prepare("SELECT c.id,c.note_id,c.note_hash,coalesce(c.other_id,''),c.other_hash,c.verdict,c.stale_id,"
                             "c.reason,c.quote,c.other_quote,c.agent,c.checked_at,c.state='open',c.advice,c.advice_why,c.advice_agent,"
                             "c.advice_rev,c.advice_other_rev "
                             "FROM note_checks c "
                             "WHERE c.state='open' OR (?1 AND c.state IN ('suspected','doubtful')) "
                             "ORDER BY c.checked_at DESC, c.id DESC");
    rows.bind(1, int(hints));
    while (rows.next()) {
        NoteFinding f;
        auto note = current(m_db, rows.text(1), rows.text(2));
        if (!note)
            return note.outcome();
        if (!*note)
            continue;
        f.note = **note;
        if (const auto id = rows.text(3); !id.isEmpty()) {
            auto other = current(m_db, id, rows.text(4));
            if (!other)
                return other.outcome();
            if (!*other)
                continue;
            f.other = **other;
        }
        f.id = rows.int64Value(0);
        f.verdict = rows.text(5);
        f.staleId = rows.text(6);
        f.reason = rows.text(7);
        f.quote = rows.text(8);
        f.otherQuote = rows.text(9);
        f.agent = rows.text(10);
        f.at = rows.int64Value(11);
        f.confirmed = rows.intValue(12);
        if (f.note.rev == rows.intValue(16) && (f.other ? f.other->rev : 0) == rows.intValue(17)) {
            f.advice = rows.text(13);
            f.adviceWhy = rows.text(14);
            f.adviceAgent = rows.text(15);
        }
        found.append(f);
    }
    BRAIN_TRY(rows.outcome());
    return found;
}

Outcome NoteChecks::settle(qint64 id, const QString &choice, int noteRev, int otherRev)
{
    Transaction tx(m_db);
    BRAIN_TRY(tx.status());
    auto findings = open();
    if (!findings)
        return findings.outcome();
    const auto f = std::find_if(findings->cbegin(), findings->cend(), [&](const auto &x) { return x.id == id; });
    if (f == findings->cend() || f->note.rev != noteRev || (f->other && f->other->rev != otherRev))
        return Outcome::conflict("These notes changed. Refresh Activity before deciding.");
    if (choice == "keep") {
        auto q = m_db.prepare("UPDATE note_checks SET state='settled',checked_at=?2 WHERE id=?1");
        if (!q.bind(1, id).bind(2, QDateTime::currentSecsSinceEpoch()).run())
            return q.outcome();
    } else if (choice == f->note.id || (f->other && choice == f->other->id)) {
        const auto &m = choice == f->note.id ? f->note : *f->other;
        BRAIN_TRY(Store(m_db).archive(m.id, m.rev, Actor::user(), "Resolved in Activity: " + f->reason).outcome());
    } else
        return Outcome::rejected(RejectReason::Validation, "Choose keep or the note to archive.");
    return tx.commit();
}

Outcome NoteChecks::advise(qint64 id, const QString &choice, const QString &why, const QString &agent)
{
    const auto reason = why.simplified();
    if (reason.isEmpty() || reason.size() > kAdvice)
        return Outcome::rejected(RejectReason::Validation,
                                 QStringLiteral("Say why in at most %1 characters.").arg(kAdvice));
    if (const auto check = SecretFilter::check(reason); !check)
        return Outcome::rejected(RejectReason::Secret, "The reason " + check.reason());
    // Printed and shown like the reason, and it can come from the command line.
    if (agent.isEmpty() || agent.size() > 40 || agent != agent.simplified())
        return Outcome::rejected(RejectReason::Validation, "The agent name must have 1 to 40 characters.");
    if (const auto check = SecretFilter::check(agent); !check)
        return Outcome::rejected(RejectReason::Secret, "The agent name " + check.reason());
    Transaction tx(m_db);
    BRAIN_TRY(tx.status());
    auto findings = open();
    if (!findings)
        return findings.outcome();
    const auto f = std::find_if(findings->cbegin(), findings->cend(), [&](const auto &x) { return x.id == id; });
    if (f == findings->cend())
        return Outcome::notFound("No open finding has that number. It may be settled, or its notes changed.");
    if (choice != "keep" && choice != f->note.id && !(f->other && choice == f->other->id))
        return Outcome::rejected(RejectReason::Validation, "Choose one of the finding's own notes.");
    auto q = m_db.prepare("UPDATE note_checks SET advice=?2,advice_why=?3,advice_agent=?4,advice_rev=?5,"
                          "advice_other_rev=?6 WHERE id=?1");
    if (!q.bind(1, id).bind(2, choice).bind(3, reason).bind(4, agent).bind(5, f->note.rev)
             .bind(6, f->other ? f->other->rev : 0).run())
        return q.outcome();
    return tx.commit();
}

Result<QJsonObject> NoteChecks::status(const std::function<bool(const QString &area)> &allows)
{
    int left = 0;
    auto pairs = waiting(0, &left);
    if (!pairs)
        return pairs.outcome();
    auto findings = open();
    if (!findings)
        return findings.outcome();
    QJsonArray list;
    int outside = 0;
    for (const auto &f : *findings) {
        if (allows && !(allows(f.note.area) && (!f.other || allows(f.other->area)))) {
            ++outside;
            continue;
        }
        QJsonObject o{{"check", f.id}, {"verdict", f.verdict}, {"reason", f.reason}, {"id", f.note.id},
                      {"title", f.note.title}, {"area", f.note.area}};
        if (f.other) {
            o["passages"] = QJsonArray{f.quote, f.otherQuote};
            o["other_id"] = f.other->id;
            o["other_title"] = f.other->title;
            o["other_area"] = f.other->area;
        } else
            o["chat"] = f.quote;
        if (!f.staleId.isEmpty())
            o["stale"] = f.staleId;
        if (!f.advice.isEmpty())
            o["recommendation"] = QJsonObject{
                {"keep", f.advice != "keep" ? (!f.other ? "none" : f.advice == f.note.id ? f.other->id : f.note.id)
                         : f.other          ? "both"
                                            : f.note.id},
                {"why", f.adviceWhy}, {"agent", f.adviceAgent}};
        list.append(o);
    }
    QJsonObject result{{"enabled", enabled(m_db)}, {"waiting", left}, {"findings", list}};
    if (allows)
        result["outside"] = outside;
    return result;
}

QHash<QString, QString> NoteChecks::warnings(Database &db, const QStringList &ids,
                                             const std::function<bool(const QString &area)> &allows)
{
    QHash<QString, QString> found;
    // Recall runs this against a deadline. Both columns are indexed, and a note has few pairs. A note
    // that is out of date matters more than one that merely conflicts, so those come first.
    auto q = db.prepare("SELECT note_id,note_hash,coalesce(other_id,''),other_hash,verdict FROM note_checks "
                        "WHERE (note_id=?1 OR other_id=?1) AND state='open' AND (verdict='conflict' OR (verdict='outdated' AND stale_id=?1)) "
                        "ORDER BY verdict='outdated' DESC, id DESC");
    for (const auto &id : ids) {
        q.reset();
        q.bind(1, id);
        while (!found.contains(id) && q.next()) {
            const bool first = q.text(0) == id, outdated = q.text(4) == "outdated";
            const auto other = first ? q.text(2) : q.text(0);
            const auto self = current(db, id, q.text(first ? 1 : 3));
            if (!self || !*self)
                continue;
            std::optional<Memory> against;
            if (!other.isEmpty()) {
                const auto loaded = current(db, other, q.text(first ? 3 : 1));
                if (!loaded || !*loaded)
                    continue;
                against = **loaded;
            }
            if (outdated)
                found.insert(id, QStringLiteral("may be outdated"));
            // An id is enough to show that a note exists, so one this folder can't reach stays unnamed.
            else if (against && allows(against->area))
                found.insert(id, "conflicts with " + other);
        }
    }
    return found;
}
} // namespace brain
