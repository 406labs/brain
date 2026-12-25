#include <brain/provider.h>
#include "internal_p.h"
#include "searchterms_p.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <algorithm>
#include <brain/backup.h>
#include <brain/contenthash.h>
#include <brain/embedder.h>
#include <brain/paths.h>
#include <brain/learning.h>
#include <brain/notechecks.h>
#include <brain/reconcile.h>
#include <brain/scopes.h>

namespace brain
{
// Claude flattens path separators and literal hyphens to the same character.
// Match existing parent directories without opening any provider files.
QString importProjectName(QString folder, const QString &homePath)
{
    const auto home = homePath.isEmpty() ? QDir::homePath() : homePath;
    const auto prefix = QString(home).replace('/', '-') + "-";
    if (!folder.startsWith(prefix))
        return folder.startsWith('-') ? QString() : folder;
    auto path = folder.mid(prefix.size());
    // T3 Code keeps worktrees in ~/.t3/worktrees/<project>/<id>. The id never names the project.
    static const QRegularExpression t3(R"(^-t3-worktrees-(.+)-[0-9a-f]{8}-[0-9a-f]{16}$)");
    if (const auto m = t3.match(path); m.hasMatch() && !m.captured(1).contains(".."))
        return m.captured(1);
    if (path.startsWith('-') || path.contains(".."))
        return {};
    const bool developer = path.startsWith("Developer-");
    auto remaining = developer ? path.mid(10) : path;
    auto directory = developer ? home + "/Developer" : home;
    while (!remaining.isEmpty()) {
        int end = remaining.size();
        while (end > 0) {
            const auto candidate = directory + "/" + remaining.left(end);
            if (QFileInfo(candidate).isDir()) {
                if (end == remaining.size()) {
                    if (remaining.compare("frontend", Qt::CaseInsensitive) == 0 ||
                        remaining.compare("backend", Qt::CaseInsensitive) == 0) {
                        const auto resolved = Scopes::resolve(candidate);
                        if (!resolved.projectParent.isEmpty() && !QFileInfo(candidate).isSymLink())
                            return resolved.projectPath();
                    }
                    // The parent of paired frontend and backend checkouts recalls only their
                    // shared area, so notes saved there belong in it.
                    const auto front = Scopes::resolve(candidate + "/frontend");
                    if (!front.projectParent.isEmpty() && !QFileInfo(candidate).isSymLink())
                        return front.projectParent + "/shared";
                    return remaining;
                }
                directory = candidate;
                remaining.remove(0, end + 1);
                break;
            }
            end = remaining.lastIndexOf('-', end - 1);
        }
        if (end <= 0)
            break;
    }
    return developer ? path.mid(10) : path;
}

QString memoryProject(const QString &area, const QString &source, const QString &ref,
                      QHash<QString, QString> &folders)
{
    const bool component = area == "project/frontend" || area == "project/backend";
    if (area.startsWith("project/") && !component)
        return area.mid(8);
    const auto spec = providerFor(source);
    if (!spec || spec->format != ImportFormat::ProjectFiles || ref.section('/', -2, -2) != "memory" || ref.section('/', -4, -4) != "projects")
        return component ? area.mid(8) : QString();
    const auto folder = ref.section('/', -3, -3);
    if (!folders.contains(folder))
        folders.insert(folder, importProjectName(folder).toLower());
    const auto project = folders.value(folder);
    if (component && !project.endsWith(area.mid(7)))
        return area.mid(8);
    return project;
}

// Task headings can start with a project name. Prefer the longest known
// prefix, leaving short sibling names such as "player tools" intact.
QString projectForTask(const QString &name, const QSet<QString> &projects)
{
    if (!projects.contains(name)) {
        for (auto end = name.lastIndexOf(' '); end > 0; end = name.lastIndexOf(' ', end - 1)) {
            const auto prefix = name.left(end);
            if (projects.contains(prefix))
                return name.indexOf(' ', end + 1) > 0 ? prefix : name;
        }
    }
    return name;
}

Result<QSet<QString>> knownProjects(Database &db)
{
    QSet<QString> out;
    auto q = db.prepare("SELECT DISTINCT substr(area, 9), origin, coalesce(source_agent, '') FROM memories "
                        "WHERE status='active' AND area GLOB 'project/?*' AND area NOT GLOB 'project/*/*'");
    while (q.next()) {
        // Codex task imports name areas after tasks, so they can't vouch for a project.
        const auto spec = providerFor(q.text(2));
        if (q.text(1) != "import" || (spec && spec->format == ImportFormat::ProjectFiles))
            out.insert(q.text(0));
    }
    if (q.failed())
        return q.outcome();
    return out;
}

QString projectFromContent(const QString &heading, const QSet<QString> &projects)
{
    // Claude names files with hyphens, so "brain-app-direction" and "Brain app direction" match alike.
    static const QRegularExpression separators(R"([\s_-]+)");
    const auto text = " " + heading.toLower().replace(separators, " ").trimmed() + " ";
    QStringList found;
    for (const auto &project : projects) {
        const auto name = QString(project).toLower().replace(separators, " ").trimmed();
        if (name.size() > 1 && text.contains(" " + name + " "))
            found << project;
    }
    // "pi-vnext-prototype" also contains "pi-vnext"; the longer name is the more specific one.
    std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.size() > b.size(); });
    for (int i = found.size() - 1; i > 0; --i) {
        const auto shorter = " " + QString(found.at(i)).replace(separators, " ") + " ";
        if ((" " + QString(found.first()).replace(separators, " ") + " ").contains(shorter))
            found.removeAt(i);
    }
    return found.size() == 1 ? found.first() : QString();
}

