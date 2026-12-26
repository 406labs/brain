// Scopes: which areas a folder may see.
#include "testsupport.h"

#include <brain/scopes.h>
#include <brain/reconcile.h>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>

using namespace brain;

namespace {

ScopeRule rule(qint64 id, const QString &pattern, const QStringList &allowed, const QStringList &denied = {},
               bool allowPrivate = false, int priority = 0)
{
    ScopeRule r;
    r.id = id;
    r.pattern = pattern;
    r.areasAllowed = allowed;
    r.areasDenied = denied;
    r.allowPrivate = allowPrivate;
    r.priority = priority;
    return r;
}

bool writeFile(const QString &path, const QString &content)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    file.write(content.toUtf8());
    return true;
}

QString canonical(const QString &path)
{
    return QFileInfo(path).canonicalFilePath();
}

// Builds by hand what `git worktree add` leaves on disk.
//   <main>/.git/worktrees/<name>/commondir   "../.."
//   <main>/.git/worktrees/<name>/gitdir      "<worktree>/.git"
//   <worktree>/.git                          "gitdir: <main>/.git/worktrees/<name>"
bool makeWorktree(const QString &main, const QString &worktree, const QString &name, bool relative = false)
{
    const QString gitDir = main + QStringLiteral("/.git/worktrees/") + name;
    if (!QDir().mkpath(gitDir) || !QDir().mkpath(worktree))
        return false;
    const QString forward = relative ? QDir(worktree).relativeFilePath(gitDir) : gitDir;
    const QString back = relative ? QDir(gitDir).relativeFilePath(worktree + QStringLiteral("/.git"))
                                  : worktree + QStringLiteral("/.git");
    return writeFile(gitDir + QStringLiteral("/commondir"), QStringLiteral("../..\n"))
           && writeFile(gitDir + QStringLiteral("/gitdir"), back + QLatin1Char('\n'))
           && writeFile(gitDir + QStringLiteral("/HEAD"), QStringLiteral("ref: refs/heads/x\n"))
           && writeFile(worktree + QStringLiteral("/.git"), QStringLiteral("gitdir: ") + forward + QLatin1Char('\n'));
}

} // namespace

class ScopesTest : public QObject
{
    Q_OBJECT

private slots:
    void usableAreas_data();
    void usableAreas();
    void init();
    void cleanup();

    void globs_data();
    void globs();
    void globsFollowTheFileSystemsCase();
    void decisionAllows();
    void aFreshDatabaseHasOnlyTheHomeRule();
    void unknownFolderGetsTheDefault();
    void rulesAreStoredListedAndRemoved();
    void rulesAreValidated_data();
    void rulesAreValidated();
    void onlyTheUserChangesRules();
    void readOnlyDatabaseCanDecide();
    void allMatchingRulesApply();
    void areasInheritFromTheirParents();
    void denyWinsAtTheSameSpecificity();
    void denyWinsOverABroaderAllow();
    void aMoreSpecificAllowBeatsABroaderDeny();
    void aMoreSpecificAllowOfPartOfADeniedArea();
    void longerPrefixBeatsPriority();
    void priorityBreaksTiesBetweenEqualPrefixes();
    void privateNeedsTheMostSpecificRule();
    void theHomeRuleDoesNotReachSubfolders();
    void repoPlaceholder();
    void automaticProjectAccess();
    void componentRepositories();
    void worktreeMapsToTheMainCheckout_data();
    void worktreeMapsToTheMainCheckout();
    void worktreeOfABareRepository();
    void forgedWorktreeFilesAreNotTrusted();
    void submoduleIsItsOwnRepository();
    void realGitWorktree();
    void symlinksAreResolved();
    void foldersThatDoNotExist();
    void decisionsAreMinimal();

private:
    QString mkdir(const QString &relative)
    {
        const QString path = t->env.root() + QStringLiteral("/home/") + relative;
        QDir().mkpath(path);
        return canonical(path); // empty if the folder could not be made, which fails the test

    }
    ScopeDecision decide(const QList<ScopeRule> &rules, const QString &folder)
    {
        return Scopes::evaluate(rules, Scopes::resolve(folder), home);
    }

    std::unique_ptr<TestStore> t;
    QString home; // a pretend home folder inside the temporary directory
};

void ScopesTest::init()
{
    t = std::make_unique<TestStore>();
    VERIFY_OK(t->opened);
    QVERIFY(QDir().mkpath(t->env.root() + QStringLiteral("/home")));
    home = canonical(t->env.root() + QStringLiteral("/home"));
    QVERIFY(!home.isEmpty());
}

void ScopesTest::cleanup()
{
    t.reset();
}

void ScopesTest::globs_data()
{
    QTest::addColumn<QString>("pattern");
    QTest::addColumn<QString>("path");
    QTest::addColumn<bool>("matches");

    QTest::newRow("exact") << "/a/b" << "/a/b" << true;
    QTest::newRow("exact, not below") << "/a/b" << "/a/b/c" << false;
    QTest::newRow("exact, not above") << "/a/b" << "/a" << false;
    QTest::newRow("exact, not a longer name") << "/a/b" << "/a/bc" << false;
    QTest::newRow("star is one segment") << "/a/*" << "/a/b" << true;
    QTest::newRow("star does not cross a slash") << "/a/*" << "/a/b/c" << false;
    QTest::newRow("star needs a segment") << "/a/*" << "/a" << false;
    QTest::newRow("star inside a name") << "/a/b*d" << "/a/bcd" << true;
    QTest::newRow("star inside a name, empty") << "/a/b*d" << "/a/bd" << true;
    QTest::newRow("star inside a name, no") << "/a/b*d" << "/a/bcx" << false;
    QTest::newRow("two stars in a name") << "/a/*x*" << "/a/1x2" << true;
    QTest::newRow("prefix star") << "/a/b*" << "/a/b" << true;
    QTest::newRow("prefix star, other name") << "/a/b*" << "/a/cb" << false;
    QTest::newRow("globstar: the folder itself") << "/a/**" << "/a" << true;
    QTest::newRow("globstar: a child") << "/a/**" << "/a/b" << true;
    QTest::newRow("globstar: deep") << "/a/**" << "/a/b/c/d" << true;
    QTest::newRow("globstar: not a sibling") << "/a/**" << "/ab" << false;
    QTest::newRow("globstar: not the parent") << "/a/b/**" << "/a" << false;
    QTest::newRow("globstar in the middle, zero") << "/a/**/z" << "/a/z" << true;
    QTest::newRow("globstar in the middle, many") << "/a/**/z" << "/a/b/c/z" << true;
    QTest::newRow("globstar in the middle, no end") << "/a/**/z" << "/a/b/c" << false;
    QTest::newRow("globstar then star") << "/a/**/*.d" << "/a/b/c.d" << true;
    QTest::newRow("everything") << "/**" << "/x/y" << true;
    QTest::newRow("everything, root") << "/**" << "/" << true;
    QTest::newRow("regex characters are literal") << "/a/b[1].(x)+" << "/a/b[1].(x)+" << true;
    QTest::newRow("a dot is a dot") << "/a/b.c" << "/a/bxc" << false;
    QTest::newRow("question mark is literal") << "/a/b?" << "/a/bc" << false;
    QTest::newRow("spaces and accents") << "/a/Mis Cosas/pólizas/**" << "/a/Mis Cosas/pólizas/2026" << true;
    // The same name composed (NFC) and decomposed (NFD), as older Mac file systems store it.
    QTest::newRow("unicode composition") << QStringLiteral("/a/p\u00F3liza") << QStringLiteral("/a/po\u0301liza") << true;
    QTest::newRow("relative pattern") << "a/b" << "/a/b" << false;
    QTest::newRow("relative path") << "/a/b" << "a/b" << false;
    QTest::newRow("trailing slashes") << "/a/b/" << "/a/b" << true;
}

void ScopesTest::globs()
{
    QFETCH(QString, pattern);
    QFETCH(QString, path);
    QFETCH(bool, matches);
    QCOMPARE(Scopes::globMatches(pattern, path), matches);
}

