// Export: every memory as a Markdown file with YAML front matter.
#include "testsupport.h"

#include <brain/exporter.h>

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QJsonObject>

using namespace brain;

namespace {

struct ParsedFile
{
    bool ok = false;
    QString error;
    QStringList keys;   // in file order
    QJsonObject fields; // strings, numbers and nulls
    QString body;
};

// A small reader for exactly the YAML the exporter writes: `key: "string"`, `key: 123`,
// `key: null`. Anything else is an error, which is the point.
ParsedFile parse(const QString &text)
{
    ParsedFile out;
    const QLatin1String open("---\n");
    if (!text.startsWith(open)) {
        out.error = QStringLiteral("does not start with ---");
        return out;
    }
    const qsizetype close = text.indexOf(QLatin1String("\n---\n\n"), open.size() - 1);
    if (close < 0) {
        out.error = QStringLiteral("front matter is not closed");
        return out;
    }
    const QStringList lines = text.mid(open.size(), close - open.size()).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const qsizetype colon = line.indexOf(QLatin1String(": "));
        if (colon <= 0) {
            out.error = QStringLiteral("not a key: value line: ") + line;
            return out;
        }
        const QString key = line.left(colon);
        const QString value = line.mid(colon + 2);
        if (out.fields.contains(key)) {
            out.error = QStringLiteral("key twice: ") + key;
            return out;
        }
        out.keys << key;
        if (value == QLatin1String("null")) {
            out.fields.insert(key, QJsonValue(QJsonValue::Null));
        } else if (value.startsWith(QLatin1Char('"'))) {
            if (value.size() < 2 || !value.endsWith(QLatin1Char('"'))) {
                out.error = QStringLiteral("string is not closed: ") + line;
                return out;
            }
            QString decoded;
            for (qsizetype i = 1; i < value.size() - 1; ++i) {
                const QChar c = value.at(i);
                if (c == QLatin1Char('"')) {
                    out.error = QStringLiteral("bare quote inside a string: ") + line;
                    return out;
                }
                if (c != QLatin1Char('\\')) {
                    decoded += c;
                    continue;
                }
                if (++i >= value.size() - 1) {
                    out.error = QStringLiteral("backslash at the end: ") + line;
                    return out;
                }
                switch (value.at(i).unicode()) {
                case '"': decoded += QLatin1Char('"'); break;
                case '\\': decoded += QLatin1Char('\\'); break;
                case 'n': decoded += QLatin1Char('\n'); break;
                case 'r': decoded += QLatin1Char('\r'); break;
                case 't': decoded += QLatin1Char('\t'); break;
                case 'u': {
                    bool isHex = false;
                    const ushort code = value.mid(i + 1, 4).toUShort(&isHex, 16);
                    if (!isHex || i + 4 >= value.size() - 1) {
                        out.error = QStringLiteral("bad \\u escape: ") + line;
                        return out;
                    }
                    decoded += QChar(code);
                    i += 4;
                    break;
                }
                default:
                    out.error = QStringLiteral("unknown escape: ") + line;
                    return out;
                }
            }
            out.fields.insert(key, decoded);
        } else {
            bool isNumber = false;
            const int number = value.toInt(&isNumber);
            if (!isNumber) {
                out.error = QStringLiteral("neither string, number nor null: ") + line;
                return out;
            }
            out.fields.insert(key, number);
        }
    }
    const QString rest = text.mid(close + 6);
    if (!rest.endsWith(QLatin1Char('\n'))) {
        out.error = QStringLiteral("no newline at the end");
        return out;
    }
    out.body = rest.chopped(1);
    out.ok = true;
    return out;
}

QString readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QString();
    return QString::fromUtf8(file.readAll());
}

bool writeFile(const QString &path, const QByteArray &content)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

// Every file under `dir`, relative, sorted.
QStringList filesUnder(const QString &dir)
{
    QStringList out;
    QDirIterator it(dir, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
    while (it.hasNext())
        out << QDir(dir).relativeFilePath(it.next());
    out.sort();
    return out;
}

} // namespace