namespace
{
struct Note {
    QString id, title, body, area, source, ref, date, privacy, projectName, signature, identity;
    int revision = 0;
    bool automatic = false, task = false;
    std::vector<float> vector;
    QSet<QString> terms, heading;
    QString folded, topic;
    bool pending() const { return revision == 0; }
    QJsonObject view() const
    {
        return {{"id", id},
                {"rev", revision},
                {"title", title},
                {"body", body},
                {"area", area},
                {"project", projectName},
                {"agent", source.isEmpty() ? "Manual" : source},
                {"date", date},
                {"privacy", privacy},
                {"pending", pending()}};
    }
    void prepare(const QString &stableId, QHash<QString, QString> &folders)
    {
        projectName = memoryProject(area, source, ref, folders);
        topic = normalizeForHash(title);
        folded = normalizeForHash(body);
        const auto t = detail::significantTerms(body), h = detail::significantTerms(title);
        terms = {t.cbegin(), t.cend()};
        heading = {h.cbegin(), h.cend()};
        // A pending note keeps its decision when accepted unchanged. A revision invalidates it.
        identity = stableId + "/" + QString::number(qMax(1, revision)) + "/" + contentHash(title, body) +
                   "/" + signature;
    }
};
QString metadata(const QString &area, Kind kind, Sensitivity privacy, const QString &keywords,
                 const std::optional<QString> &from, const std::optional<QString> &until)
{
    return QString::fromUtf8(QJsonDocument(QJsonArray{area, toText(kind), toText(privacy), keywords,
                                                      from.value_or(""), until.value_or("")})
                                 .toJson(QJsonDocument::Compact));
}
Note fromMemory(const Memory &m)
{
    Note n;
    n.id = m.id;
    n.title = m.title;
    n.body = m.body;
    n.area = m.area;
    n.source = m.sourceAgent.value_or("");
    n.ref = m.sourceRef.value_or("");
    n.date = m.updatedAt;
    n.privacy = toText(m.sensitivity);
    n.revision = m.rev;
    n.signature = metadata(m.area, m.kind, m.sensitivity, m.keywords, m.validFrom, m.validUntil);
    const auto spec = providerFor(n.source);
    n.task = m.origin == Origin::Import && spec && spec->format == ImportFormat::TaskSections;
    n.automatic = m.rev == 1 && !m.supersedesId && m.provenance != Provenance::UserConfirmed;
    return n;
}
Note fromProposal(const Proposal &p)
{
    Note n;
    const auto &f = p.fields;
    n.id = p.id;
    n.title = f.title.value_or("");
    n.body = f.body.value_or("");
    n.area = f.area.value_or("");
    n.source = p.sourceAgent.value_or("");
    n.ref = p.sourceRef.value_or("");
    n.date = p.createdAt;
    const auto sensitivity = f.sensitivity.value_or(Sensitivity::Normal);
    n.privacy = toText(sensitivity);
    n.signature = metadata(n.area, f.kind.value_or(Kind::Fact), sensitivity, f.keywords.value_or(""),
                           f.validFrom, f.validUntil);
    const auto spec = providerFor(n.source);
    n.task = p.origin == Origin::Import && spec && spec->format == ImportFormat::TaskSections;
    n.automatic = p.origin != Origin::User;
    return n;
}
bool sameScope(const Note &a, const Note &b)
{
    if (a.signature != b.signature || a.projectName != b.projectName)
        return false;
    // Unresolved flattened paths can refer to unrelated repositories.
    auto origin = [](const Note &n) {
        const auto spec = providerFor(n.source);
        return spec && spec->format == ImportFormat::ProjectFiles && n.ref.contains("/memory/") ? n.ref.section('/', 0, -2) : QString();
    };
    return !a.projectName.isEmpty() || origin(a) == origin(b);
}
int shared(const QSet<QString> &a, const QSet<QString> &b)
{
    if (a.size() > b.size())
        return shared(b, a);
    int count = 0;
    for (const auto &t : a)
        count += b.contains(t);
    return count;
}
QString pairKey(const Note &a, const Note &b)
{
    auto keys = QStringList{a.identity, b.identity};
    keys.sort();
    return QString::fromLatin1(
        QCryptographicHash::hash(
            QJsonDocument(QJsonArray::fromStringList(keys)).toJson(QJsonDocument::Compact),
            QCryptographicHash::Sha256)
            .toHex());
}

bool incompatibleProjects(const Note &a, const Note &b)
{
    const auto &x = a.projectName, &y = b.projectName;
    return !x.isEmpty() && !y.isEmpty() && x != y;
}

QString differences(const QString &x, const QString &y)
{
    static const QRegularExpression numbers(
        R"(\b(?:\d+(?:[.:]\d+)*|one|two|three|four|five|six|seven|eight|nine|ten|eleven|twelve|uno|dos|tres|cuatro|cinco|seis|siete|ocho|nueve|diez)\b)");
    static const QRegularExpression negative(
        R"(\b(?:no|not|never|without|avoid|cannot|nunca|sin|evitar)\b|n['’]t\b)");
    if (negative.match(x).hasMatch() != negative.match(y).hasMatch())
        return "One version uses a negative or an exception.";
    static const QList<QPair<QString, QString>> opposites{
        {"enabled", "disabled"}, {"enable", "disable"},     {"on", "off"},
        {"allow", "block"},      {"always", "never"},       {"keep", "remove"},
        {"before", "after"},     {"true", "false"},         {"public", "private"},
        {"light", "dark"},       {"activar", "desactivar"}, {"permitir", "prohibir"},
        {"antes", "después"}};
    static const QRegularExpression boundary(R"([^\p{L}]+)");
    auto left = x.split(boundary, Qt::SkipEmptyParts), right = y.split(boundary, Qt::SkipEmptyParts);
    for (const auto &p : opposites)
        if ((left.contains(p.first) && !right.contains(p.first) && right.contains(p.second) &&
             !left.contains(p.second)) ||
            (right.contains(p.first) && !left.contains(p.first) && left.contains(p.second) &&
             !right.contains(p.second)))
            return "The notes use opposing terms.";
    auto values = [](const QString &s) {
        QSet<QString> found;
        auto matches = numbers.globalMatch(s);
        while (matches.hasNext())
            found.insert(matches.next().captured());
        return found;
    };
    auto l = values(x), r = values(y);
    if (!l.isEmpty() && !r.isEmpty() && l != r)
        return "The notes give different numbers, versions or times.";
    return {};
}
struct Match {
    QString kind, reason, left = {}, right = {};
};
// Restrict schedule comparisons to overlapping days. Different days can carry
// different values for the same property without contradicting each other.
int days(const QString &text)
{
    static const QRegularExpression pattern(
        R"(\b(monday|tuesday|wednesday|thursday|friday|saturday|sunday)s?\b|\b(weekdays?|weekends?)\b)");
    static const QStringList names{"mon", "tue", "wed", "thu", "fri", "sat", "sun"};
    int mask = 0;
    auto it = pattern.globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        if (m.capturedStart(1) >= 0)
            mask |= 1 << names.indexOf(m.captured(1).left(3));
        else
            mask |= m.captured(2).startsWith("weekday") ? 31 : 96;
    }
    return mask;
}