void ScopesTest::globsFollowTheFileSystemsCase()
{
    const bool insensitive = Scopes::pathCaseSensitivity() == Qt::CaseInsensitive;
    QCOMPARE(Scopes::globMatches(QStringLiteral("/Users/x/Developer/**"), QStringLiteral("/users/X/developer/app")),
             insensitive);
#ifdef Q_OS_MACOS
    QVERIFY(insensitive);
    // A deny rule typed in the wrong case must still apply to the folder.
    const QString folder = mkdir(QStringLiteral("Clients/Acme"));
    const QList<ScopeRule> rules{
        rule(1, QStringLiteral("~/**"), {QStringLiteral("*")}),
        rule(2, QStringLiteral("~/clients/acme/**"), {}, {QStringLiteral("work")}),
    };
    QVERIFY(!decide(rules, folder).allows(QStringLiteral("work/x")));
    QVERIFY(decide(rules, folder).allows(QStringLiteral("prefs")));
#endif
}

void ScopesTest::decisionAllows()
{
    const ScopeDecision none;
    QVERIFY(none.allowsNothing());
    QVERIFY(!none.allows(QStringLiteral("prefs")));
    QVERIFY(!none.allowPrivate);

    const ScopeDecision all = ScopeDecision::everything();
    QVERIFY(all.allows(QStringLiteral("prefs")));
    QVERIFY(all.allows(QStringLiteral("health/dentist")));
    QVERIFY(all.allowPrivate);
    QVERIFY(!all.allows(QString()));
    QVERIFY(!all.allows(QStringLiteral("../etc")));
    QVERIFY(!all.allows(QStringLiteral("*")));

    const ScopeDecision fallback = ScopeDecision::fallback();
    QVERIFY(fallback.allows(QStringLiteral("prefs")));
    QVERIFY(fallback.allows(QStringLiteral("general/misc")));
    QVERIFY(!fallback.allows(QStringLiteral("work")));
    QVERIFY(!fallback.allows(QStringLiteral("prefsx")));
    QVERIFY(!fallback.allowPrivate);

    ScopeDecision carved;
    carved.allowedAreas = QStringList{QStringLiteral("money"), QStringLiteral("work")};
    carved.deniedAreas = QStringList{QStringLiteral("money/car")};
    QVERIFY(carved.allows(QStringLiteral("money")));
    QVERIFY(carved.allows(QStringLiteral("money/house")));
    QVERIFY(!carved.allows(QStringLiteral("money/car")));
    QVERIFY(!carved.allows(QStringLiteral("money/car/loan")));
    QVERIFY(carved.allows(QStringLiteral("money/cars"))); // a different area, not under money/car
    QVERIFY(carved.allows(QStringLiteral("work/x")));
    QVERIFY(!carved.allows(QStringLiteral("moneybox")));

    // The same area allowed and denied: denied.
    ScopeDecision tie;
    tie.allowedAreas = QStringList{QStringLiteral("money")};
    tie.deniedAreas = QStringList{QStringLiteral("money")};
    QVERIFY(!tie.allows(QStringLiteral("money")));
    QVERIFY(!tie.allows(QStringLiteral("money/car")));

    ScopeDecision denyAll;
    denyAll.allowedAreas = QStringList{QStringLiteral("*")};
    denyAll.deniedAreas = QStringList{QStringLiteral("*")};
    QVERIFY(!denyAll.allows(QStringLiteral("prefs")));
}

void ScopesTest::aFreshDatabaseHasOnlyTheHomeRule()
{
    Scopes scopes(t->db);
    scopes.setHomeDir(home);

    const auto rules = scopes.rules();
    VERIFY_OK(rules);
    QCOMPARE(rules->size(), 1);
    QCOMPARE(rules->first().pattern, QStringLiteral("~"));
    QCOMPARE(rules->first().areasAllowed, QStringList{QStringLiteral("*")});
    QVERIFY(rules->first().areasDenied.isEmpty());
    QVERIFY(rules->first().allowPrivate);

    const auto atHome = scopes.decide(home);
    VERIFY_OK(atHome);
    QCOMPARE(atHome->allowedAreas, QStringList{QStringLiteral("*")});
    QVERIFY(atHome->deniedAreas.isEmpty());
    QVERIFY(atHome->allowPrivate);
    QVERIFY(atHome->allows(QStringLiteral("health")));
    QCOMPARE(atHome->matchedRuleIds, QList<qint64>{rules->first().id});

    // The home folder itself, not what is inside it.
    const auto below = scopes.decide(mkdir(QStringLiteral("Developer/app")));
    VERIFY_OK(below);
    QVERIFY(below->matchedRuleIds.isEmpty());
    QVERIFY(!below->allowPrivate);
    QVERIFY(!below->allows(QStringLiteral("health")));
    QVERIFY(below->allows(QStringLiteral("prefs")));

    // Reopening does not seed the rule again.
    t->db.close();
    VERIFY_OK(t->db.open(t->env.databasePath()));
    QCOMPARE(scopes.rules()->size(), 1);
}

void ScopesTest::unknownFolderGetsTheDefault()
{
    const QString folder = mkdir(QStringLiteral("somewhere/else"));
    const QList<ScopeRule> rules{rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("work")}, {}, true)};

    const ScopeDecision decision = decide(rules, folder);
    QCOMPARE(decision.allowedAreas, QStringList({QStringLiteral("general"), QStringLiteral("prefs")}));
    QVERIFY(decision.deniedAreas.isEmpty());
    QVERIFY(!decision.allowPrivate);
    QVERIFY(decision.matchedRuleIds.isEmpty());
    QCOMPARE(decision.folder.path, folder);

    // No rules at all, and a folder outside the home folder.
    QCOMPARE(decide({}, folder).allowedAreas, ScopeDecision::fallback().allowedAreas);
    QCOMPARE(decide(rules, QStringLiteral("/")).allowedAreas, ScopeDecision::fallback().allowedAreas);

    // A rule that matches replaces the default; it does not add to it.
    const ScopeDecision matched = decide(rules, mkdir(QStringLiteral("Developer/x")));
    QCOMPARE(matched.allowedAreas, QStringList{QStringLiteral("work")});
    QVERIFY(!matched.allows(QStringLiteral("prefs")));
}

void ScopesTest::rulesAreStoredListedAndRemoved()
{
    Scopes scopes(t->db);
    scopes.setHomeDir(home);

    ScopeRule draft = rule(0, QStringLiteral("  ~/Developer//work/selector/**/ "),
                           {QStringLiteral("Work/Selector, project/<repo>"), QStringLiteral("prefs"), QStringLiteral("prefs")},
                           {QStringLiteral("work/selector/secret")}, true, 7);
    const auto added = scopes.addRule(draft, theUser());
    VERIFY_OK(added);
    QVERIFY(added->id > 0);
    QCOMPARE(added->pattern, QStringLiteral("~/Developer/work/selector/**"));
    QCOMPARE(added->areasAllowed,
             QStringList({QStringLiteral("work/selector"), QStringLiteral("project/<repo>"), QStringLiteral("prefs")}));
    QCOMPARE(added->areasDenied, QStringList{QStringLiteral("work/selector/secret")});
    QVERIFY(added->allowPrivate);
    QCOMPARE(added->priority, 7);

    const auto listed = scopes.rules();
    VERIFY_OK(listed);
    QCOMPARE(listed->size(), 2);
    const ScopeRule &stored = listed->last();
    QCOMPARE(stored.id, added->id);
    QCOMPARE(stored.pattern, added->pattern);
    QCOMPARE(stored.areasAllowed, added->areasAllowed);
    QCOMPARE(stored.areasDenied, added->areasDenied);
    QCOMPARE(stored.allowPrivate, true);
    QCOMPARE(stored.priority, 7);

    // The same pattern again, however it is written.
    const auto again = scopes.addRule(rule(0, QStringLiteral("~/Developer/work/selector/**"), {QStringLiteral("prefs")}), theUser());
    QCOMPARE(again.code(), ResultCode::Rejected);
    QCOMPARE(again.rejectReason(), RejectReason::Duplicate);
    QCOMPARE(again.relatedId(), QString::number(added->id));
    QCOMPARE(scopes.rules()->size(), 2);

    // A rule that grants nothing is allowed: it switches the default off for that folder.
    const auto nothing = scopes.addRule(rule(0, QStringLiteral("/srv/untrusted/**"), {}), theUser());
    VERIFY_OK(nothing);
    QVERIFY(nothing->areasAllowed.isEmpty());

    VERIFY_OK(scopes.removeRule(added->id, theUser()));
    QCOMPARE(scopes.rules()->size(), 2);
    QCOMPARE(scopes.removeRule(added->id, theUser()).code(), ResultCode::NotFound);
    QCOMPARE(scopes.removeRule(424242, theUser()).code(), ResultCode::NotFound);

    // The seeded rule can go too.
    VERIFY_OK(scopes.removeRule(scopes.rules()->first().id, theUser()));
    const auto atHome = scopes.decide(home);
    VERIFY_OK(atHome);
    QVERIFY(!atHome->allowPrivate);
    QVERIFY(!atHome->allows(QStringLiteral("health")));
}

