#pragma once

#include "brain/database.h"
#include "brain/result.h"
#include "brain/types.h"

#include <QList>
#include <QString>
#include <QStringList>

namespace brain {

// One row of `scope_rules`: which areas the folders matching `pattern` may see.
struct ScopeRule
{
    qint64 id = 0;
    // A glob on the canonical folder path. `~` is the home folder, `*` matches inside one path
    // segment, `**` matches any number of segments. A trailing `/**` also matches the folder itself.
    QString pattern;
    // Areas, each possibly containing `<repo>` (the repository's folder name). `*` is every area.
    QStringList areasAllowed;
    QStringList areasDenied;
    bool allowPrivate = false;
    int priority = 0;
};

// A folder as the scope rules see it.
struct ResolvedFolder
{
    QString path;      // canonical; inside a linked git worktree, the same place in the main checkout
    QString original;  // canonical, before the worktree mapping
    QString repoRoot;  // the main checkout's folder, or empty outside a repository
    QString repoName;  // repoRoot's folder name as an area segment; may be empty
    bool isWorktree = false;
    bool supportsProjectRecall = false;
    // Paired component repositories share a map topic, never a default recall area.
    QString projectParent;
    QString projectPath() const { return projectParent.isEmpty() ? repoName : projectParent + "/" + repoName; }
};

// What a folder may see.
//
// An area is allowed when it is at or under an allowed area, unless a denied area lies between
// the two (at or under that allowed area, and at or above the area asked about). So with
// allowed {money} and denied {money/car}, money/car/loan is denied and money/house is allowed.
// A denied area *above* an allowed one does not block it: Scopes only leaves such a pair in a
// decision when a more specific rule re-allowed part of what a broader rule denied.
struct ScopeDecision
{
    QStringList allowedAreas; // "*" is every area
    QStringList deniedAreas;
    bool allowPrivate = false;

    // How the decision was reached; not used by allows().
    ResolvedFolder folder;
    QList<qint64> matchedRuleIds; // empty: no rule matched and the default applied

    // A default-constructed decision allows nothing.
    bool allows(const QString &area) const;
    bool allowsNothing() const { return allowedAreas.isEmpty(); }

    // Every area, private included. For the window and for user commands, never for an agent.
    static ScopeDecision everything();
    // Base access before decide() checks for automatic repository access.
    static ScopeDecision fallback();
};

// Which memories a folder may see: the rules, and how a folder is matched against them.
//
// The reads work on a read-only Database (this runs on every prompt). Nothing here starts a
// process: git worktrees are recognised by reading `.git` and `commondir` directly.
class Scopes
{
public:
    explicit Scopes(Database &db);

    // Tests point `~` somewhere harmless. Default: the user's home folder.
    void setHomeDir(const QString &home);
    QString homeDir() const { return m_home; }

    // ---- Rules.

    // In id order.
    Result<QList<ScopeRule>> rules();

    // Validates and stores a rule; `rule.id` is ignored. Only the user may change rules. A pattern
    // that already has a rule is Rejected/Duplicate with the existing rule's id as relatedId().
    Result<ScopeRule> addRule(const ScopeRule &rule, const Actor &by);
    Outcome removeRule(qint64 id, const Actor &by);

    // Normal project notes are automatic unless excluded. Folder rules always win.
    Outcome setProjectRecall(const QString &root, bool enabled, const Actor &by);
    Outcome setPairSharing(const QString &parent, bool enabled, const Actor &by);
    Result<QStringList> excludedProjects();
    // The areas those projects keep their notes in, also after a checkout was deleted.
    Result<QStringList> excludedAreas();

    // Rejects an area that notes should not be filed under because folders do not recall it. The
    // standard areas always pass, and so does whatever a rule allows by name. A rule that allows
    // every area (`*`) also passes the rest, except what looks like a misspelled standard area:
    // projects/x would load in that one folder and never in x.
    Outcome checkArea(const QString &area);

    // ---- Matching.

    // Canonical folder (symlinks resolved; a folder that does not exist is resolved as far as it
    // does). Inside a linked git worktree the result is the same place in the main checkout.
    static ResolvedFolder resolve(const QString &folder);

    // Applies the repository default and user exclusions when no folder rule matched.
    Result<ScopeDecision> decide(const QString &folder);

    // The decision for an already resolved folder. Pure apart from canonicalising the literal
    // start of each pattern, so that a pattern through a symlink matches the real path.
    //
    // All matching rules apply. Where they disagree about an area, the more specific rule wins:
    // longer literal prefix, then higher priority, then a pattern without wildcards. At equal
    // specificity a deny beats an allow. Private memories are allowed only if every one of the
    // most specific matching rules allows them. No matching rule: ScopeDecision::fallback().
    static ScopeDecision evaluate(const QList<ScopeRule> &rules, const ResolvedFolder &folder,
                                  const QString &homeDir);

    // True when `pattern` matches the canonical `path`. Both absolute; `~` already expanded.
    static bool globMatches(const QString &pattern, const QString &path);

    // Folder names compare without regard to case on macOS and Windows, as their file systems do.
    static Qt::CaseSensitivity pathCaseSensitivity();

private:
    Database &m_db;
    QString m_home;
};

} // namespace brain