Match match(const Note &a, const Note &b, bool granite)
{
    if (incompatibleProjects(a, b))
        return {};
    const bool sameTitle = a.topic == b.topic && !a.topic.isEmpty();
    if (a.folded == b.folded && !a.folded.isEmpty())
        return {"duplicate", "The note text matches. Check the titles and context."};
    // Sequential identifiers distinguish records. "Ticket 12" and "Ticket 13" are not competing values.
    if (!sameTitle && a.folded.size() < 500 && b.folded.size() < 500) {
        static const QRegularExpression identifier(
            R"((?:\b(?:number|entry|ticket|issue|task|case|step|part|chapter|agent|item|group)\s+|#)\d+\b)");
        if (identifier.match(a.folded).hasMatch() &&
            QString(a.folded).replace(identifier, "#") == QString(b.folded).replace(identifier, "#"))
            return {};
    }
    const int common = shared(a.terms, b.terms);
    const auto smaller = qMin(a.terms.size(), b.terms.size()), larger = qMax(a.terms.size(), b.terms.size());
    const auto titles = shared(a.heading, b.heading);
    const bool sameSubject = sameTitle && (a.heading.size() >= 2 || (a.topic.size() >= 5 && common > 0)) &&
                             !QStringList{"user preferences", "reusable knowledge", "keywords",
                                          "rollout_summary_files", "failures and how to do differently"}
                                  .contains(a.topic);
    const bool shortClaim = sameTitle && a.topic.size() >= 3 && smaller > 0 && larger <= 8;
    const bool strong = common >= 3 && common >= smaller * .67 && common >= larger * .45;
    const bool matchingTopic = titles >= 2 && titles >= .6 * qMin(a.heading.size(), b.heading.size());
    const double cosine = embedding::cosine(a.vector, b.vector).value_or(0);
    const bool semantic = cosine >= (granite ? .95 : .88);
    const bool shortPair = larger <= 30;
    if (shortPair) {
        const auto leftDays = days(a.folded), rightDays = days(b.folded);
        if (leftDays && rightDays && !(leftDays & rightDays))
            return {};
        // An access restriction may state a lower bound rather than repeat the opening time.
        static const QRegularExpression opening(R"(\b(?:opens?|opening|entry|admission)\b.*\bat (\d+(?::\d+)?|[a-z]+)\b)");
        static const QRegularExpression untilTime(R"(\b(?:cannot|can't|may not)\s+(?:enter|visit|access)\b.*\buntil (\d+(?::\d+)?|[a-z]+)\b)");
        auto differentAccess = [](const Note &x, const Note &y) {
            auto start = opening.match(x.folded), limit = untilTime.match(y.folded);
            return start.hasMatch() && limit.hasMatch() && start.captured(1) != limit.captured(1);
        };
        if (!a.projectName.isEmpty() && a.projectName == b.projectName &&
            (differentAccess(a, b) || differentAccess(b, a)))
            return {"conflict", "Check whether the opening time agrees with the access restriction."};
        if (strong || (common >= 2 && common >= larger * .5) ||
            ((sameSubject || shortClaim || matchingTopic) && common >= 1 && common >= smaller * .5)) {
            auto reason = differences(a.folded, b.folded);
            if (!reason.isEmpty())
                return {"conflict", reason};
        }
    }
    if (sameSubject || shortClaim)
        return {"overlap", "These notes share a title. Check whether both details apply."};
    if (strong || semantic)
        return {"overlap", semantic ? "The local search model found closely related notes."
                                    : "Much of the wording overlaps."};
    if (shortPair || common < 4)
        return {};
    // Compare claims, not the sets of all dates and numbers in two long documents.
    const bool nested = larger > smaller * 1.6 && common >= smaller * .48;
    if (!nested && !matchingTopic && cosine < (granite ? .92 : .8) && common < larger * .3)
        return {};
    static const QRegularExpression split(R"(\n+|(?<=[.!?])\s+)");
    auto lines = [](const Note &n) {
        QList<QPair<QString, QSet<QString>>> result;
        for (const auto &line : n.body.split(split, Qt::SkipEmptyParts)) {
            auto w = detail::significantTerms(line);
            if (w.size() >= 4)
                result.append({line.trimmed(), QSet<QString>(w.cbegin(), w.cend())});
        }
        return result;
    };
    const auto aa = lines(a), bb = lines(b);
    Match best;
    double rank = 0;
    for (const auto &x : aa)
        for (const auto &y : bb) {
            const int overlap = shared(x.second, y.second);
            const auto small = qMin(x.second.size(), y.second.size());
            const auto large = qMax(x.second.size(), y.second.size());
            if (overlap < 4 || overlap < .56 * small || overlap < .34 * large)
                continue;
            const auto reason = differences(normalizeForHash(x.first), normalizeForHash(y.first));
            if (reason.isEmpty() && overlap < 6 && !(nested && smaller <= 12))
                continue;
            const double score = double(overlap) / large + (reason.isEmpty() ? 0. : 1.);
            if (score <= rank)
                continue;
            rank = score;
            best = reason.isEmpty()
                       ? Match{"overlap", "These passages share similar wording.", x.first, y.first}
                       : Match{"conflict", reason, x.first, y.first};
        }
    if (rank > 0)
        return best;
    if (nested && cosine >= (granite ? .91 : .775) && common >= 5 && smaller <= 40)
        return {"overlap", "A longer note may cover the same subject."};
    return {};
}
} // namespace