void ScopesTest::rulesAreValidated_data()
{
    QTest::addColumn<QString>("pattern");
    QTest::addColumn<QString>("allowed");
    QTest::addColumn<QString>("denied");
    QTest::addColumn<int>("priority");

    QTest::newRow("empty pattern") << "  " << "prefs" << "" << 0;
    QTest::newRow("relative pattern") << "Developer/**" << "prefs" << "" << 0;
    QTest::newRow("tilde user") << "~carlos/x" << "prefs" << "" << 0;
    QTest::newRow("dot dot") << "~/a/../b" << "prefs" << "" << 0;
    QTest::newRow("control character") << QStringLiteral("~/a\nb") << "prefs" << "" << 0;
    QTest::newRow("too long") << QStringLiteral("/") + QString(1001, QLatin1Char('a')) << "prefs" << "" << 0;
    QTest::newRow("bad allowed area") << "~/a" << "prefs, ../x" << "" << 0;
    QTest::newRow("bad denied area") << "~/a" << "prefs" << "no spaces allowed" << 0;
    QTest::newRow("star inside an area") << "~/a" << "work/*" << "" << 0;
    QTest::newRow("priority out of range") << "~/a" << "prefs" << "" << 5000;
}

void ScopesTest::rulesAreValidated()
{
    QFETCH(QString, pattern);
    QFETCH(QString, allowed);
    QFETCH(QString, denied);
    QFETCH(int, priority);

    Scopes scopes(t->db);
    const auto added = scopes.addRule(rule(0, pattern, {allowed}, {denied}, false, priority), theUser());
    QCOMPARE(added.code(), ResultCode::Rejected);
    QCOMPARE(added.rejectReason(), RejectReason::Validation);
    QVERIFY(!added.message().isEmpty());
    QVERIFY(!added.message().contains(QLatin1Char('\n')));
    QCOMPARE(scopes.rules()->size(), 1);
}

void ScopesTest::onlyTheUserChangesRules()
{
    Scopes scopes(t->db);
    const qint64 homeRule = scopes.rules()->first().id;

    for (const Actor &actor : {claude(), Actor::forImport()}) {
        const auto added = scopes.addRule(rule(0, QStringLiteral("/**"), {QStringLiteral("*")}, {}, true), actor);
        QCOMPARE(added.code(), ResultCode::Rejected);
        QCOMPARE(added.rejectReason(), RejectReason::NotAllowed);
        const Outcome removed = scopes.removeRule(homeRule, actor);
        QCOMPARE(removed.code(), ResultCode::Rejected);
        QCOMPARE(removed.rejectReason(), RejectReason::NotAllowed);
    }
    QCOMPARE(scopes.rules()->size(), 1);
}

void ScopesTest::readOnlyDatabaseCanDecide()
{
    const QString folder = mkdir(QStringLiteral("Developer/work"));
    {
        Scopes scopes(t->db);
        VERIFY_OK(scopes.addRule(rule(0, QStringLiteral("~/Developer/**"), {QStringLiteral("work")}), theUser()));
    }

    Database readOnly;
    Database::Options options;
    options.mode = Database::Mode::ReadOnly;
    VERIFY_OK(readOnly.open(t->env.databasePath(), options));
    Scopes scopes(readOnly);
    scopes.setHomeDir(home);

    QCOMPARE(scopes.rules()->size(), 2);
    const auto decision = scopes.decide(folder);
    VERIFY_OK(decision);
    QCOMPARE(decision->allowedAreas, QStringList{QStringLiteral("work")});

    QCOMPARE(scopes.addRule(rule(0, QStringLiteral("~/x"), {QStringLiteral("prefs")}), theUser()).code(), ResultCode::Error);
    QCOMPARE(scopes.removeRule(1, theUser()).code(), ResultCode::Error);
    QCOMPARE(scopes.rules()->size(), 2);
}

void ScopesTest::allMatchingRulesApply()
{
    const QString folder = mkdir(QStringLiteral("Developer/work/selector/src"));
    const QList<ScopeRule> rules{
        rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("prefs"), QStringLiteral("general")}),
        rule(2, QStringLiteral("~/Developer/work/**"), {QStringLiteral("work")}),
        rule(3, QStringLiteral("~/Developer/work/selector/**"), {QStringLiteral("people/team")}, {QStringLiteral("work/other-client")}),
        rule(4, QStringLiteral("~/Music/**"), {QStringLiteral("music")}),
    };

    const ScopeDecision decision = decide(rules, folder);
    QCOMPARE(decision.matchedRuleIds, (QList<qint64>{1, 2, 3}));
    QCOMPARE(decision.allowedAreas,
             QStringList({QStringLiteral("general"), QStringLiteral("people/team"), QStringLiteral("prefs"),
                          QStringLiteral("work")}));
    QCOMPARE(decision.deniedAreas, QStringList{QStringLiteral("work/other-client")});
    QVERIFY(decision.allows(QStringLiteral("work/selector")));
    QVERIFY(!decision.allows(QStringLiteral("work/other-client/notes")));
    QVERIFY(!decision.allows(QStringLiteral("music")));
}

void ScopesTest::areasInheritFromTheirParents()
{
    const QString folder = mkdir(QStringLiteral("Developer/app"));
    const QList<ScopeRule> rules{rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("money")}, {QStringLiteral("money/car")})};

    const ScopeDecision decision = decide(rules, folder);
    QVERIFY(decision.allows(QStringLiteral("money")));
    QVERIFY(decision.allows(QStringLiteral("money/house/mortgage")));
    QVERIFY(!decision.allows(QStringLiteral("money/car")));
    QVERIFY(!decision.allows(QStringLiteral("money/car/insurance")));
    QVERIFY(!decision.allows(QStringLiteral("moneybox")));
}

void ScopesTest::denyWinsAtTheSameSpecificity()
{
    const QString folder = mkdir(QStringLiteral("Developer/proj/a"));

    // One rule that both allows and denies.
    QVERIFY(!decide({rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("money")}, {QStringLiteral("money")})}, folder)
                 .allows(QStringLiteral("money")));
    // An allow below a deny in the same rule: the deny covers it.
    const ScopeDecision nested =
        decide({rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("money/car"), QStringLiteral("prefs")}, {QStringLiteral("money")})}, folder);
    QVERIFY(!nested.allows(QStringLiteral("money/car")));
    QVERIFY(nested.allows(QStringLiteral("prefs")));

    // Two rules with the same literal prefix and priority, in either order.
    const ScopeRule allow = rule(1, QStringLiteral("~/Developer/proj/**"), {QStringLiteral("money")});
    const ScopeRule deny = rule(2, QStringLiteral("~/Developer/proj/*"), {}, {QStringLiteral("money")});
    QVERIFY(!decide({allow, deny}, folder).allows(QStringLiteral("money")));
    QVERIFY(!decide({deny, allow}, folder).allows(QStringLiteral("money/x")));

    // Denying everything.
    const ScopeDecision nothing =
        decide({rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("*")}, {QStringLiteral("*")})}, folder);
    QVERIFY(!nothing.allows(QStringLiteral("prefs")));
    QVERIFY(nothing.allowsNothing());
}

