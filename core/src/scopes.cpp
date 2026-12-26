#include "brain/scopes.h"

#include "brain/area.h"
#include "internal_p.h"

#include <brain/store.h>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>
#include <tuple>
#include <vector>

namespace brain {

namespace {

const QLatin1String kEveryArea("*");
const QLatin1String kRepoToken("<repo>");

constexpr int kPatternMax = 1000;
constexpr int kPriorityLimit = 1000;
constexpr int kWalkUpLimit = 64; // folders to climb looking for .git

Outcome invalid(const QString &message)
{
    return Outcome::rejected(RejectReason::Validation, message);
}

QString shown(const QString &text)
{
    const QString simple = text.simplified();
    return simple.size() > 60 ? simple.left(60) + QChar(0x2026) : simple;
}

QString nfc(const QString &text)
{
    return text.normalized(QString::NormalizationForm_C);
}

// The canonical form of a path that may not exist: the part that exists is resolved through the
// file system (symlinks, and letter case where the file system ignores it), the rest is kept.
QString canonicalAsFarAsExists(const QString &path)
{
    // A NUL cannot be part of a path; the file system would stop reading there, so stop first.
    const QString given = path.left(path.indexOf(QChar(0)) < 0 ? path.size() : path.indexOf(QChar(0)));
    if (given.isEmpty())
        return QString();
    const QString clean = QDir::cleanPath(QDir(given).absolutePath());

    QString existing = clean;
    QStringList rest;
    for (;;) {
        const QString canonical = QFileInfo(existing).canonicalFilePath();
        if (!canonical.isEmpty()) {
            QString out = canonical;
            for (const QString &part : std::as_const(rest)) {
                if (!out.endsWith(QLatin1Char('/')))
                    out += QLatin1Char('/');
                out += part;
            }
            return nfc(out);
        }
        const qsizetype slash = existing.lastIndexOf(QLatin1Char('/'));
        if (slash < 0 || existing.size() <= 1)
            return nfc(clean);
        rest.prepend(existing.mid(slash + 1));
        existing = slash == 0 ? QStringLiteral("/") : existing.left(slash);
    }
}

// The first line of a small text file, trimmed. Empty if it cannot be read.
QString firstLine(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QString();
    const QByteArray data = file.read(4096);
    const qsizetype newline = data.indexOf('\n');
    return QString::fromUtf8(newline < 0 ? data : data.left(newline)).trimmed();
}

QString resolveAgainst(const QString &base, const QString &path)
{
    return QDir::isAbsolutePath(path) ? path : base + QLatin1Char('/') + path;
}

// A folder name as an area segment: lowercase, [a-z0-9._-], starting with a letter or digit.
QString areaSegment(const QString &name)
{
    QString out;
    const QString lower = name.toLower();
    for (const QChar c : lower) {
        const ushort u = c.unicode();
        const bool alnum = (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9');
        if (alnum)
            out += c;
        else if (!out.isEmpty()) // never start with a separator
            out += (c == QLatin1Char('.') || c == QLatin1Char('_')) ? c : QLatin1Char('-');
    }
    while (out.endsWith(QLatin1Char('-')))
        out.chop(1);
    return out.left(60);
}

QString repoNameOf(const QString &root)
{
    QString name = QFileInfo(root).fileName();
    if (name.endsWith(QLatin1String(".git"), Qt::CaseInsensitive)) // a bare repository
        name.chop(4);
    return areaSegment(name);
}

QString pairedProject(const QString &parent)
{
    const auto name = repoNameOf(parent);
    if (name.isEmpty() || parent == QDir::homePath() || name == "developer" || name == "projects" ||
        name == "repos" || name == "work" || name == "src")
        return {};
    // A generic directory name alone is insufficient evidence of a shared project.
    for (const auto &component : {QStringLiteral("frontend"), QStringLiteral("backend")}) {
        const QFileInfo directory(parent + "/" + component);
        const QFileInfo git(directory.filePath() + "/.git");
        if (directory.isSymLink() || git.isSymLink() || !git.isDir())
            return {};
    }
    return name;
}

// If `dir` is the root of a linked git worktree, the main checkout's folder; else empty.
//
// A worktree has a `.git` *file* saying `gitdir: <main>/.git/worktrees/<name>`, and that folder
// has `commondir` (usually `../..`) and `gitdir` (the way back to the worktree's `.git`). The way
// back is checked: without it, a `.git` file in any downloaded folder could claim to be a
// worktree of some other repository, or of the home folder, and get that folder's scope.
QString mainCheckoutOfWorktree(const QString &dir, const QString &dotGitFile)
{
    const QString line = firstLine(dotGitFile);
    const QLatin1String prefix("gitdir:");
    if (!line.startsWith(prefix))
        return QString();
    const QString gitDir =
        QFileInfo(resolveAgainst(dir, line.mid(prefix.size()).trimmed())).canonicalFilePath();
    if (gitDir.isEmpty() || !QFileInfo(gitDir).isDir())
        return QString();

    const QString commonLine = firstLine(gitDir + QStringLiteral("/commondir"));
    if (commonLine.isEmpty()) // a submodule or --separate-git-dir: its own repository
        return QString();
    const QString commonDir = QFileInfo(resolveAgainst(gitDir, commonLine)).canonicalFilePath();
    if (commonDir.isEmpty())
        return QString();
    if (QFileInfo(gitDir).absolutePath() != commonDir + QStringLiteral("/worktrees"))
        return QString();

    const QString backLine = firstLine(gitDir + QStringLiteral("/gitdir"));
    if (backLine.isEmpty())
        return QString();
    const QString back = QFileInfo(resolveAgainst(gitDir, backLine)).canonicalFilePath();
    if (back.isEmpty() || back != QFileInfo(dotGitFile).canonicalFilePath())
        return QString();

    // <main>/.git, or a bare repository, which stands in for the main checkout it does not have.
    const QFileInfo common(commonDir);
    return common.fileName() == QLatin1String(".git") ? common.absolutePath() : commonDir;
}

// ---- areas in rules

bool isAreaTemplate(const QString &entry)
{
    if (entry == kEveryArea)
        return true;
    QString concrete = entry;
    concrete.replace(kRepoToken, QStringLiteral("r"));
    return area::isValid(concrete);
}

// Splits a stored or typed list. Entries that are not areas are returned in `bad`.
QStringList parseAreaTemplates(const QStringList &raw, QStringList *bad = nullptr)
{
    QStringList out;
    for (const QString &item : raw) {
        const QStringList parts = item.split(QLatin1Char(','), Qt::SkipEmptyParts);
        for (const QString &part : parts) {
            const QString entry = area::normalized(part);
            if (entry.isEmpty())
                continue;
            if (!isAreaTemplate(entry)) {
                if (bad)
                    *bad << entry;
                continue;
            }
            if (!out.contains(entry))
                out << entry;
        }
    }
    return out;
}

std::optional<QString> joinedOrNull(const QStringList &areas)
{
    return areas.isEmpty() ? std::optional<QString>() : std::optional<QString>(areas.join(QLatin1Char(',')));
}

bool under(const QString &areaName, const QString &ancestor)
{
    if (ancestor == kEveryArea)
        return true;
    if (areaName == kEveryArea)
        return false;
    return area::isAtOrUnder(areaName, ancestor);
}

// Ancestors are strictly shorter, so along one chain of ancestors the length orders by depth.
int depth(const QString &areaName)
{
    return areaName == kEveryArea ? -1 : int(areaName.size());
}

// The repository in which an entry covers `areaName`, or empty if there is none: work/<repo> covers
// work/api/docs in the repository api.
QString repoReaching(const QString &entry, const QString &areaName)
{
    if (!entry.contains(kRepoToken))
        return {};
    const QString candidate = areaName.section(QLatin1Char('/'), 0, entry.count(QLatin1Char('/')));
    // Every <repo> in one entry stands for the same name.
    QString pattern = QRegularExpression::escape(entry);
    const QString token = QRegularExpression::escape(kRepoToken);
    pattern.replace(pattern.indexOf(token), token.size(), QStringLiteral("([a-z0-9][a-z0-9._-]*)"));
    pattern.replace(token, QStringLiteral("\\1"));
    const QString name = QRegularExpression(QRegularExpression::anchoredPattern(pattern)).match(candidate).captured(1);
    // Folder names are cleaned up and cut to length, so some names belong to no repository. The
    // added letter keeps a name that was cut right after a hyphen.
    return areaSegment(name) == name || areaSegment(name + QLatin1Char('x')) == name ? name : QString();
}

// ---- patterns

Outcome normalizePattern(QString &pattern)
{
    QString p = nfc(pattern.trimmed());
    if (p.isEmpty())
        return invalid(QStringLiteral("a scope rule needs a folder pattern such as ~/Developer/work/**"));
    if (p.size() > kPatternMax)
        return invalid(QStringLiteral("the pattern is too long (at most %1 characters)").arg(kPatternMax));
    for (const QChar c : std::as_const(p)) {
        if (c.unicode() < 0x20 || c.unicode() == 0x7f)
            return invalid(QStringLiteral("the pattern contains a control character"));
    }
    const bool home = p == QLatin1String("~") || p.startsWith(QLatin1String("~/"));
    if (!home && !p.startsWith(QLatin1Char('/')))
        return invalid(QStringLiteral("the pattern must be an absolute path or start with ~"));

    const QStringList segments = p.mid(home ? 1 : 0).split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString &segment : segments) {
        if (segment == QLatin1String(".") || segment == QLatin1String(".."))
            return invalid(QStringLiteral("the pattern must not contain . or .. parts"));
    }
    p = (home ? QStringLiteral("~") : QString())
        + (segments.isEmpty() ? QString() : QLatin1Char('/') + segments.join(QLatin1Char('/')));
    if (p.isEmpty())
        p = QStringLiteral("/");
    pattern = p;
    return Outcome::success();
}

bool hasWildcard(const QString &segment)
{
    return segment.contains(QLatin1Char('*'));
}

// `*` matches any run of characters inside one segment.
bool segmentMatches(QStringView pattern, QStringView text, Qt::CaseSensitivity cs)
{
    qsizetype p = 0, t = 0, star = -1, mark = 0;
    while (t < text.size()) {
        if (p < pattern.size() && pattern.at(p) == QLatin1Char('*')) {
            star = p++;
            mark = t;
        } else if (p < pattern.size() && pattern.mid(p, 1).compare(text.mid(t, 1), cs) == 0) {
            ++p;
            ++t;
        } else if (star >= 0) {
            p = star + 1;
            t = ++mark;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern.at(p) == QLatin1Char('*'))
        ++p;
    return p == pattern.size();
}

bool segmentsMatch(const QStringList &pattern, const QStringList &path, Qt::CaseSensitivity cs)
{
    // reach[j]: the pattern segments so far can match the first j path segments.
    std::vector<char> reach(size_t(path.size()) + 1, 0);
    reach[0] = 1;
    for (const QString &segment : pattern) {
        std::vector<char> next(reach.size(), 0);
        if (segment == QLatin1String("**")) {
            bool any = false;
            for (size_t j = 0; j < reach.size(); ++j) {
                any = any || reach[j];
                next[j] = any; // zero or more whole segments
            }
        } else {
            for (size_t j = 0; j + 1 < reach.size(); ++j) {
                if (reach[j] && segmentMatches(segment, path.at(qsizetype(j)), cs))
                    next[j + 1] = 1;
            }
        }
        reach.swap(next);
    }
    return reach.back() != 0;
}

struct Specificity
{
    int prefixLength = 0;
    int priority = 0;
    int exact = 0;

    std::tuple<int, int, int> key() const { return {prefixLength, priority, exact}; }
    bool operator<(const Specificity &o) const { return key() < o.key(); }
    bool operator==(const Specificity &o) const { return key() == o.key(); }
    bool operator>(const Specificity &o) const { return o < *this; }
    bool operator>=(const Specificity &o) const { return !(*this < o); }
};

struct ExpandedPattern
{
    bool valid = false;
    QString pattern; // absolute, literal start canonical
    Specificity specificity;
};

ExpandedPattern expandPattern(const ScopeRule &rule, const QString &canonicalHome)
{
    ExpandedPattern out;
    QString p = nfc(rule.pattern.trimmed());
    if (p == QLatin1String("~") || p.startsWith(QLatin1String("~/"))) {
        if (canonicalHome.isEmpty())
            return out;
        p = canonicalHome + p.mid(1);
    }
    if (!p.startsWith(QLatin1Char('/')))
        return out;

    const QStringList segments = p.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    qsizetype literalCount = 0;
    while (literalCount < segments.size() && !hasWildcard(segments.at(literalCount)))
        ++literalCount;

    // The literal start goes through the file system, so `~/work/**` still matches when ~/work is
    // a symlink: folders are always matched by their canonical path.
    const QString literal =
        canonicalAsFarAsExists(QLatin1Char('/') + segments.mid(0, literalCount).join(QLatin1Char('/')));
    out.pattern = literal;
    for (qsizetype i = literalCount; i < segments.size(); ++i) {
        if (!out.pattern.endsWith(QLatin1Char('/')))
            out.pattern += QLatin1Char('/');
        out.pattern += segments.at(i);
    }

    int prefix = int(literal.size());
    if (literalCount < segments.size()) {
        const qsizetype star = segments.at(literalCount).indexOf(QLatin1Char('*'));
        if (star > 0)
            prefix += 1 + int(star);
    }
    out.specificity = Specificity{prefix, rule.priority, literalCount == segments.size() ? 1 : 0};
    out.valid = true;
    return out;
}

struct Entry
{
    QString area;
    Specificity specificity;
};

void addEntries(QList<Entry> &into, const QStringList &templates, const Specificity &specificity,
                const QString &repoName)
{
    for (const QString &raw : parseAreaTemplates(templates)) {
        QString areaName = raw;
        if (areaName.contains(kRepoToken)) {
            if (repoName.isEmpty()) // not in a repository: this entry names nothing
                continue;
            areaName.replace(kRepoToken, repoName);
        }
        if (areaName != kEveryArea && !area::isValid(areaName))
            continue;
        into << Entry{areaName, specificity};
    }
}

bool anyBetween(const QStringList &candidates, const QString &lower, const QString &upper)
{
    for (const QString &c : candidates) {
        if (under(lower, c) && under(c, upper))
            return true;
    }
    return false;
}

// Removes entries that change nothing, so the decision reads as what it means.
void minimise(QStringList &allowed, QStringList &denied)
{
    allowed.removeDuplicates();
    denied.removeDuplicates();

    for (bool changed = true; changed;) {
        changed = false;
        // A deny with no allow above it carves out of nothing.
        for (qsizetype i = 0; i < denied.size() && !changed; ++i) {
            bool carves = false;
            for (const QString &a : std::as_const(allowed))
                carves = carves || under(denied.at(i), a);
            if (!carves) {
                denied.removeAt(i);
                changed = true;
            }
        }
        // An allow under another allow, with no deny between the two, adds nothing.
        for (qsizetype i = 0; i < allowed.size() && !changed; ++i) {
            for (qsizetype k = 0; k < allowed.size() && !changed; ++k) {
                if (i != k && under(allowed.at(i), allowed.at(k))
                    && !anyBetween(denied, allowed.at(i), allowed.at(k))) {
                    allowed.removeAt(i);
                    changed = true;
                }
            }
        }
        // The same for a deny under another deny with no allow between.
        for (qsizetype i = 0; i < denied.size() && !changed; ++i) {
            for (qsizetype k = 0; k < denied.size() && !changed; ++k) {
                if (i != k && under(denied.at(i), denied.at(k))
                    && !anyBetween(allowed, denied.at(i), denied.at(k))) {
                    denied.removeAt(i);
                    changed = true;
                }
            }
        }
    }
    std::sort(allowed.begin(), allowed.end());
    std::sort(denied.begin(), denied.end());
}

ScopeRule readRule(const Statement &st)
{
    ScopeRule rule;
    rule.id = st.int64Value(0);
    rule.pattern = st.text(1);
    rule.areasAllowed = parseAreaTemplates({st.text(2)});
    rule.areasDenied = parseAreaTemplates({st.text(3)});
    rule.allowPrivate = st.intValue(4) != 0;
    rule.priority = st.intValue(5);
    return rule;
}

} // namespace

// ---- ScopeDecision ---------------------------------------------------------------------------

bool ScopeDecision::allows(const QString &areaName) const
{
    if (!area::isValid(areaName))
        return false;
    constexpr int none = -2;
    int bestAllow = none;
    int bestDeny = none;
    for (const QString &a : allowedAreas) {
        if (under(areaName, a))
            bestAllow = std::max(bestAllow, depth(a));
    }
    for (const QString &d : deniedAreas) {
        if (under(areaName, d))
            bestDeny = std::max(bestDeny, depth(d));
    }
    // The deepest entry that covers the area decides; a deny wins a tie.
    return bestAllow != none && bestAllow > bestDeny;
}

ScopeDecision ScopeDecision::everything()
{
    ScopeDecision decision;
    decision.allowedAreas = QStringList{kEveryArea};
    decision.allowPrivate = true;
    return decision;
}

ScopeDecision ScopeDecision::fallback()
{
    ScopeDecision decision;
    decision.allowedAreas = QStringList{QStringLiteral("general"), QStringLiteral("prefs")};
    decision.allowPrivate = false;
    return decision;
}

// ---- Scopes ----------------------------------------------------------------------------------

Scopes::Scopes(Database &db) : m_db(db), m_home(QDir::homePath()) {}

void Scopes::setHomeDir(const QString &home)
{
    m_home = home;
}

Qt::CaseSensitivity Scopes::pathCaseSensitivity()
{
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    return Qt::CaseInsensitive;
#else
    return Qt::CaseSensitive;
#endif
}

Result<QList<ScopeRule>> Scopes::rules()
{
    Statement st = m_db.prepare("SELECT id, pattern, areas_allowed, areas_denied, allow_private, priority "
                                "FROM scope_rules ORDER BY id");
    QList<ScopeRule> out;
    while (st.next())
        out << readRule(st);
    if (st.failed())
        return st.outcome();
    return out;
}

Result<ScopeRule> Scopes::addRule(const ScopeRule &ruleIn, const Actor &by)
{
    if (by.kind != ActorKind::User)
        return Outcome::rejected(RejectReason::NotAllowed, QStringLiteral("only the user can change scope rules"));
    if (!m_db.isOpen())
        return Outcome::error(QStringLiteral("the database is not open"));
    if (m_db.isReadOnly())
        return Outcome::error(QStringLiteral("the database is open read-only"));

    ScopeRule rule = ruleIn;
    BRAIN_TRY(normalizePattern(rule.pattern));

    QStringList bad;
    rule.areasAllowed = parseAreaTemplates(ruleIn.areasAllowed, &bad);
    rule.areasDenied = parseAreaTemplates(ruleIn.areasDenied, &bad);
    if (!bad.isEmpty()) {
        return invalid(QStringLiteral("'%1' is not an area; use a lowercase path such as prefs, work/client "
                                      "or project/<repo>, or * for every area")
                           .arg(shown(bad.first())));
    }
    if (rule.priority < -kPriorityLimit || rule.priority > kPriorityLimit) {
        return invalid(QStringLiteral("the priority must be between %1 and %2")
                           .arg(-kPriorityLimit)
                           .arg(kPriorityLimit));
    }

    Transaction tx(m_db);
    BRAIN_TRY(tx.status());
    {
        Statement existing = m_db.prepare("SELECT id FROM scope_rules WHERE pattern = ?1");
        existing.bind(1, rule.pattern);
        if (existing.next()) {
            const QString id = QString::number(existing.int64Value(0));
            return Outcome::rejected(RejectReason::Duplicate,
                                     QStringLiteral("rule %1 already covers %2; remove it first to replace it")
                                         .arg(id, shown(rule.pattern)),
                                     id);
        }
        if (existing.failed())
            return existing.outcome();
    }
    {
        Statement st = m_db.prepare(
            "INSERT INTO scope_rules(pattern, areas_allowed, areas_denied, allow_private, priority) "
            "VALUES (?1, ?2, ?3, ?4, ?5) RETURNING id");
        st.bind(1, rule.pattern)
            .bindNullable(2, joinedOrNull(rule.areasAllowed))
            .bindNullable(3, joinedOrNull(rule.areasDenied))
            .bind(4, rule.allowPrivate ? 1 : 0)
            .bind(5, rule.priority);
        if (!st.next())
            return st.failed() ? st.outcome() : Outcome::error(QStringLiteral("the rule was not stored"));
        rule.id = st.int64Value(0);
        if (!st.run())
            return st.outcome();
    }
    BRAIN_TRY(tx.commit());
    return rule;
}

Outcome Scopes::removeRule(qint64 id, const Actor &by)
{
    if (by.kind != ActorKind::User)
        return Outcome::rejected(RejectReason::NotAllowed, QStringLiteral("only the user can change scope rules"));
    if (!m_db.isOpen())
        return Outcome::error(QStringLiteral("the database is not open"));
    if (m_db.isReadOnly())
        return Outcome::error(QStringLiteral("the database is open read-only"));

    Transaction tx(m_db);
    BRAIN_TRY(tx.status());
    {
        Statement st = m_db.prepare("DELETE FROM scope_rules WHERE id = ?1");
        st.bind(1, id);
        if (!st.run())
            return st.outcome();
    }
    if (m_db.changes() != 1)
        return Outcome::notFound(QStringLiteral("there is no scope rule %1").arg(id));
    return tx.commit();
}

Outcome Scopes::checkArea(const QString &areaName)
{
    if (area::isStandard(areaName))
        return Outcome::success();
    const auto all = rules();
    if (!all)
        return all.outcome();

    bool byWildcard = false;
    for (ScopeRule rule : *all) {
        // Asks evaluate() what a folder under this rule alone sees, so a deny counts here exactly as
        // it does for recall. Each repository the area could belong to is tried, and none at all.
        ResolvedFolder folder;
        folder.path = rule.pattern = QStringLiteral("/folder");
        QStringList repos{QString()};
        for (const QString &entry : std::as_const(rule.areasAllowed))
            repos << repoReaching(entry, areaName);
        // An entry names an area only if its top level is spelled out.
        ScopeRule named = rule;
        named.areasAllowed.removeIf([](const QString &entry) {
            return entry == kEveryArea || entry.section(QLatin1Char('/'), 0, 0).contains(kRepoToken);
        });
        for (const QString &repo : std::as_const(repos)) {
            folder.repoName = repo;
            if (evaluate({named}, folder, m_home).allows(areaName))
                return Outcome::success();
            byWildcard = byWildcard || evaluate({rule}, folder, m_home).allows(areaName);
        }
    }

    const QString likely = area::likelyStandard(areaName);
    if (byWildcard && likely.isEmpty())
        return Outcome::success();
    return invalid(QStringLiteral("folders do not recall the area '%1'.%2 Use prefs, general or project/NAME, "
                                  "or an area that one of the user's folder rules allows by name.")
                       .arg(shown(areaName), likely.isEmpty() ? QString()
                                                              : QStringLiteral(" Did you mean '%1'?").arg(likely)));
}

ResolvedFolder Scopes::resolve(const QString &folder)
{
    ResolvedFolder out;
    out.original = canonicalAsFarAsExists(folder.isEmpty() ? QDir::currentPath() : folder);
    out.path = out.original;

    QString dir = out.original;
    for (int climbed = 0; climbed < kWalkUpLimit && !dir.isEmpty(); ++climbed) {
        const QString dotGit = dir + (dir.endsWith(QLatin1Char('/')) ? QStringLiteral(".git")
                                                                     : QStringLiteral("/.git"));
        const QFileInfo info(dotGit);
        if (info.isDir()) {
            out.repoRoot = dir;
            out.supportsProjectRecall = !info.isSymLink();
            break;
        }
        if (info.isFile()) {
            const QString mainCheckout = mainCheckoutOfWorktree(dir, dotGit);
            if (mainCheckout.isEmpty()) {
                out.repoRoot = dir; // a submodule, or a .git file we don't trust: not mapped
                // A broken worktree pointer must not grant access based on the folder name.
                const auto line = firstLine(dotGit);
                if (!info.isSymLink() && line.startsWith("gitdir:") && !line.mid(7).trimmed().isEmpty()) {
                    const auto target = resolveAgainst(dir, line.mid(7).trimmed());
                    out.supportsProjectRecall = QFileInfo(target + "/HEAD").isFile() &&
                                                !QFileInfo::exists(target + "/commondir");
                }
            } else {
                out.repoRoot = nfc(mainCheckout);
                out.isWorktree = true;
                out.supportsProjectRecall = true;
                out.path = out.repoRoot + out.original.mid(dir.size());
            }
            break;
        }
        const qsizetype slash = dir.lastIndexOf(QLatin1Char('/'));
        if (slash < 0 || dir.size() <= 1)
            break;
        dir = slash == 0 ? QStringLiteral("/") : dir.left(slash);
    }

    if (!out.repoRoot.isEmpty()) {
        out.repoName = repoNameOf(out.repoRoot);
        out.supportsProjectRecall &= !out.repoName.isEmpty();
        if (out.supportsProjectRecall && (out.repoName == "frontend" || out.repoName == "backend") &&
            QFileInfo(out.repoRoot).fileName().compare(out.repoName, pathCaseSensitivity()) == 0)
            out.projectParent = pairedProject(QFileInfo(out.repoRoot).absolutePath());
    }
    return out;
}

bool Scopes::globMatches(const QString &pattern, const QString &path)
{
    if (!pattern.startsWith(QLatin1Char('/')) || !path.startsWith(QLatin1Char('/')))
        return false;
    return segmentsMatch(nfc(pattern).split(QLatin1Char('/'), Qt::SkipEmptyParts),
                         nfc(path).split(QLatin1Char('/'), Qt::SkipEmptyParts), pathCaseSensitivity());
}

ScopeDecision Scopes::evaluate(const QList<ScopeRule> &rules, const ResolvedFolder &folder,
                               const QString &homeDir)
{
    const QString home = canonicalAsFarAsExists(homeDir);

    struct Match
    {
        const ScopeRule *rule;
        Specificity specificity;
    };
    QList<Match> matches;
    for (const ScopeRule &rule : rules) {
        const ExpandedPattern expanded = expandPattern(rule, home);
        if (expanded.valid && globMatches(expanded.pattern, folder.path))
            matches << Match{&rule, expanded.specificity};
    }

    if (matches.isEmpty()) {
        ScopeDecision decision = ScopeDecision::fallback();
        decision.folder = folder;
        return decision;
    }

    QList<Entry> allows;
    QList<Entry> denies;
    Specificity top = matches.first().specificity;
    for (const Match &match : std::as_const(matches)) {
        addEntries(allows, match.rule->areasAllowed, match.specificity, folder.repoName);
        addEntries(denies, match.rule->areasDenied, match.specificity, folder.repoName);
        if (match.specificity > top)
            top = match.specificity;
    }

    ScopeDecision decision;
    decision.folder = folder;
    decision.allowPrivate = true;
    for (const Match &match : std::as_const(matches)) {
        decision.matchedRuleIds << match.rule->id;
        // Private needs the say-so of every one of the most specific rules.
        if (match.specificity == top && !match.rule->allowPrivate)
            decision.allowPrivate = false;
    }

    // An allow loses to a deny that covers it from a rule at least as specific. A deny loses to
    // an allow that covers it from a strictly more specific rule. What survives is read by
    // ScopeDecision::allows(): the deepest entry covering an area decides.
    for (const Entry &allow : std::as_const(allows)) {
        bool beaten = false;
        for (const Entry &deny : std::as_const(denies))
            beaten = beaten || (deny.specificity >= allow.specificity && under(allow.area, deny.area));
        if (!beaten)
            decision.allowedAreas << allow.area;
    }
    for (const Entry &deny : std::as_const(denies)) {
        bool beaten = false;
        for (const Entry &allow : std::as_const(allows))
            beaten = beaten || (allow.specificity > deny.specificity && under(deny.area, allow.area));
        if (!beaten)
            decision.deniedAreas << deny.area;
    }
    minimise(decision.allowedAreas, decision.deniedAreas);
    return decision;
}

static QString projectKey(const QString &root)
{
    return "repo-recall/" + QCryptographicHash::hash(root.toUtf8(), QCryptographicHash::Sha256).toHex();
}

static QString pairKey(const QString &parent)
{
    return "pair-sharing/" + QCryptographicHash::hash(parent.toUtf8(), QCryptographicHash::Sha256).toHex();
}

Outcome Scopes::setPairSharing(const QString &parent, bool enabled, const Actor &by)
{
    if (by.kind != ActorKind::User || !QDir::isAbsolutePath(parent))
        return invalid("Choose the folder containing the frontend and backend repositories.");
    const auto folder = resolve(parent);
    if (enabled && (!folder.repoRoot.isEmpty() || pairedProject(folder.original).isEmpty()))
        return invalid("Choose a non-repository folder containing frontend and backend Git checkouts.");
    return Store(m_db).setSetting(pairKey(folder.original), enabled ? folder.original : QStringLiteral("off"));
}

Outcome Scopes::setProjectRecall(const QString &root, bool enabled, const Actor &by)
{
    if (by.kind != ActorKind::User || !QDir::isAbsolutePath(root))
        return invalid("Choose a repository in Brain.");
    if (enabled) {
        // An exception can outlive its checkout. Removing it only restores the default.
        auto remove = m_db.prepare("DELETE FROM settings WHERE key=? AND (value='' OR value=?)");
        if (!remove.bind(1, projectKey(root)).bind(2, "off:" + root).run())
            return remove.outcome();
        return {};
    }
    auto decision = decide(root);
    if (!decision)
        return decision.outcome();
    if (decision->folder.repoRoot != root || !decision->folder.supportsProjectRecall ||
        !decision->matchedRuleIds.isEmpty())
        return invalid("Check the repository and its folder rules before changing recall.");
    return Store(m_db).setSetting(projectKey(root), "off:" + root);
}

Result<QStringList> Scopes::excludedProjects()
{
    QStringList roots;
    auto rows = m_db.prepare("SELECT substr(value,5) FROM settings WHERE key GLOB 'repo-recall/*' "
                             "AND value GLOB 'off:*' ORDER BY value");
    while (rows.next())
        roots << rows.text(0);
    if (rows.failed())
        return rows.outcome();
    return roots;
}

Result<QStringList> Scopes::excludedAreas()
{
    const auto roots = excludedProjects();
    if (!roots)
        return roots.outcome();
    QStringList areas;
    for (const auto &root : *roots) {
        // From the path alone: the checkout, or the sibling that makes it a pair, may be gone.
        const auto name = repoNameOf(root);
        if (name.isEmpty())
            continue;
        areas << "project/" + name;
        if (const auto parent = repoNameOf(QFileInfo(root).absolutePath());
            !parent.isEmpty() && (name == "frontend" || name == "backend"))
            areas << "project/" + parent + "/" + name;
    }
    // Earlier versions stored Stop sharing without the path. Since nothing says which project it
    // was, every project counts.
    auto legacy = m_db.prepare("SELECT 1 FROM settings WHERE key GLOB 'repo-recall/*' AND value='' LIMIT 1");
    if (legacy.next())
        areas << "project";
    if (legacy.failed())
        return legacy.outcome();
    return areas;
}

Result<ScopeDecision> Scopes::decide(const QString &folder)
{
    const Result<QList<ScopeRule>> all = rules();
    if (!all)
        return all.outcome();
    auto decision = evaluate(*all, resolve(folder), m_home);
    const auto &repo = decision.folder;
    if (!decision.matchedRuleIds.isEmpty())
        return decision;
    if (repo.supportsProjectRecall) {
        // Earlier versions stored the root for opt-in and an empty value for Stop sharing.
        // Only an absent setting inherits the new default.
        auto root = Store(m_db).setting(projectKey(repo.repoRoot), repo.repoRoot);
        if (!root)
            return root.outcome();
        if (*root != repo.repoRoot)
            return decision;
        decision.allowedAreas << ("project/" + repo.projectPath());
    }
    // Bind sharing to this checkout pair, never every directory with the same name.
    if (!repo.projectParent.isEmpty() || repo.repoRoot.isEmpty()) {
        const auto parent = repo.projectParent.isEmpty() ? repo.original : QFileInfo(repo.repoRoot).absolutePath();
        auto shared = Store(m_db).setting(pairKey(parent));
        if (!shared)
            return shared.outcome();
        if (*shared == parent && !parent.isEmpty()) {
            const auto project = repo.projectParent.isEmpty() ? pairedProject(parent) : repo.projectParent;
            if (!project.isEmpty())
                decision.allowedAreas << ("project/" + project + "/shared");
        }
    }
    return decision;
}

} // namespace brain