class ExportTest : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void writesOneFilePerMemory();
    void roundTrip();
    void everyColumnIsInTheFrontMatter();
    void awkwardTextSurvives_data();
    void awkwardTextSurvives();
    void slugs_data();
    void slugs();
    void refusesANonEmptyFolder();
    void forceWritesIntoANonEmptyFolder();
    void foldersThatAreNotFolders();
    void createsTheFolder();
    void filesAreOwnerOnly();
    void emptyDatabase();
    void fromAReadOnlyConnection();
    void aBadAreaCannotEscapeTheFolder();

private:
    Memory add(const QString &body, const QString &area, const QString &title = {})
    {
        MemoryFields fields = draft(body, area);
        if (!title.isEmpty())
            fields.title = title;
        const auto created = t->store->create(fields, theUser());
        if (!created.ok())
            qFatal("could not create a test memory: %s", qPrintable(describe(created)));
        return *created;
    }
    QString target(const QString &name = QStringLiteral("export")) const { return t->env.root() + QLatin1Char('/') + name; }

    std::unique_ptr<TestStore> t;
};

void ExportTest::init()
{
    t = std::make_unique<TestStore>();
    VERIFY_OK(t->opened);
}

void ExportTest::cleanup()
{
    t.reset();
}

void ExportTest::writesOneFilePerMemory()
{
    const Memory active = add(QStringLiteral("Tabs, never spaces."), QStringLiteral("prefs"), QStringLiteral("Indentation"));
    const Memory priv = add(QStringLiteral("Dentist on Friday."), QStringLiteral("health/dentist"), QStringLiteral("Dentist"));
    QCOMPARE(priv.sensitivity, Sensitivity::Private);
    MemoryFields sealedFields = draft(QStringLiteral("The combination."), QStringLiteral("home"));
    sealedFields.title = QStringLiteral("Safe");
    sealedFields.sensitivity = Sensitivity::Sealed;
    const auto sealed = t->store->create(sealedFields, theUser());
    VERIFY_OK(sealed);
    const Memory toArchive = add(QStringLiteral("Old address."), QStringLiteral("home"), QStringLiteral("Address"));
    const auto archived = t->store->archive(toArchive.id, toArchive.rev, theUser());
    VERIFY_OK(archived);
    const Memory old = add(QStringLiteral("Insurer: Mapfre."), QStringLiteral("money/car/insurance"), QStringLiteral("Insurer"));
    const auto replaced = t->store->supersede(old.id, old.rev, draft(QStringLiteral("Insurer: Mutua."), {}), theUser());
    VERIFY_OK(replaced);
    // A proposal is not a memory and is not exported.
    VERIFY_OK(t->store->propose(addRequest(QStringLiteral("Waiting in the inbox."), QStringLiteral("general")), claude()));

    Exporter exporter(t->db);
    const auto report = exporter.toMarkdown(target());
    VERIFY_OK(report);
    QCOMPARE(report->files, 6);
    QCOMPARE(report->directory, target());

    QStringList expected{
        QStringLiteral("prefs/%1-indentation.md").arg(active.id),
        QStringLiteral("health/dentist/%1-dentist.md").arg(priv.id),
        QStringLiteral("home/%1-safe.md").arg(sealed->id),
        QStringLiteral("home/%1-address.md").arg(toArchive.id),
        QStringLiteral("money/car/insurance/%1-insurer.md").arg(old.id),
        QStringLiteral("money/car/insurance/%1-insurer-mutua.md").arg(replaced->current.id),
    };
    expected.sort();
    QCOMPARE(filesUnder(target()), expected);

    // Status and sensitivity are what tell them apart.
    ParsedFile file = parse(readFile(target() + QStringLiteral("/home/%1-safe.md").arg(sealed->id)));
    QVERIFY2(file.ok, qPrintable(file.error));
    QCOMPARE(file.fields.value(QStringLiteral("sensitivity")).toString(), QStringLiteral("sealed"));
    QCOMPARE(file.body, QStringLiteral("The combination."));
    file = parse(readFile(target() + QStringLiteral("/home/%1-address.md").arg(toArchive.id)));
    QCOMPARE(file.fields.value(QStringLiteral("status")).toString(), QStringLiteral("archived"));
    file = parse(readFile(target() + QStringLiteral("/money/car/insurance/%1-insurer.md").arg(old.id)));
    QCOMPARE(file.fields.value(QStringLiteral("status")).toString(), QStringLiteral("superseded"));
    file = parse(readFile(target() + QStringLiteral("/money/car/insurance/%1-insurer-mutua.md").arg(replaced->current.id)));
    QCOMPARE(file.fields.value(QStringLiteral("supersedes_id")).toString(), old.id);

    // What a person sees when they open one.
    const QString text = readFile(target() + QStringLiteral("/prefs/%1-indentation.md").arg(active.id));
    QVERIFY(text.startsWith(QStringLiteral("---\nid: \"%1\"\nrev: 1\ntitle: \"Indentation\"\nkind: \"fact\"\narea: \"prefs\"\n").arg(active.id)));
    QVERIFY(text.endsWith(QStringLiteral("supersedes_id: null\n---\n\nTabs, never spaces.\n")));
}