// The existing content hash covers title plus body. Catch retitled imports only when the
// text stands alone and scope, privacy, validity and type all agree.
Result<bool> duplicateBody(Database &db, const Proposal &incoming)
{
    auto n = fromProposal(incoming);
    if (n.body.size() < 32 || n.privacy == "sealed")
        return false;
    auto candidates =
        db.prepare("SELECT id,0 FROM memories WHERE status='active' AND sensitivity!='sealed' AND body=?1 "
                   "UNION ALL SELECT id,1 FROM proposals WHERE status='pending' AND action='add' AND "
                   "json_extract(payload,'$.body')=?1");
    candidates.bind(1, n.body);
    Store store(db);
    QHash<QString, QString> folders;
    while (candidates.next()) {
        if (n.terms.isEmpty())
            n.prepare("", folders);
        if (n.terms.size() < 5)
            return false;
        Note other;
        if (candidates.intValue(1)) {
            auto row = store.proposal(candidates.text(0));
            if (!row)
                return row.outcome();
            other = fromProposal(*row);
        } else {
            auto row = store.get(candidates.text(0));
            if (!row)
                return row.outcome();
            other = fromMemory(*row);
        }
        other.prepare("", folders);
        if (sameScope(n, other))
            return true;
    }
    BRAIN_TRY(candidates.outcome());
    return false;
}