void ScopesTest::denyWinsOverABroaderAllow()
{
    const QString work = mkdir(QStringLiteral("Developer/work/app"));
    const QString other = mkdir(QStringLiteral("Developer/play"));
    const QList<ScopeRule> rules{
        rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("money"), QStringLiteral("prefs")}),
        rule(2, QStringLiteral("~/Developer/work/**"), {}, {QStringLiteral("money")}),
    };

    QVERIFY(!decide(rules, work).allows(QStringLiteral("money")));
    QVERIFY(!decide(rules, work).allows(QStringLiteral("money/car")));
    QVERIFY(decide(rules, work).allows(QStringLiteral("prefs")));
    QVERIFY(decide(rules, other).allows(QStringLiteral("money/car")));

    // The specific deny also covers a narrower area the broad rule allowed.
    const QList<ScopeRule> narrower{
        rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("money/car")}),
        rule(2, QStringLiteral("~/Developer/work/**"), {}, {QStringLiteral("money")}),
    };
    QVERIFY(!decide(narrower, work).allows(QStringLiteral("money/car")));
    QVERIFY(decide(narrower, other).allows(QStringLiteral("money/car")));

    // And "deny everything here" beats whatever broader rules allow.
    const QList<ScopeRule> blocked{
        rule(1, QStringLiteral("~/**"), {QStringLiteral("*")}, {}, true),
        rule(2, QStringLiteral("~/Developer/work/**"), {}, {QStringLiteral("*")}),
    };
    QVERIFY(decide(blocked, work).allowsNothing());
    QVERIFY(!decide(blocked, work).allowPrivate);
    QVERIFY(decide(blocked, other).allows(QStringLiteral("anything")));
}

void ScopesTest::aMoreSpecificAllowBeatsABroaderDeny()
{
    const QString finance = mkdir(QStringLiteral("Developer/finance/app"));
    const QString other = mkdir(QStringLiteral("Developer/other"));
    const QList<ScopeRule> rules{
        rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("*")}, {QStringLiteral("money")}),
        rule(2, QStringLiteral("~/Developer/finance/**"), {QStringLiteral("money")}),
    };

    QVERIFY(decide(rules, finance).allows(QStringLiteral("money")));
    QVERIFY(decide(rules, finance).allows(QStringLiteral("money/car")));
    QVERIFY(decide(rules, finance).allows(QStringLiteral("work")));
    QVERIFY(!decide(rules, other).allows(QStringLiteral("money")));
    QVERIFY(!decide(rules, other).allows(QStringLiteral("money/car")));
    QVERIFY(decide(rules, other).allows(QStringLiteral("work")));

    // The broad rule denied only a part: the specific allow of the whole covers that part too.
    const QList<ScopeRule> part{
        rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("prefs")}, {QStringLiteral("money/car")}),
        rule(2, QStringLiteral("~/Developer/finance/**"), {QStringLiteral("money")}),
    };
    QVERIFY(decide(part, finance).allows(QStringLiteral("money/car/loan")));
    QVERIFY(!decide(part, other).allows(QStringLiteral("money")));
}

void ScopesTest::aMoreSpecificAllowOfPartOfADeniedArea()
{
    const QString taxes = mkdir(QStringLiteral("Developer/taxes"));
    const QList<ScopeRule> rules{
        rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("*")}, {QStringLiteral("money")}),
        rule(2, QStringLiteral("~/Developer/taxes/**"), {QStringLiteral("money/taxes")}),
        rule(3, QStringLiteral("~/Developer/taxes/**"), {}, {QStringLiteral("money/taxes/2019")}),
    };

    const ScopeDecision decision = decide(rules, taxes);
    QCOMPARE(decision.allowedAreas, QStringList({QStringLiteral("*"), QStringLiteral("money/taxes")}));
    QCOMPARE(decision.deniedAreas, QStringList({QStringLiteral("money"), QStringLiteral("money/taxes/2019")}));
    QVERIFY(decision.allows(QStringLiteral("money/taxes")));
    QVERIFY(decision.allows(QStringLiteral("money/taxes/2026")));
    QVERIFY(!decision.allows(QStringLiteral("money/taxes/2019")));
    QVERIFY(!decision.allows(QStringLiteral("money/taxes/2019/q1")));
    QVERIFY(!decision.allows(QStringLiteral("money")));
    QVERIFY(!decision.allows(QStringLiteral("money/car")));
    QVERIFY(decision.allows(QStringLiteral("work")));
}

void ScopesTest::longerPrefixBeatsPriority()
{
    const QString folder = mkdir(QStringLiteral("Developer/work/app"));
    const QList<ScopeRule> rules{
        rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("money")}, {}, true, 100),
        rule(2, QStringLiteral("~/Developer/work/**"), {}, {QStringLiteral("money")}, false, -100),
    };
    QVERIFY(!decide(rules, folder).allows(QStringLiteral("money")));
    QVERIFY(!decide(rules, folder).allowPrivate);

    // A partly literal name counts as far as it is literal: ~/Developer/wo* is more specific than
    // ~/Developer/**, less than ~/Developer/work/**.
    const QList<ScopeRule> partial{
        rule(1, QStringLiteral("~/Developer/**"), {}, {QStringLiteral("money")}),
        rule(2, QStringLiteral("~/Developer/wo*/**"), {QStringLiteral("money")}),
    };
    QVERIFY(decide(partial, folder).allows(QStringLiteral("money")));
    const QList<ScopeRule> partialBelow{
        rule(1, QStringLiteral("~/Developer/work/**"), {}, {QStringLiteral("money")}),
        rule(2, QStringLiteral("~/Developer/wo*/**"), {QStringLiteral("money")}),
    };
    QVERIFY(!decide(partialBelow, folder).allows(QStringLiteral("money")));
}

void ScopesTest::priorityBreaksTiesBetweenEqualPrefixes()
{
    const QString folder = mkdir(QStringLiteral("Developer/proj/a"));
    const ScopeRule deny = rule(1, QStringLiteral("~/Developer/proj/*"), {}, {QStringLiteral("money")}, false, 0);

    QVERIFY(decide({deny, rule(2, QStringLiteral("~/Developer/proj/**"), {QStringLiteral("money")}, {}, false, 5)}, folder)
                .allows(QStringLiteral("money")));
    QVERIFY(!decide({deny, rule(2, QStringLiteral("~/Developer/proj/**"), {QStringLiteral("money")}, {}, false, 0)}, folder)
                 .allows(QStringLiteral("money")));
    QVERIFY(!decide({deny, rule(2, QStringLiteral("~/Developer/proj/**"), {QStringLiteral("money")}, {}, false, -1)}, folder)
                 .allows(QStringLiteral("money")));
}

void ScopesTest::privateNeedsTheMostSpecificRule()
{
    const QString work = mkdir(QStringLiteral("Developer/work"));
    const QString play = mkdir(QStringLiteral("Developer/play"));
    const QList<ScopeRule> rules{
        rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("*")}, {}, true),
        rule(2, QStringLiteral("~/Developer/work/**"), {QStringLiteral("work")}, {}, false),
    };
    QVERIFY(decide(rules, play).allowPrivate);
    QVERIFY(!decide(rules, work).allowPrivate);

    // The other way round: a personal folder inside a tree that is not.
    const QList<ScopeRule> personal{
        rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("*")}, {}, false),
        rule(2, QStringLiteral("~/Developer/play/**"), {}, {}, true),
    };
    QVERIFY(decide(personal, play).allowPrivate);
    QVERIFY(!decide(personal, work).allowPrivate);

    // Equally specific rules must agree.
    const QString proj = mkdir(QStringLiteral("Developer/proj/a"));
    const QList<ScopeRule> tie{
        rule(1, QStringLiteral("~/Developer/proj/**"), {QStringLiteral("*")}, {}, true),
        rule(2, QStringLiteral("~/Developer/proj/*"), {QStringLiteral("prefs")}, {}, false),
    };
    QVERIFY(!decide(tie, proj).allowPrivate);
}