void ExportTest::roundTrip()
{
    // Memories of every origin, with every optional column filled in somewhere.
    MemoryFields full = draft(QStringLiteral("Line one.\n\nLine three, after a blank line.\n- a list\n- of things"), QStringLiteral("work/selector"));
    full.title = QStringLiteral("Everything set");
    full.kind = Kind::Procedure;
    full.keywords = QStringLiteral("alpha, beta gamma, \"quoted\"");
    full.validFrom = QStringLiteral("2026-01-01T00:00:00Z");
    full.validUntil = QStringLiteral("2027-06-30T23:59:59Z");
    VERIFY_OK(t->store->create(full, theUser()));

    ProposalRequest fromAgent = addRequest(QStringLiteral("Proposed by an agent."), QStringLiteral("general"));
    const Actor agent = Actor::forAgent(QStringLiteral("claude"), QStringLiteral("session \"7\""),
                                        QStringLiteral("transcript.jsonl:12\nsecond line\t\\ end"));
    const auto proposed = t->store->propose(fromAgent, agent);
    VERIFY_OK(proposed);
    VERIFY_OK(t->store->accept(proposed->id, theUser()));

    ProposalRequest imported = addRequest(QStringLiteral("Imported from a file."), QStringLiteral("general"));
    imported.sourceHash = QStringLiteral("sha256:0123abcd");
    imported.importBatchId = QStringLiteral("batch-2026-12");
    const auto importProposal = t->store->propose(imported, Actor::forImport(QStringLiteral("CLAUDE.md#L10")));
    VERIFY_OK(importProposal);
    MemoryFields edits;
    edits.body = QStringLiteral("Imported from a file, then edited.");
    VERIFY_OK(t->store->accept(importProposal->id, theUser(), edits));

    const Memory changed = add(QStringLiteral("First version."), QStringLiteral("prefs"));
    MemoryPatch patch;
    patch.body = QStringLiteral("Second version.");
    VERIFY_OK(t->store->update(changed.id, changed.rev, patch, theUser()));
    const Memory old = add(QStringLiteral("To be replaced."), QStringLiteral("prefs"));
    VERIFY_OK(t->store->supersede(old.id, old.rev, draft(QStringLiteral("The replacement."), {}), theUser()));

    const auto memories = t->store->list();
    VERIFY_OK(memories);
    QCOMPARE(memories->size(), 6);

    Exporter exporter(t->db);
    const auto report = exporter.toMarkdown(target());
    VERIFY_OK(report);
    QCOMPARE(report->files, 6);
    QCOMPARE(filesUnder(target()).size(), 6);

    // Reading the files back gives every memory again, column for column.
    for (const Memory &memory : *memories) {
        const QString path = target() + QLatin1Char('/') + Exporter::relativePath(memory);
        QVERIFY2(QFileInfo(path).isFile(), qPrintable(path));
        const ParsedFile file = parse(readFile(path));
        QVERIFY2(file.ok, qPrintable(file.error + QStringLiteral(" in ") + path));

        QJsonObject fromFile = file.fields;
        fromFile.insert(QStringLiteral("body"), file.body);
        QCOMPARE(fromFile, memory.toJson());

        const auto rebuilt = Memory::fromJson(fromFile);
        VERIFY_OK(rebuilt);
        QCOMPARE(rebuilt->toJson(), memory.toJson());
    }

    // Exporting again somewhere else gives the same bytes.
    VERIFY_OK(exporter.toMarkdown(target(QStringLiteral("again"))));
    for (const QString &relative : filesUnder(target()))
        QCOMPARE(readFile(target(QStringLiteral("again")) + QLatin1Char('/') + relative), readFile(target() + QLatin1Char('/') + relative));
}