Result<QByteArray> maintenanceKey(Database &db, const Clock &clock)
{
    // Hook deliveries also change SQLite's data_version. Only repeat the pairwise
    // comparison when its inputs change or the hourly freshness check is due.
    auto rows = db.prepare(
        "SELECT 'm',id,rev FROM memories WHERE status='active' AND sensitivity!='sealed' "
        "UNION ALL SELECT 'p',id,content_hash FROM proposals WHERE status='pending' "
        "UNION ALL SELECT DISTINCT 'd',memory_id,0 FROM documents "
        "UNION ALL SELECT 's',key,value FROM settings WHERE key='model' OR key LIKE 'compared/%' "
        "UNION ALL SELECT 'n',id,state FROM note_checks WHERE state NOT IN ('settled','unread') "
        "UNION ALL SELECT 'e',memory_id,content_hash FROM embeddings WHERE "
        "model_id=(SELECT value||'-q8-v1' FROM settings WHERE key='model') ORDER BY 1,2");
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArray::number(clock.now().toSecsSinceEpoch() / 3600));
    while (rows.next())
        for (int column = 0; column < 3; ++column)
            hash.addData(rows.text(column).toUtf8() + '\0');
    BRAIN_TRY(rows.outcome());
    return hash.result();
}

Result<Reconciliation> reconcile(Database &db, const QString &focus, const MemoryFields *edited,
                                 const Clock &clock)
{
    Store store(db);
    MemoryFilter filter;
    filter.status = MemoryStatus::Active;
    auto saved = store.list(filter);
    if (!saved)
        return saved.outcome();
    auto pending = store.proposals();
    if (!pending)
        return pending.outcome();
    // Text revisions and hashes don't cover attachments or pending changes.
    QSet<QString> protectedIds;
    auto documents = db.prepare("SELECT DISTINCT memory_id FROM documents");
    while (documents.next())
        protectedIds.insert(documents.text(0));
    BRAIN_TRY(documents.outcome());
    for (const auto &p : *pending)
        if (p.targetId)
            protectedIds.insert(*p.targetId);
    QHash<QString, QString> accepted, folders;
    auto ids =
        db.prepare("SELECT result_memory_id,id FROM proposals WHERE status='accepted' AND action='add'");
    while (ids.next())
        accepted.insert(ids.text(0), ids.text(1));
    BRAIN_TRY(ids.outcome());
    QList<Note> notes;
    QHash<QString, int> positions;
    Reconciliation report;
    const auto now = clock.now();
    const auto timestamp = formatTime(now);
    const auto cutoff = formatTime(now.addDays(-30));
    int expired = 0, aging = 0, uncertainProject = 0;
    static const QRegularExpression relative(
        R"(\b(latest (?:stable )?(?:version|release|build)|current(?:ly)? (?:version|release|build|deployed|running)|temporary workaround|última versión|versión actual)\b)",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression temporaryArea("^project/[0-9a-f]{8}-[0-9a-f]{16}$");
    for (const auto &m : *saved) {
        if (m.sensitivity == Sensitivity::Sealed)
            continue;
        if (focus.isEmpty()) {
            QJsonObject hint;
            if (m.validUntil && *m.validUntil < timestamp) {
                hint["expired"] = true;
                ++expired;
            } else if (!m.validUntil && m.validFrom.value_or("") <= timestamp &&
                       qMax(m.updatedAt, m.lastConfirmedAt.value_or("")) <= cutoff &&
                       (m.kind == Kind::Fact || m.kind == Kind::Procedure) &&
                       relative.match(m.title + "\n" + m.body).hasMatch()) {
                hint["aging"] = true;
                ++aging;
            }
            if (m.origin == Origin::Agent && temporaryArea.match(m.area).hasMatch()) {
                hint["project"] = true;
                ++uncertainProject;
            }
            if (!hint.isEmpty())
                report.hints[m.id] = hint;
        }
        auto n = fromMemory(m);
        n.prepare(accepted.value(m.id, m.id), folders);
        positions.insert(m.id, notes.size());
        notes.append(std::move(n));
    }
    const int active = notes.size();
    if (focus.isEmpty()) {
        auto vec = db.prepare(
            "SELECT e.memory_id,e.vector FROM embeddings e JOIN memories m ON m.id=e.memory_id "
            "WHERE m.status='active' AND m.sensitivity!='sealed' AND m.content_hash=e.content_hash "
            "AND e.model_id=(SELECT value||'-q8-v1' FROM settings WHERE key='model')");
        while (vec.next()) {
            const int index = positions.value(vec.text(0), -1);
            auto v = embedding::decode(vec.blob(1));
            if (v && index >= 0)
                notes[index].vector = std::move(*v);
        }
        BRAIN_TRY(vec.outcome());
    }
    for (auto &p : pending.value()) {
        if (p.action != ProposalAction::Add)
            continue;
        if (p.id == focus && edited)
            p.fields = *edited;
        if (p.fields.sensitivity == Sensitivity::Sealed)
            continue;
        auto n = fromProposal(p);
        n.prepare(p.id, folders);
        notes.append(std::move(n));
    }
    QSet<QString> known;
    for (const auto &n : std::as_const(notes))
        if (!n.task && !n.projectName.isEmpty())
            known.insert(QString(n.projectName).replace('-', ' '));
    for (auto &n : notes)
        if (n.task)
            n.projectName = projectForTask(n.projectName.replace('-', ' '), known).replace(' ', '-');
    auto model = store.setting("model");
    if (!model)
        return model.outcome();
    int different = 0, duplicates = 0, conflicts = 0, overlaps = 0;
    QSet<QString> redundant;
    for (int i = 0; i < notes.size(); ++i) {
        const Note &a = notes[i];
        if (!focus.isEmpty() && a.id != focus)
            continue;
        for (int j = focus.isEmpty() ? i + 1 : 0; j < notes.size(); ++j) {
            if (i == j)
                continue;
            const Note &b = notes[j];
            auto why = match(a, b, *model == "granite");
            if (why.kind.isEmpty())
                continue;
            const auto key = pairKey(a, b);
            auto decision = store.setting("compared/" + key);
            if (!decision)
                return decision.outcome();
            if (*decision == "both")
                continue;
            if (focus.isEmpty()) {
                for (const auto *side : {&a, &b}) {
                    if (side->pending())
                        continue;
                    auto hint = report.hints.value(side->id).toObject();
                    const auto old = hint.value("kind").toString();
                    if (old.isEmpty() || old == "overlap" || why.kind == "conflict") {
                        hint["kind"] = why.kind;
                        hint["pair"] = key;
                        // Only a saved note can be opened from the library.
                        if (const Note &other = side == &a ? b : a; !other.pending())
                            hint["other"] = other.id;
                        else
                            hint.remove("other");
                        report.hints[side->id] = hint;
                    }
                }
            }
            const bool exact = a.body == b.body && a.title == b.title && sameScope(a, b)
                               && !protectedIds.contains(a.id) && !protectedIds.contains(b.id);
            // Never automatically discard a manually written or revised note.
            QString extra;
            if (exact && b.automatic && !redundant.contains(a.id))
                extra = b.id;
            else if (exact && a.automatic && !a.pending() && !b.pending() && !b.automatic &&
                     !redundant.contains(b.id))
                extra = a.id;
            if (!extra.isEmpty())
                redundant.insert(extra);
            if (!a.source.isEmpty() && !b.source.isEmpty() && a.source != b.source)
                ++different;
            if (why.kind == "duplicate")
                ++duplicates;
            else if (why.kind == "conflict")
                ++conflicts;
            else
                ++overlaps;
            if (a.pending())
                report.held.insert(a.id);
            if (b.pending())
                report.held.insert(b.id);
            auto left = a.view(), right = b.view();
            if (!why.left.isEmpty()) {
                left["passage"] = why.left;
                right["passage"] = why.right;
            }
            report.pairs.append(QJsonObject{{"key", key},
                                            {"kind", why.kind},
                                            {"reason", why.reason},
                                            {"left", left},
                                            {"right", right},
                                            {"extra", extra}});
        }
    }
    if (focus.isEmpty()) {
        // What the learning model said about saved notes outranks a guess from their wording.
        auto findings = NoteChecks(db).open(true);
        if (!findings)
            return findings.outcome();
        for (const auto &f : *findings)
            for (const auto *side : {&f.note, f.other ? &*f.other : nullptr}) {
                if (!side)
                    continue;
                auto hint = report.hints.value(side->id).toObject();
                if (hint.contains("check") && !f.confirmed)
                    continue;
                hint["kind"] = f.verdict;
                hint["check"] = f.reason;
                hint.remove("pair");
                if (f.other)
                    hint["other"] = side == &f.note ? f.other->id : f.note.id;
                else
                    hint.remove("other");
                report.hints[side->id] = hint;
            }
    }
    report.counts = {{"active", active},
                     {"expired", expired},
                     {"possibly_outdated", aging},
                     {"unusual_project", uncertainProject},
                     {"pending", notes.size() - active},
                     {"held", report.held.size()},
                     {"pairs", report.pairs.size()},
                     {"cross_provider", different},
                     {"possible_conflicts", conflicts},
                     {"overlaps", overlaps},
                     {"matching_text", duplicates},
                     {"safe_duplicates", redundant.size()}};
    return report;
}

namespace
{
Outcome removeSide(Store &store, const QJsonObject &side)
{
    const auto id = side["id"].toString();
    if (side["pending"].toBool())
        return store.reject(id, Actor::user(), "Resolved in Compare").outcome();
    return store.archive(id, side["rev"].toInt(), Actor::user(), "Resolved in Compare").outcome();
}
} // namespace

Outcome resolvePair(Database &db, const QString &key, const QString &choice, QStringList *saved)
{
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    auto scan = reconcile(db);
    if (!scan)
        return scan.outcome();
    Store store(db);
    for (auto item : scan->pairs) {
        const auto pair = item.toObject();
        if (pair["key"] != key)
            continue;
        if (choice == "both") {
            BRAIN_TRY(store.setSetting("compared/" + key, "both"));
            // "Both valid" means keep both, so the pending sides are saved too.
            for (const char *name : {"left", "right"}) {
                const auto side = pair[name].toObject();
                if (!side["pending"].toBool())
                    continue;
                auto accepted = store.accept(side["id"].toString(), Actor::user());
                if (!accepted)
                    return accepted.outcome();
                if (saved)
                    saved->append(accepted->memory.id);
            }
        } else if (choice == pair["left"].toObject()["id"] || choice == pair["right"].toObject()["id"]) {
            auto side = pair[choice == pair["left"].toObject()["id"] ? "left" : "right"].toObject();
            BRAIN_TRY(removeSide(store, side));
        } else
            return Outcome::error("Invalid choice");
        return tx.commit();
    }
    return Outcome::conflict("These notes changed. Refresh Activity before deciding.");
}

Result<int> maintainLibrary(Database &db, const Clock &clock)
{
    if (Learning::brainPaused(db))
        return 0;
    const auto now = formatTime(clock.now());
    // No write lock or pairwise comparison on an ordinary idle worker tick.
    auto candidates = [&]() -> Result<QHash<QString, QString>> {
        auto q = db.prepare(
            "SELECT m.id, m.valid_until < ?1 FROM memories m "
            "WHERE m.status='active' AND m.rev=1 AND m.sensitivity='normal' "
            "AND m.origin IN ('agent','import') AND m.provenance!='user-confirmed' "
            "AND m.supersedes_id IS NULL AND NOT EXISTS (SELECT 1 FROM documents WHERE memory_id=m.id) "
            "AND NOT EXISTS (SELECT 1 FROM proposals WHERE target_id=m.id AND status='pending') "
            "AND (m.valid_until < ?1 OR EXISTS (SELECT 1 FROM memories n WHERE n.id!=m.id "
            "AND n.status='active' AND n.sensitivity='normal' AND n.area=m.area "
            "AND n.content_hash=m.content_hash AND n.title=m.title AND n.body=m.body))");
        q.bind(1, now);
        QHash<QString, QString> found;
        while (q.next())
            found.insert(q.text(0), q.intValue(1) ? "Expired" : "");
        BRAIN_TRY(q.outcome());
        return found;
    };
    auto possible = candidates();
    if (!possible)
        return possible.outcome();
    if (possible->isEmpty())
        return 0;
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    if (Learning::brainPaused(db))
        return 0;
    auto current = candidates();
    if (!current)
        return current.outcome();
    if (current->values().contains(QString())) {
        auto report = reconcile(db, {}, nullptr, clock);
        if (!report)
            return report.outcome();
        for (const auto &v : report->pairs) {
            const auto pair = v.toObject();
            const auto extra = pair["extra"].toString();
            if (current->contains(extra) && current->value(extra).isEmpty() &&
                !pair["left"].toObject()["pending"].toBool() && !pair["right"].toObject()["pending"].toBool())
                current.value().insert(extra, "Exact duplicate");
        }
    }
    Store store(db, clock);
    int count = 0;
    for (auto it = current->cbegin(); it != current->cend(); ++it) {
        if (it.value().isEmpty())
            continue;
        auto archived = store.archive(it.key(), 1, Actor::user(), "Automatic maintenance: " + it.value());
        if (!archived)
            return archived.outcome();
        ++count;
    }
    BRAIN_TRY(tx.commit());
    return count;
}

Result<QJsonObject> reconcileLibrary(Database &db, bool dry)
{
    auto preview = reconcile(db);
    if (!preview)
        return preview.outcome();
    auto result = preview->counts;
    result["dry_run"] = dry;
    result["removed"] = 0;
    if (dry || !result["safe_duplicates"].toInt())
        return result;
    auto backup = Backup(db, Paths::fromEnvironment()).create();
    if (!backup)
        return backup.outcome();
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    auto current = reconcile(db);
    if (!current)
        return current.outcome();
    Store store(db);
    QSet<QString> removed;
    for (auto item : current->pairs) {
        auto pair = item.toObject();
        auto extra = pair["extra"].toString();
        if (extra.isEmpty() || removed.contains(extra))
            continue;
        auto side = pair[pair["left"].toObject()["id"] == extra ? "left" : "right"].toObject();
        BRAIN_TRY(removeSide(store, side));
        removed.insert(extra);
    }
    BRAIN_TRY(tx.commit());
    result["removed"] = removed.size();
    return result;
}
} // namespace brain