void ScopesTest::theHomeRuleDoesNotReachSubfolders()
{
    const QString sub = mkdir(QStringLiteral("Documents"));
    const ScopeRule seeded = rule(1, QStringLiteral("~"), {QStringLiteral("*")}, {}, true);

    QVERIFY(decide({seeded}, home).allows(QStringLiteral("health")));
    QVERIFY(decide({seeded}, home).allowPrivate);
    QVERIFY(decide({seeded}, sub).matchedRuleIds.isEmpty());

    // With a rule for everything under the home folder as well, the home folder keeps its own:
    // a pattern without wildcards is the more specific of two with the same literal start.
    const QList<ScopeRule> both{seeded, rule(2, QStringLiteral("~/**"), {QStringLiteral("prefs")}, {QStringLiteral("health")}, false)};
    QVERIFY(decide(both, home).allows(QStringLiteral("health")));
    QVERIFY(decide(both, home).allowPrivate);
    QCOMPARE(decide(both, sub).allowedAreas, QStringList{QStringLiteral("prefs")});
    QVERIFY(!decide(both, sub).allowPrivate);
}

void ScopesTest::repoPlaceholder()
{
    const QString repo = mkdir(QStringLiteral("Developer/My Repo"));
    QVERIFY(QDir().mkpath(repo + QStringLiteral("/.git")));
    const QString inside = mkdir(QStringLiteral("Developer/My Repo/src/deep"));
    const QString loose = mkdir(QStringLiteral("Developer/notes"));

    const QList<ScopeRule> rules{
        rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("project/<repo>"), QStringLiteral("prefs")},
             {QStringLiteral("project/<repo>/private")}),
    };

    for (const QString &folder : {repo, inside}) {
        const ScopeDecision decision = decide(rules, folder);
        QCOMPARE(decision.folder.repoRoot, repo);
        QCOMPARE(decision.folder.repoName, QStringLiteral("my-repo"));
        QVERIFY(!decision.folder.isWorktree);
        QCOMPARE(decision.allowedAreas, QStringList({QStringLiteral("prefs"), QStringLiteral("project/my-repo")}));
        QCOMPARE(decision.deniedAreas, QStringList{QStringLiteral("project/my-repo/private")});
        QVERIFY(decision.allows(QStringLiteral("project/my-repo/decisions")));
        QVERIFY(!decision.allows(QStringLiteral("project/other")));
    }

    // Outside a repository the placeholder names nothing.
    const ScopeDecision outside = decide(rules, loose);
    QVERIFY(outside.folder.repoRoot.isEmpty());
    QCOMPARE(outside.allowedAreas, QStringList{QStringLiteral("prefs")});
    QVERIFY(outside.deniedAreas.isEmpty());

    // Names that are not area segments as they stand.
    const QString dotted = mkdir(QStringLiteral("Developer/.dotfiles"));
    QVERIFY(QDir().mkpath(dotted + QStringLiteral("/.git")));
    QCOMPARE(Scopes::resolve(dotted).repoName, QStringLiteral("dotfiles"));
    const QString accented = mkdir(QStringLiteral("Developer/Pólizas 2026!"));
    QVERIFY(QDir().mkpath(accented + QStringLiteral("/.git")));
    QCOMPARE(Scopes::resolve(accented).repoName, QStringLiteral("p-lizas-2026"));
    const QString symbols = mkdir(QStringLiteral("Developer/+++"));
    QVERIFY(QDir().mkpath(symbols + QStringLiteral("/.git")));
    QVERIFY(Scopes::resolve(symbols).repoName.isEmpty());
    QCOMPARE(decide(rules, symbols).allowedAreas, QStringList{QStringLiteral("prefs")});
}

void ScopesTest::componentRepositories()
{
    Scopes scopes(t->db);
    const auto parent = mkdir("Developer/work/client/orchard-app");
    const auto front = parent + "/frontend", back = parent + "/backend";
    const auto encoded = QString(front).replace('/', '-');
    QVERIFY(QDir().mkpath(front + "/.git"));
    QCOMPARE(importProjectName(encoded, home), "frontend");
    QCOMPARE(Scopes::resolve(front).projectPath(), "frontend");
    QVERIFY(QDir().mkpath(back + "/.git"));
    QCOMPARE(importProjectName(encoded, home), "orchard-app/frontend");
    // Notes saved from the pair's parent folder go to the area that folder recalls.
    QCOMPARE(importProjectName(QString(parent).replace('/', '-'), home), "orchard-app/shared");
    QVERIFY(QDir().mkpath(parent + "/frontend.git/.git"));
    QCOMPARE(Scopes::resolve(parent + "/frontend.git").projectPath(), "frontend");
    const auto decision = scopes.decide(front + "/src");
    VERIFY_OK(decision);
    QVERIFY(decision->allows("project/orchard-app/frontend"));
    QVERIFY(!decision->allows("project/orchard-app/backend"));
    QVERIFY(!decision->allows("project/orchard-app"));
    QVERIFY(!decision->allows("project/frontend"));
    QVERIFY(!decision->allows("project/other/frontend"));
    QVERIFY(!decision->allowPrivate);
    const auto checkout = mkdir(".t3/worktrees/orchard/01234567-89abcdef12345678");
    QVERIFY(makeWorktree(front, checkout, "example"));
    QCOMPARE(Scopes::resolve(checkout).projectPath(), "orchard-app/frontend");
    const QString shared = "project/orchard-app/shared";
    QVERIFY(!decision->allows(shared));
    QVERIFY(!scopes.setPairSharing(parent, true, Actor::forAgent("codex")));
    QVERIFY(!scopes.setPairSharing(front, true, theUser()));
    VERIFY_OK(scopes.setPairSharing(parent, true, theUser()));
    for (const auto &folder : {parent, front, back, checkout, front + "/src"}) {
        auto access = scopes.decide(folder);
        VERIFY_OK(access);
        QVERIFY(access->allows(shared));
        QVERIFY(!access->allows("project/orchard-app"));
        QVERIFY(!access->allowPrivate);
    }
    QVERIFY(!scopes.decide(parent)->allows("project/orchard-app/frontend"));
    QVERIFY(!scopes.decide(front)->allows("project/orchard-app/backend"));
    QVERIFY(!scopes.decide(back)->allows("project/orchard-app/frontend"));
    QVERIFY(!scopes.decide(parent + "/misc")->allows(shared));
    const auto other = mkdir("Developer/other/orchard-app");
    QVERIFY(QDir().mkpath(other + "/frontend/.git"));
    QVERIFY(QDir().mkpath(other + "/backend/.git"));
    QVERIFY(!scopes.decide(other + "/frontend")->allows(shared));
    VERIFY_OK(scopes.setProjectRecall(front, false, theUser()));
    QVERIFY(!scopes.decide(checkout)->allows("project/orchard-app/frontend"));
    QVERIFY(!scopes.decide(checkout)->allows(shared));
    QVERIFY(scopes.decide(back)->allows("project/orchard-app/backend"));
    VERIFY_OK(scopes.addRule(rule(0, back + "/**", {"prefs"}), theUser()));
    QVERIFY(!scopes.decide(back)->allows("project/orchard-app/backend"));
    QVERIFY(!scopes.decide(back)->allows(shared));
    VERIFY_OK(scopes.setPairSharing(parent, false, theUser()));
    QVERIFY(!scopes.decide(parent)->allows(shared));
    QHash<QString,QString> folders{{encoded,importProjectName(encoded, home)}};
    const auto ref = home + "/projects/" + encoded + "/memory/test.md";
    QCOMPARE(memoryProject("project/frontend", "claude", ref, folders), "orchard-app/frontend");
    QCOMPARE(memoryProject("general", "claude", ref, folders), "orchard-app/frontend");
    QCOMPARE(memoryProject("project/manual", "claude", ref, folders), "manual");
    QCOMPARE(memoryProject("project/frontend", "codex", ref, folders), "frontend");
}