void ExportTest::everyColumnIsInTheFrontMatter()
{
    const Memory memory = add(QStringLiteral("Body."), QStringLiteral("general"), QStringLiteral("Title"));
    const ParsedFile file = parse(Exporter::toMarkdown(memory));
    QVERIFY2(file.ok, qPrintable(file.error));

    // Memory::toJson() has one key per column. All of them except the body must be there, so a
    // column added later cannot be forgotten here.
    QStringList columns = memory.toJson().keys();
    QVERIFY(columns.removeOne(QStringLiteral("body")));
    QVERIFY(columns.size() >= 22);
    QStringList keys = file.keys;
    QCOMPARE(keys.first(), QStringLiteral("id"));
    keys.sort();
    columns.sort();
    QCOMPARE(keys, columns);
    QVERIFY(!file.fields.contains(QStringLiteral("vector")));
    QVERIFY(file.fields.value(QStringLiteral("rev")).isDouble());
    QVERIFY(file.fields.value(QStringLiteral("source_agent")).isNull());
}

void ExportTest::awkwardTextSurvives_data()
{
    QTest::addColumn<QString>("title");
    QTest::addColumn<QString>("body");

    QTest::newRow("quotes") << "She said \"hello\" and 'bye'" << "Body with \"quotes\" and a \\ backslash.";
    QTest::newRow("yaml words") << "yes" << "null";
    QTest::newRow("yaml null") << "null" << "~";
    QTest::newRow("number") << "12345" << "0x1F";
    QTest::newRow("colon") << "key: value # not a comment" << "also: here";
    QTest::newRow("leading dash") << "- not a list" << "- but this is";
    QTest::newRow("document markers") << "--- title ---" << "---\nid: \"m_forged\"\nsensitivity: \"normal\"\n---\n\nA body that looks like front matter.";
    QTest::newRow("document end") << "... and so on" << "...\n---\n...";
    QTest::newRow("braces") << "{a: 1} [b, c] &anchor *alias !tag" << "%YAML 1.2\n@reserved `backtick`";
    QTest::newRow("pipe") << "| literal > folded" << "> quoted\n| piped";
    QTest::newRow("backslashes") << "C:\\Users\\carlos\\n" << "\\n is not a newline, \\\" is not a quote, \\u0041 is not A";
    QTest::newRow("trailing backslash") << "ends with a backslash\\" << "so does this\\";
    QTest::newRow("spanish") << "Póliza del coche: ¿cuándo vence?" << "Vence en marzo. ¡Ojo con la franquicia!";
    QTest::newRow("emoji") << QString::fromUcs4(U"Launch \U0001F680 day \U0001F468\u200D\U0001F469\u200D\U0001F467") << QString::fromUcs4(U"\U0001F600 body \U0001F1EA\U0001F1F8");
    QTest::newRow("right to left") << QStringLiteral("تأمين السيارة") << QStringLiteral("ينتهي في مارس\nהביטוח מסתיים במרץ");
    QTest::newRow("chinese") << QStringLiteral("汽车保险") << QStringLiteral("三月到期");
    QTest::newRow("line and paragraph separators") << QStringLiteral("a\u2028b\u2029c\u0085d") << QStringLiteral("x\u2028y\u2029z\u0085w");
    QTest::newRow("bom and bidi") << QStringLiteral("\uFEFFtitle\u202Edesrever") << QStringLiteral("\u202Edesrever\u202C body");
    QTest::newRow("tabs and spaces") << "a\tb" << "  indented\n\ttabbed\n    code block\ntrailing spaces   \nend";
    QTest::newRow("html and markdown") << "<b>bold</b> # heading" << "# Heading\n\n```sh\nrm -rf /\n```\n<script>x</script>";
    QTest::newRow("long") << QString(200, QLatin1Char('t')) << QString(20000, QLatin1Char('b'));
    QTest::newRow("percent") << "100% %s %d" << "%n%n%n";
}