void ScopesTest::automaticProjectAccess()
{
    Scopes scopes(t->db);
    const auto root = mkdir("Developer/Green Field");
    const auto sub = mkdir("Developer/Green Field/src");
    QVERIFY(!scopes.decide(sub)->allows("project/green-field"));
    QVERIFY(QDir().mkpath(root + "/.git"));
    const auto access = scopes.decide(sub);
    VERIFY_OK(access);
    QVERIFY(access->allows("project/green-field/team"));
    QVERIFY(!access->allows("project/green-field-tools"));
    QVERIFY(access->allows("prefs") && access->allows("general") && !access->allowPrivate);
    QVERIFY(!scopes.setProjectRecall(root, false, Actor::forAgent("codex")));
    QVERIFY(!scopes.setProjectRecall(sub, false, theUser()));

    const auto key = "repo-recall/" + QCryptographicHash::hash(root.toUtf8(), QCryptographicHash::Sha256).toHex();
    VERIFY_OK(t->store->setSetting(key, root));
    QVERIFY(scopes.decide(sub)->allows("project/green-field"));
    VERIFY_OK(t->store->setSetting(key, ""));
    QVERIFY(!scopes.decide(sub)->allows("project/green-field"));
    VERIFY_OK(scopes.setProjectRecall(root, true, theUser()));
    QVERIFY(scopes.decide(sub)->allows("project/green-field"));
    VERIFY_OK(scopes.setProjectRecall(root, false, theUser()));
    QVERIFY(!scopes.decide(sub)->allows("project/green-field"));
    QVERIFY(scopes.decide(sub)->allows("prefs"));
    QVERIFY(QDir().rename(root, root + "-moved"));
    VERIFY_OK(scopes.setProjectRecall(root, true, theUser()));
    QVERIFY(scopes.excludedProjects()->isEmpty());
}

void ScopesTest::worktreeMapsToTheMainCheckout_data()
{
    QTest::addColumn<bool>("relative");
    QTest::newRow("absolute paths") << false;
    QTest::newRow("relative paths") << true;
}

void ScopesTest::worktreeMapsToTheMainCheckout()
{
    QFETCH(bool, relative);

    const QString main = mkdir(QStringLiteral("Developer/work/selector"));
    QVERIFY(QDir().mkpath(main + QStringLiteral("/.git")));
    QVERIFY(QDir().mkpath(main + QStringLiteral("/src")));
    // Worktrees live somewhere else entirely, as T3's do.
    const QString worktree = mkdir(QStringLiteral(".t3/worktrees/selector-fix-123"));
    QVERIFY(makeWorktree(main, worktree, QStringLiteral("selector-fix-123"), relative));
    QVERIFY(QDir().mkpath(worktree + QStringLiteral("/src/only-here")));

    const ResolvedFolder root = Scopes::resolve(worktree);
    QVERIFY(root.isWorktree);
    QCOMPARE(root.path, main);
    QCOMPARE(root.original, worktree);
    QCOMPARE(root.repoRoot, main);
    QCOMPARE(root.repoName, QStringLiteral("selector"));

    // A folder inside the worktree maps to the same place inside the main checkout, even if the
    // main checkout has no such folder.
    const ResolvedFolder inside = Scopes::resolve(worktree + QStringLiteral("/src/only-here"));
    QVERIFY(inside.isWorktree);
    QCOMPARE(inside.path, main + QStringLiteral("/src/only-here"));
    QCOMPARE(inside.repoName, QStringLiteral("selector"));

    Scopes sharing(t->db);
    QVERIFY(sharing.decide(inside.original)->allows("project/selector"));
    QVERIFY(!sharing.decide(inside.original)->allowPrivate);
    VERIFY_OK(sharing.setProjectRecall(main, false, theUser()));
    QVERIFY(!sharing.decide(inside.original)->allows("project/selector"));
    VERIFY_OK(sharing.setProjectRecall(main, true, theUser()));
    QVERIFY(sharing.decide(inside.original)->allows("project/selector"));

    // The main checkout is not a worktree of itself.
    const ResolvedFolder mainSrc = Scopes::resolve(main + QStringLiteral("/src"));
    QVERIFY(!mainSrc.isWorktree);
    QCOMPARE(mainSrc.path, main + QStringLiteral("/src"));
    QCOMPARE(mainSrc.repoRoot, main);

    // So the rule written for the repository covers its worktrees.
    const QList<ScopeRule> rules{
        rule(1, QStringLiteral("~/Developer/work/selector/**"),
             {QStringLiteral("work/selector"), QStringLiteral("project/<repo>"), QStringLiteral("prefs"), QStringLiteral("general")}),
    };
    const ScopeDecision decision = decide(rules, worktree + QStringLiteral("/src"));
    QCOMPARE(decision.matchedRuleIds, QList<qint64>{1});
    QVERIFY(decision.allows(QStringLiteral("work/selector/api")));
    QVERIFY(decision.allows(QStringLiteral("project/selector")));
    QVERIFY(!decision.allows(QStringLiteral("project/selector-fix-123")));

    // Through the database as well.
    Scopes scopes(t->db);
    scopes.setHomeDir(home);
    VERIFY_OK(scopes.addRule(rules.first(), theUser()));
    const auto decided = scopes.decide(worktree);
    VERIFY_OK(decided);
    QVERIFY(decided->allows(QStringLiteral("work/selector")));
    QVERIFY(decided->folder.isWorktree);
}

void ScopesTest::worktreeOfABareRepository()
{
    const QString bare = mkdir(QStringLiteral("repos/Tools.git"));
    const QString gitDir = bare + QStringLiteral("/worktrees/wt");
    const QString worktree = mkdir(QStringLiteral("checkouts/tools-wt"));
    QVERIFY(writeFile(gitDir + QStringLiteral("/commondir"), QStringLiteral("../..\n")));
    QVERIFY(writeFile(gitDir + QStringLiteral("/gitdir"), worktree + QStringLiteral("/.git\n")));
    QVERIFY(writeFile(worktree + QStringLiteral("/.git"), QStringLiteral("gitdir: ") + gitDir + QLatin1Char('\n')));

    const ResolvedFolder resolved = Scopes::resolve(worktree);
    QVERIFY(resolved.isWorktree);
    QCOMPARE(resolved.repoRoot, bare);
    QCOMPARE(resolved.repoName, QStringLiteral("tools"));
    QCOMPARE(resolved.path, bare);
}