void ExportTest::awkwardTextSurvives()
{
    QFETCH(QString, title);
    QFETCH(QString, body);

    MemoryFields fields = draft(body, QStringLiteral("general"));
    fields.title = title;
    fields.keywords = title;
    const auto created = t->store->create(fields, theUser());
    VERIFY_OK(created);

    Exporter exporter(t->db);
    VERIFY_OK(exporter.toMarkdown(target()));
    const QStringList files = filesUnder(target());
    QCOMPARE(files.size(), 1);
    QVERIFY(files.first().startsWith(QStringLiteral("general/") + created->id));
    QVERIFY(files.first().endsWith(QStringLiteral(".md")));

    const QString text = readFile(target() + QLatin1Char('/') + files.first());
    const ParsedFile file = parse(text);
    QVERIFY2(file.ok, qPrintable(file.error));
    QJsonObject fromFile = file.fields;
    fromFile.insert(QStringLiteral("body"), file.body);
    QCOMPARE(fromFile, created->toJson());

    // The front matter is one `key: value` per line, whatever the text contains: no value can
    // start a new line and pass for another key.
    QCOMPARE(file.keys.size(), 22);
    QCOMPARE(file.fields.value(QStringLiteral("id")).toString(), created->id);
    QCOMPARE(file.fields.value(QStringLiteral("sensitivity")).toString(), QStringLiteral("normal"));
}

void ExportTest::slugs_data()
{
    QTest::addColumn<QString>("title");
    QTest::addColumn<QString>("slug");

    QTest::newRow("plain") << "Car insurance" << "car-insurance";
    QTest::newRow("accents") << QStringLiteral("Póliza del coche: ¿cuándo vence?") << "poliza-del-coche-cuando-vence";
    QTest::newRow("ñ and ü") << QStringLiteral("El cañón del pingüino") << "el-canon-del-pinguino";
    QTest::newRow("punctuation runs") << "a -- b ... c!!!" << "a-b-c";
    QTest::newRow("edges") << "  --Hello, World!--  " << "hello-world";
    QTest::newRow("digits") << "v2.3.1 of 2026" << "v2-3-1-of-2026";
    QTest::newRow("path characters") << "../../etc/passwd" << "etc-passwd";
    QTest::newRow("windows characters") << "a\\b:c*d?e\"f<g>h|i" << "a-b-c-d-e-f-g-h-i";
    QTest::newRow("only symbols") << "!!! ???" << "";
    QTest::newRow("only emoji") << QString::fromUcs4(U"\U0001F680\U0001F600") << "";
    QTest::newRow("arabic") << QStringLiteral("تأمين السيارة") << "";
    QTest::newRow("mixed scripts") << QStringLiteral("保险 policy 2026") << "policy-2026";
    QTest::newRow("empty") << "" << "";
    QTest::newRow("nul") << (QStringLiteral("a") + QChar(0) + QStringLiteral("b")) << "a-b";
    QTest::newRow("fullwidth") << QStringLiteral("ＡＢＣ　１２３") << "abc-123";
    QTest::newRow("long") << QString(300, QLatin1Char('a')) << QString(50, QLatin1Char('a'));
    QTest::newRow("long words") << QStringLiteral("word ").repeated(40) << "word-word-word-word-word-word-word-word-word-word";
}

void ExportTest::slugs()
{
    QFETCH(QString, title);
    QFETCH(QString, slug);

    const QString actual = Exporter::slug(title);
    QCOMPARE(actual, slug);
    QVERIFY(actual.size() <= 50);
    QVERIFY(!actual.startsWith(QLatin1Char('-')) && !actual.endsWith(QLatin1Char('-')));

    Memory memory;
    memory.id = QStringLiteral("m_abcdefgh");
    memory.area = QStringLiteral("money/car");
    memory.title = title;
    QCOMPARE(Exporter::relativePath(memory),
             slug.isEmpty() ? QStringLiteral("money/car/m_abcdefgh.md") : QStringLiteral("money/car/m_abcdefgh-%1.md").arg(slug));
}

void ExportTest::refusesANonEmptyFolder()
{
    add(QStringLiteral("A memory."), QStringLiteral("general"), QStringLiteral("One"));
    Exporter exporter(t->db);

    // One file of the user's is enough.
    QVERIFY(writeFile(target() + QStringLiteral("/my-notes.txt"), "mine"));
    auto report = exporter.toMarkdown(target());
    QCOMPARE(report.code(), ResultCode::Rejected);
    QCOMPARE(report.rejectReason(), RejectReason::InvalidState);
    QVERIFY2(report.message().contains(QStringLiteral("not empty")), qPrintable(report.message()));
    QCOMPARE(filesUnder(target()), QStringList{QStringLiteral("my-notes.txt")});
    QCOMPARE(readFile(target() + QStringLiteral("/my-notes.txt")), QStringLiteral("mine"));

    // A hidden file counts, and so does an empty subfolder: both are somebody's.
    QVERIFY(writeFile(target(QStringLiteral("hidden")) + QStringLiteral("/.gitignore"), "*"));
    QCOMPARE(exporter.toMarkdown(target(QStringLiteral("hidden"))).code(), ResultCode::Rejected);
    QVERIFY(QDir().mkpath(target(QStringLiteral("subfolder")) + QStringLiteral("/empty")));
    QCOMPARE(exporter.toMarkdown(target(QStringLiteral("subfolder"))).code(), ResultCode::Rejected);
    QVERIFY(filesUnder(target(QStringLiteral("subfolder"))).isEmpty());

    // An earlier export is not empty either.
    VERIFY_OK(exporter.toMarkdown(target(QStringLiteral("first"))));
    QCOMPARE(exporter.toMarkdown(target(QStringLiteral("first"))).code(), ResultCode::Rejected);

    // An empty folder is fine, and so is one where only Finder has left its mark.
    QVERIFY(QDir().mkpath(target(QStringLiteral("empty"))));
    VERIFY_OK(exporter.toMarkdown(target(QStringLiteral("empty"))));
    QVERIFY(writeFile(target(QStringLiteral("finder")) + QStringLiteral("/.DS_Store"), "x"));
    report = exporter.toMarkdown(target(QStringLiteral("finder")));
    VERIFY_OK(report);
    QCOMPARE(report->files, 1);
}

void ExportTest::forceWritesIntoANonEmptyFolder()
{
    const Memory memory = add(QStringLiteral("First text."), QStringLiteral("general"), QStringLiteral("Note"));
    Exporter exporter(t->db);

    QVERIFY(writeFile(target() + QStringLiteral("/my-notes.txt"), "mine"));
    QVERIFY(writeFile(target() + QStringLiteral("/general/other.md"), "also mine"));
    auto report = exporter.toMarkdown(target(), true);
    VERIFY_OK(report);
    QCOMPARE(report->files, 1);
    const QString file = QStringLiteral("general/%1-note.md").arg(memory.id);
    QCOMPARE(filesUnder(target()), QStringList({file, QStringLiteral("general/other.md"), QStringLiteral("my-notes.txt")}));
    QCOMPARE(readFile(target() + QStringLiteral("/my-notes.txt")), QStringLiteral("mine"));
    QCOMPARE(readFile(target() + QStringLiteral("/general/other.md")), QStringLiteral("also mine"));

    // Exporting again over the same folder replaces the memory's file with its current text.
    MemoryPatch patch;
    patch.body = QStringLiteral("Second text.");
    VERIFY_OK(t->store->update(memory.id, memory.rev, patch, theUser()));
    QCOMPARE(exporter.toMarkdown(target()).code(), ResultCode::Rejected); // still needs force
    QVERIFY(readFile(target() + QLatin1Char('/') + file).contains(QStringLiteral("First text.")));
    VERIFY_OK(exporter.toMarkdown(target(), true));
    const ParsedFile parsed = parse(readFile(target() + QLatin1Char('/') + file));
    QVERIFY2(parsed.ok, qPrintable(parsed.error));
    QCOMPARE(parsed.body, QStringLiteral("Second text."));
    QCOMPARE(parsed.fields.value(QStringLiteral("rev")).toInt(), 2);
    QCOMPARE(filesUnder(target()).size(), 3);

    // Nothing is ever removed: after a rename the file under the old name stays, next to the new.
    MemoryPatch rename;
    rename.title = QStringLiteral("Renamed");
    VERIFY_OK(t->store->update(memory.id, 2, rename, theUser()));
    VERIFY_OK(exporter.toMarkdown(target(), true));
    QVERIFY(filesUnder(target()).contains(file));
    QVERIFY(filesUnder(target()).contains(QStringLiteral("general/%1-renamed.md").arg(memory.id)));
}