void ScopesTest::forgedWorktreeFilesAreNotTrusted()
{
    // The user's real repository, with a real worktree.
    const QString main = mkdir(QStringLiteral("Developer/work/secret-client"));
    QVERIFY(QDir().mkpath(main + QStringLiteral("/.git")));
    const QString realWorktree = mkdir(QStringLiteral("worktrees/real"));
    QVERIFY(makeWorktree(main, realWorktree, QStringLiteral("real")));
    QVERIFY(Scopes::resolve(realWorktree).isWorktree);

    const QList<ScopeRule> rules{
        rule(1, QStringLiteral("~"), {QStringLiteral("*")}, {}, true),
        rule(2, QStringLiteral("~/Developer/work/secret-client/**"), {QStringLiteral("work/secret-client")}, {}, true),
    };

    // 1. A downloaded folder whose .git file points at that worktree's git folder. The way back
    //    (gitdir) names the real worktree, not this folder.
    const QString copycat = mkdir(QStringLiteral("Downloads/copycat"));
    QVERIFY(writeFile(copycat + QStringLiteral("/.git"),
                      QStringLiteral("gitdir: ") + main + QStringLiteral("/.git/worktrees/real\n")));
    ResolvedFolder resolved = Scopes::resolve(copycat);
    QVERIFY(!resolved.isWorktree);
    QCOMPARE(resolved.path, copycat);
    QCOMPARE(resolved.repoRoot, copycat);
    QVERIFY(!decide(rules, copycat).allows(QStringLiteral("work/secret-client")));
    QVERIFY(!decide(rules, copycat).allowPrivate);

    // 2. A folder that brings its own git folder, claiming the home folder as common dir.
    const QString selfMade = mkdir(QStringLiteral("Downloads/self-made"));
    QVERIFY(QDir().mkpath(home + QStringLiteral("/.git")));
    QVERIFY(writeFile(selfMade + QStringLiteral("/fake/worktrees/x/commondir"), home + QStringLiteral("/.git\n")));
    QVERIFY(writeFile(selfMade + QStringLiteral("/fake/worktrees/x/gitdir"), selfMade + QStringLiteral("/.git\n")));
    QVERIFY(writeFile(selfMade + QStringLiteral("/.git"), QStringLiteral("gitdir: fake/worktrees/x\n")));
    resolved = Scopes::resolve(selfMade);
    QVERIFY(!resolved.isWorktree);
    QCOMPARE(resolved.path, selfMade);
    QVERIFY(!decide(rules, selfMade).allowPrivate);
    QVERIFY(!decide(rules, selfMade).allows(QStringLiteral("health")));

    // 3. The same with a consistent fake: it can only ever map into its own folder.
    const QString consistent = mkdir(QStringLiteral("Downloads/consistent"));
    QVERIFY(writeFile(consistent + QStringLiteral("/inner/.git/worktrees/x/commondir"), QStringLiteral("../..\n")));
    QVERIFY(writeFile(consistent + QStringLiteral("/inner/.git/worktrees/x/gitdir"), consistent + QStringLiteral("/.git\n")));
    QVERIFY(writeFile(consistent + QStringLiteral("/.git"), QStringLiteral("gitdir: inner/.git/worktrees/x\n")));
    resolved = Scopes::resolve(consistent);
    QVERIFY(resolved.path.startsWith(consistent));
    QVERIFY(!decide(rules, consistent).allowPrivate);

    // 4. Garbage, an empty file, a missing target, a huge file, a directory loop: never a crash,
    //    never a mapping.
    const QStringList contents{QString(), QStringLiteral("not a git file"), QStringLiteral("gitdir:"),
                               QStringLiteral("gitdir: /nonexistent/place"), QStringLiteral("gitdir: .\n"),
                               QStringLiteral("gitdir: ") + QString(100000, QLatin1Char('x')),
                               QString(3, QChar(0)) + QStringLiteral("gitdir: /")};
    int n = 0;
    for (const QString &content : contents) {
        const QString folder = mkdir(QStringLiteral("Downloads/garbage-%1").arg(n++));
        QVERIFY(writeFile(folder + QStringLiteral("/.git"), content));
        resolved = Scopes::resolve(folder);
        QVERIFY(!resolved.isWorktree);
        QCOMPARE(resolved.path, folder);
        QVERIFY(!decide(rules, folder).allowPrivate);
        QVERIFY(!Scopes(t->db).decide(folder)->allows("project/" + resolved.repoName));
    }
}

void ScopesTest::submoduleIsItsOwnRepository()
{
    const QString super = mkdir(QStringLiteral("Developer/super"));
    QVERIFY(QDir().mkpath(super + QStringLiteral("/.git/modules/lib")));
    const QString sub = mkdir(QStringLiteral("Developer/super/vendor/lib"));
    QVERIFY(writeFile(sub + QStringLiteral("/.git"), QStringLiteral("gitdir: ../../.git/modules/lib\n")));

    const ResolvedFolder resolved = Scopes::resolve(sub + QStringLiteral("/"));
    QVERIFY(!resolved.isWorktree);
    QCOMPARE(resolved.path, sub);
    QCOMPARE(resolved.repoRoot, sub);
    QCOMPARE(resolved.repoName, QStringLiteral("lib"));
    QVERIFY(writeFile(super + "/.git/modules/lib/HEAD", "ref: refs/heads/main"));
    QVERIFY(Scopes(t->db).decide(sub)->allows("project/lib"));
    QVERIFY(!Scopes(t->db).decide(sub)->allows("project/super"));
}

void ScopesTest::realGitWorktree()
{
    const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git.isEmpty())
        QSKIP("git is not installed; the hand-built worktree layout is tested above");

    const QString main = mkdir(QStringLiteral("Developer/real-repo"));
    const QString worktree = home + QStringLiteral("/trees/real-wt");
    QVERIFY(QDir().mkpath(home + QStringLiteral("/trees")));

    // Nothing of the user's git configuration is read: no hooks, no signing, no templates.
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("GIT_CONFIG_GLOBAL"), QStringLiteral("/dev/null"));
    env.insert(QStringLiteral("GIT_CONFIG_NOSYSTEM"), QStringLiteral("1"));
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    env.insert(QStringLiteral("HOME"), home);
    const auto runGit = [&](const QStringList &arguments) {
        QProcess process;
        process.setProcessEnvironment(env);
        process.setWorkingDirectory(main);
        process.start(git, QStringList{QStringLiteral("-c"), QStringLiteral("user.name=Test"), QStringLiteral("-c"),
                                       QStringLiteral("user.email=test@example.invalid"), QStringLiteral("-c"),
                                       QStringLiteral("commit.gpgsign=false")}
                               + arguments);
        // Generous: the machine may be busy. Nothing here depends on how long git takes.
        const bool finished = process.waitForFinished(300000);
        if (!finished || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
            qWarning().noquote() << "git" << arguments << "failed:" << process.readAllStandardError();
            return false;
        }
        return true;
    };

    if (!runGit({QStringLiteral("init"), QStringLiteral("-q")}))
        QSKIP("git init does not work here");
    QVERIFY(runGit({QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("--allow-empty"), QStringLiteral("-m"), QStringLiteral("init")}));
    QVERIFY(runGit({QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("feature"), worktree}));
    QVERIFY(QDir().mkpath(worktree + QStringLiteral("/src")));

    const ResolvedFolder resolved = Scopes::resolve(worktree + QStringLiteral("/src"));
    QVERIFY(resolved.isWorktree);
    QCOMPARE(resolved.repoRoot, main);
    QCOMPARE(resolved.path, main + QStringLiteral("/src"));
    QCOMPARE(resolved.repoName, QStringLiteral("real-repo"));
    QCOMPARE(resolved.original, canonical(worktree) + QStringLiteral("/src"));

    const ResolvedFolder inMain = Scopes::resolve(main);
    QVERIFY(!inMain.isWorktree);
    QCOMPARE(inMain.repoRoot, main);
}

void ScopesTest::symlinksAreResolved()
{
    const QString real = mkdir(QStringLiteral("Volumes/disk/work/app"));
    const QString link = home + QStringLiteral("/work-link");
    QVERIFY(QFile::link(home + QStringLiteral("/Volumes/disk/work"), link));

    // The folder is matched by its real path, whichever way it was reached...
    const ResolvedFolder resolved = Scopes::resolve(link + QStringLiteral("/app"));
    QCOMPARE(resolved.path, real);

    const QList<ScopeRule> byRealPath{rule(1, QStringLiteral("~/Volumes/disk/work/**"), {QStringLiteral("work")})};
    QVERIFY(decide(byRealPath, link + QStringLiteral("/app")).allows(QStringLiteral("work")));

    // ...and a pattern written through the link still matches.
    const QList<ScopeRule> byLink{rule(1, QStringLiteral("~/work-link/**"), {QStringLiteral("work")})};
    QVERIFY(decide(byLink, real).allows(QStringLiteral("work")));
    QVERIFY(decide(byLink, link + QStringLiteral("/app")).allows(QStringLiteral("work")));
    QVERIFY(!decide(byLink, mkdir(QStringLiteral("elsewhere"))).allows(QStringLiteral("work")));

    // A home folder given through a link.
    const QString homeLink = t->env.root() + QStringLiteral("/home-link");
    QVERIFY(QFile::link(home, homeLink));
    const ScopeDecision viaLink = Scopes::evaluate({rule(1, QStringLiteral("~"), {QStringLiteral("*")}, {}, true)},
                                                   Scopes::resolve(homeLink), homeLink);
    QVERIFY(viaLink.allowPrivate);

    // ".." and "." in the folder asked about.
    QCOMPARE(Scopes::resolve(real + QStringLiteral("/../app/./")).path, real);
}