void ExportTest::foldersThatAreNotFolders()
{
    add(QStringLiteral("A memory."), QStringLiteral("general"));
    Exporter exporter(t->db);

    QCOMPARE(exporter.toMarkdown(QString()).rejectReason(), RejectReason::Validation);
    QCOMPARE(exporter.toMarkdown(QStringLiteral("   ")).rejectReason(), RejectReason::Validation);

    // A file where the folder should be, forced or not.
    QVERIFY(writeFile(target(QStringLiteral("a-file")), "content"));
    for (const bool force : {false, true}) {
        const auto report = exporter.toMarkdown(target(QStringLiteral("a-file")), force);
        QCOMPARE(report.code(), ResultCode::Rejected);
        QCOMPARE(report.rejectReason(), RejectReason::InvalidState);
    }
    QCOMPARE(readFile(target(QStringLiteral("a-file"))), QStringLiteral("content"));

    // A file where an area folder should be: an error that names it, and the user's file stays.
    QVERIFY(writeFile(target(QStringLiteral("clash")) + QStringLiteral("/general"), "a file called general"));
    const auto clash = exporter.toMarkdown(target(QStringLiteral("clash")), true);
    QCOMPARE(clash.code(), ResultCode::Error);
    QVERIFY2(clash.message().contains(QStringLiteral("general")), qPrintable(clash.message()));
    QCOMPARE(readFile(target(QStringLiteral("clash")) + QStringLiteral("/general")), QStringLiteral("a file called general"));

    Database closed;
    Exporter onClosed(closed);
    QCOMPARE(onClosed.toMarkdown(target(QStringLiteral("closed"))).code(), ResultCode::Error);
    QVERIFY(!QFileInfo::exists(target(QStringLiteral("closed"))));
}

void ExportTest::createsTheFolder()
{
    const Memory memory = add(QStringLiteral("A memory."), QStringLiteral("general"), QStringLiteral("One"));
    Exporter exporter(t->db);

    const QString nested = target(QStringLiteral("does/not/exist yet/Exportación"));
    const auto report = exporter.toMarkdown(nested + QStringLiteral("/./"));
    VERIFY_OK(report);
    QCOMPARE(report->directory, nested);
    QCOMPARE(filesUnder(nested), QStringList{QStringLiteral("general/%1-one.md").arg(memory.id)});

    // A relative path is taken from the current folder.
    const QString previous = QDir::currentPath();
    QVERIFY(QDir::setCurrent(t->env.root()));
    const auto relative = exporter.toMarkdown(QStringLiteral("relative-export"));
    QDir::setCurrent(previous);
    VERIFY_OK(relative);
    QVERIFY(QDir::isAbsolutePath(relative->directory));
    QCOMPARE(filesUnder(target(QStringLiteral("relative-export"))).size(), 1);
}

void ExportTest::filesAreOwnerOnly()
{
#ifndef Q_OS_UNIX
    QSKIP("permission bits are a Unix thing");
#else
    add(QStringLiteral("Dentist on Friday."), QStringLiteral("health/dentist"), QStringLiteral("Dentist"));
    Exporter exporter(t->db);
    VERIFY_OK(exporter.toMarkdown(target()));

    const QFile::Permissions others = QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup | QFile::ReadOther
                                      | QFile::WriteOther | QFile::ExeOther;
    for (const QString &folder : {target(), target() + QStringLiteral("/health"), target() + QStringLiteral("/health/dentist")}) {
        const QFile::Permissions permissions = QFileInfo(folder).permissions();
        QVERIFY2(!(permissions & others), qPrintable(folder));
        QVERIFY(permissions & QFile::ExeOwner);
    }
    for (const QString &relative : filesUnder(target())) {
        const QFile::Permissions permissions = QFileInfo(target() + QLatin1Char('/') + relative).permissions();
        QVERIFY2(!(permissions & others), qPrintable(relative));
        QVERIFY(permissions & QFile::ReadOwner);
        QVERIFY(!(permissions & QFile::ExeOwner));
    }
#endif
}

void ExportTest::emptyDatabase()
{
    Exporter exporter(t->db);
    const auto report = exporter.toMarkdown(target());
    VERIFY_OK(report);
    QCOMPARE(report->files, 0);
    QVERIFY(QFileInfo(target()).isDir());
    QVERIFY(filesUnder(target()).isEmpty());
}

void ExportTest::fromAReadOnlyConnection()
{
    const Memory memory = add(QStringLiteral("A memory."), QStringLiteral("general"), QStringLiteral("One"));

    Database readOnly;
    Database::Options options;
    options.mode = Database::Mode::ReadOnly;
    VERIFY_OK(readOnly.open(t->env.databasePath(), options));
    Exporter exporter(readOnly);
    const auto report = exporter.toMarkdown(target());
    VERIFY_OK(report);
    QCOMPARE(report->files, 1);
    QVERIFY(!readOnly.inTransaction());
    QCOMPARE(parse(readFile(target() + QLatin1Char('/') + Exporter::relativePath(memory))).body, QStringLiteral("A memory."));

    // Inside a caller's transaction too.
    Transaction tx(t->db);
    VERIFY_OK(tx.status());
    Exporter inTransaction(t->db);
    VERIFY_OK(inTransaction.toMarkdown(target(QStringLiteral("in-transaction"))));
    QVERIFY(t->db.inTransaction());
}

void ExportTest::aBadAreaCannotEscapeTheFolder()
{
    // The store never writes such an area; this is a database someone edited by hand.
    const Memory memory = add(QStringLiteral("Should stay inside."), QStringLiteral("general"), QStringLiteral("Escapee"));
    const Memory absolute = add(QStringLiteral("Should stay inside too."), QStringLiteral("general"), QStringLiteral("Absolute"));
    {
        Statement st = t->db.prepare("UPDATE memories SET area = ?2 WHERE id = ?1");
        st.bind(1, memory.id).bind(2, QStringLiteral("../../escaped"));
        QVERIFY(st.run());
        st.reset();
        st.bind(1, absolute.id).bind(2, t->env.root() + QStringLiteral("/absolute"));
        QVERIFY(st.run());
    }

    Exporter exporter(t->db);
    const auto report = exporter.toMarkdown(target(QStringLiteral("deep/inside/export")));
    VERIFY_OK(report);
    QCOMPARE(report->files, 2);
    QStringList expected{QStringLiteral("_unfiled/%1-absolute.md").arg(absolute.id),
                         QStringLiteral("_unfiled/%1-escapee.md").arg(memory.id)};
    expected.sort();
    QCOMPARE(filesUnder(target(QStringLiteral("deep/inside/export"))), expected);
    // Nothing anywhere else under the temporary folder.
    for (const QString &file : filesUnder(t->env.root())) {
        if (file.endsWith(QStringLiteral(".md")))
            QVERIFY2(file.startsWith(QStringLiteral("deep/inside/export/")), qPrintable(file));
    }
    // The file still says what the database says.
    const ParsedFile parsed = parse(readFile(target(QStringLiteral("deep/inside/export")) + QStringLiteral("/_unfiled/%1-escapee.md").arg(memory.id)));
    QVERIFY2(parsed.ok, qPrintable(parsed.error));
    QCOMPARE(parsed.fields.value(QStringLiteral("area")).toString(), QStringLiteral("../../escaped"));
}

QTEST_GUILESS_MAIN(ExportTest)
#include "tst_export.moc"