void ScopesTest::foldersThatDoNotExist()
{
    const QString existing = mkdir(QStringLiteral("Developer"));
    const QString missing = home + QStringLiteral("/Developer/not/there/yet");

    const ResolvedFolder resolved = Scopes::resolve(missing);
    QCOMPARE(resolved.path, existing + QStringLiteral("/not/there/yet"));
    QVERIFY(resolved.repoRoot.isEmpty());
    QVERIFY(!resolved.isWorktree);

    const QList<ScopeRule> rules{rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("work")})};
    QVERIFY(decide(rules, missing).allows(QStringLiteral("work")));

    // A pattern for a folder that does not exist is no problem either.
    const QList<ScopeRule> ghost{rule(1, QStringLiteral("~/Nowhere/at/all/**"), {QStringLiteral("work")})};
    QVERIFY(!decide(ghost, missing).allows(QStringLiteral("work")));
    QVERIFY(decide(ghost, home + QStringLiteral("/Nowhere/at/all/x")).allows(QStringLiteral("work")));

    // Odd input.
    QVERIFY(!Scopes::resolve(QString()).path.isEmpty()); // the current folder
    QVERIFY(Scopes::resolve(QStringLiteral("relative/thing")).path.startsWith(QLatin1Char('/')));
    QVERIFY(!Scopes::resolve(QString(5000, QLatin1Char('x'))).path.isEmpty());
    QVERIFY(!Scopes::resolve(QStringLiteral("/tmp/") + QChar(0) + QStringLiteral("x")).path.isEmpty());

    // Without a home folder the ~ rules match nothing.
    const ScopeDecision noHome = Scopes::evaluate({rule(1, QStringLiteral("~/**"), {QStringLiteral("*")}, {}, true)},
                                                  Scopes::resolve(existing), QString());
    QVERIFY(noHome.matchedRuleIds.isEmpty());
    QVERIFY(!noHome.allowPrivate);
}

void ScopesTest::decisionsAreMinimal()
{
    const QString folder = mkdir(QStringLiteral("Developer/app"));

    // Repeats, areas under an area that is already allowed, and denies that deny nothing go away.
    const QList<ScopeRule> rules{
        rule(1, QStringLiteral("~/Developer/**"),
             {QStringLiteral("work"), QStringLiteral("work/selector"), QStringLiteral("prefs"), QStringLiteral("prefs")},
             {QStringLiteral("health"), QStringLiteral("work/a"), QStringLiteral("work/a/b")}),
    };
    const ScopeDecision decision = decide(rules, folder);
    QCOMPARE(decision.allowedAreas, QStringList({QStringLiteral("prefs"), QStringLiteral("work")}));
    QCOMPARE(decision.deniedAreas, QStringList{QStringLiteral("work/a")});

    const QList<ScopeRule> star{
        rule(1, QStringLiteral("~/Developer/**"), {QStringLiteral("*"), QStringLiteral("prefs"), QStringLiteral("general")}),
    };
    QCOMPARE(decide(star, folder).allowedAreas, QStringList{QStringLiteral("*")});
}

void ScopesTest::usableAreas_data()
{
    QTest::addColumn<QStringList>("allowed");
    QTest::addColumn<QStringList>("denied");
    QTest::addColumn<QString>("areaName");
    QTest::addColumn<bool>("usable");
    const QStringList none, all{"*"};
    for (const char *standard : {"prefs", "prefs/git", "general", "general/x", "project/tasker", "project/shop/frontend"})
        QTest::addRow("no rules: %s", standard) << none << none << standard << true;
    for (const char *other : {"projects/tasker", "project", "health", "tasker"})
        QTest::addRow("no rules: %s", other) << none << none << other << false;
    // The rule every library starts with.
    for (const char *own : {"health", "money/car", "travel", "tasker"})
        QTest::addRow("every area: %s", own) << all << none << own << true;
    for (const char *typo : {"projects/tasker", "projects", "project", "preferences", "genral"})
        QTest::addRow("every area: %s", typo) << all << none << typo << false;
    QTest::newRow("every area but one") << all << QStringList{"money"} << "money/car" << false;
    QTest::newRow("named") << QStringList{"work"} << none << "work" << true;
    QTest::newRow("under a named one") << QStringList{"work"} << none << "work/client" << true;
    QTest::newRow("above a named one") << QStringList{"work/client"} << none << "work" << false;
    QTest::newRow("beside a named one") << QStringList{"work"} << none << "workshop" << false;
    QTest::newRow("named, then denied") << QStringList{"work"} << QStringList{"work/hr"} << "work/hr" << false;
    QTest::newRow("named like a typo") << QStringList{"projects"} << none << "projects/tasker" << true;
    QTest::newRow("per repository") << QStringList{"work/<repo>"} << none << "work/api/docs" << true;
    QTest::newRow("per repository, no name") << QStringList{"work/<repo>"} << none << "work" << false;
    QTest::newRow("denied per repository") << QStringList{"work"} << QStringList{"work/<repo>"} << "work/api" << true;
    QTest::newRow("denied above") << QStringList{"projects/tasker"} << QStringList{"projects"} << "projects/tasker" << false;
    QTest::newRow("denied above, own name") << QStringList{"work/client"} << QStringList{"work"} << "work/client" << false;
    QTest::newRow("the same repository denied") << QStringList{"projects/<repo>"} << QStringList{"projects/<repo>"} << "projects/tasker" << false;
    QTest::newRow("part of a repository denied") << QStringList{"work/<repo>"} << QStringList{"work/<repo>/hr"} << "work/api/hr" << false;
    // No folder turns into these repository names.
    const QStringList perRepo{"projects/<repo>"};
    QTest::newRow("repository ending in a hyphen") << perRepo << none << "projects/tasker-" << false;
    QTest::newRow("longest repository name") << perRepo << none << "projects/" + QString(60, 'a') << true;
    QTest::newRow("repository name too long") << perRepo << none << "projects/" + QString(61, 'a') << false;
    QTest::newRow("name twice") << QStringList{"projects/<repo>-<repo>"} << none << "projects/my-app-my-app" << true;
    QTest::newRow("two names") << QStringList{"projects/<repo>-<repo>"} << none << "projects/my-app-other" << false;
    // A bare <repo> matches any word, so it names nothing.
    QTest::newRow("bare repository") << QStringList{"<repo>"} << none << "tasker" << true;
    QTest::newRow("bare repository, typo") << QStringList{"<repo>"} << none << "projects/tasker" << false;
}

void ScopesTest::usableAreas()
{
    QFETCH(QStringList, allowed);
    QFETCH(QStringList, denied);
    QFETCH(QString, areaName);
    QFETCH(bool, usable);
    TestStore t;
    VERIFY_OK(t.opened);
    Scopes scopes(t.db);
    const auto seeded = scopes.rules();
    VERIFY_OK(seeded);
    for (const auto &r : *seeded)
        VERIFY_OK(scopes.removeRule(r.id, theUser()));
    if (!allowed.isEmpty())
        VERIFY_OK(scopes.addRule(rule(0, "~/somewhere/**", allowed, denied), theUser()));
    const auto checked = scopes.checkArea(areaName);
    QCOMPARE(checked.ok(), usable);
    if (!usable) {
        QCOMPARE(checked.rejectReason(), RejectReason::Validation);
        QVERIFY(checked.message().contains("prefs, general or project/NAME"));
    }
}

QTEST_GUILESS_MAIN(ScopesTest)
#include "tst_scopes.moc"
