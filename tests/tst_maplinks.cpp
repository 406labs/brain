#include "testsupport.h"
#include <brain/documents.h>
#include <brain/maplinks.h>

using namespace brain;

class MapLinksTest : public QObject
{
    Q_OBJECT
private slots:
    void collectionSubject()
    {
        TestStore f;
        QList<Document> files;
        for (const auto &text : QStringList{"Marigold orchard harvest records",
                                            "Transit permits and ferry timetables ABC-204"}) {
            Document file;
            file.name = QString("Archive/%1.txt").arg(files.size());
            file.text = text;
            file.bytes = text.toUtf8();
            file.digest = QString::number(files.size());
            files << file;
        }
        auto folder = Documents(f.db).save("", 0, draft("Filed papers", "general"), {}, files);
        VERIFY_OK(folder);
        const QString longText = "Build documentation for frontend backend services using separate modules. "
            "Publish instructions covering setup deployment configuration testing storage indexing "
            "versioning workflows dependencies infrastructure endpoints monitoring migration. "
            "Example data includes marigold orchard harvest records.";
        auto fields = draft(longText, "project/docs");
        fields.title = "Build instructions";
        auto incidental = f.store->create(fields, theUser());
        auto ferry = f.store->create(draft("Orchard ferry timetables", "general"), theUser());
        auto focused = draft("Marigold orchard harvest schedule", "project/garden");
        focused.title = "Autumn tasks";
        auto relevant = f.store->create(focused, theUser());
        auto ref = f.store->create(draft("See " + folder->id, "general"), theUser());
        VERIFY_OK(incidental);
        VERIFY_OK(ferry);
        VERIFY_OK(relevant);
        VERIFY_OK(ref);
        auto check = [&](const QString &id, bool expected) {
            for (const auto &ids : {QStringList{folder->id, id}, QStringList{id, folder->id}}) {
                auto links = mapLinks(f.db, ids, {});
                VERIFY_OK(links);
                QCOMPARE(links->size(), expected ? 1 : 0);
            }
        };
        check(incidental->id, false);
        check(ferry->id, true);
        auto split = f.store->create(draft("Orchard ferry", "general"), theUser());
        VERIFY_OK(split);
        check(split->id, false);
        check(relevant->id, true);
        check(ref->id, true);
        auto identifier = f.store->create(draft("Follow up on ABC-204.", "general"), theUser());
        VERIFY_OK(identifier);
        check(identifier->id, true);
        fields.keywords = "orchard";
        auto tagged = f.store->update(incidental->id, incidental->rev, fields, theUser());
        VERIFY_OK(tagged);
        check(tagged->id, true);

        // The same words must also occur in one file on the other side.
        files[0].text = "Orchard transit";
        files[1].text = "Marigold ferry";
        for (auto &file : files) file.bytes = file.text.toUtf8();
        auto separate = Documents(f.db).save("", 0, draft("Other papers", "general"), {}, files);
        VERIFY_OK(separate);
        check(separate->id, false);
        files[0].text = "Orchard marigold harvest";
        files[0].bytes = files[0].text.toUtf8();
        auto matching = Documents(f.db).save("", 0, draft("Related papers", "general"), {}, files);
        VERIFY_OK(matching);
        check(matching->id, true);
    }

    void evidenceAndMutualRanking()
    {
        TestStore f;
        auto forum = f.store->create(draft("Media holder stores shows in a forum.", "project/media"), theUser());
        auto topics = f.store->create(draft("Media holder topic list.", "project/downloads"), theUser());
        auto stray = f.store->create(draft("Legal paperwork for a forum.", "project/media"), theUser());
        VERIFY_OK(forum);
        VERIFY_OK(topics);
        VERIFY_OK(stray);
        QStringList ids{forum->id, topics->id, stray->id};
        QHash<QString,QStringList> ranks{{forum->id, {topics->id, stray->id}}, {stray->id, {forum->id}}};
        auto links = mapLinks(f.db, ids, ranks);
        VERIFY_OK(links);
        QVERIFY(links->isEmpty());
        ranks[topics->id] << forum->id;
        links = mapLinks(f.db,ids,ranks);
        VERIFY_OK(links);
        QCOMPARE(links->size(), 1);
        QCOMPARE(links->first().a, 0);
        QCOMPARE(links->first().b, 1);
        QCOMPARE(links->first().reason,QStringLiteral("Both mention “media holder”"));
    }

    void directReferencesAndIdentifiers()
    {
        TestStore f;
        auto fields = draft("Fixed the rendering issue in PIVN-899.", "project/player");
        fields.title = "Window rendering";
        auto note = f.store->create(fields,theUser());
        VERIFY_OK(note);
        auto ref = f.store->create(draft("See [[Window rendering]] for details.", "general"),theUser());
        auto literal = f.store->create(draft("Related to " + note->id, "general"),theUser());
        auto ticket = f.store->create(draft("Check pivn-899 on release day.", "general"),theUser());
        VERIFY_OK(ref);
        VERIFY_OK(literal);
        VERIFY_OK(ticket);
        QStringList ids{note->id,ref->id,literal->id,ticket->id};
        auto links = mapLinks(f.db,ids,{{note->id,{ticket->id}},{ticket->id,{note->id}}});
        VERIFY_OK(links);
        QCOMPARE(links->size(),3);
        for (const auto &link : *links) {
            QCOMPARE(link.a,0);
            QVERIFY(link.reason.contains(link.b == 3 ? "identifier" : "references"));
        }
    }

    void collectionEvidenceAndPrivacy()
    {
        TestStore f;
        QList<Document> files;
        for (int i = 0; i < 70; ++i) {
            Document d;
            d.name = QString("Archive/Media holder %1.txt").arg(i);
            d.text = (i < 66 ? "Paperwork " : "Marigold orchard harvest ") + QString::number(i);
            d.bytes = d.text.toUtf8();
            d.digest = QString::number(i);
            files << d;
        }
        auto fields = draft("", "general");
        fields.title = "Media holder";
        auto folder = Documents(f.db).save("",0,fields,{},files);
        auto forum = f.store->create(draft("Media holder is a Telegram forum.", "general"),theUser());
        auto garden = f.store->create(draft("Marigold orchard harvest schedule.", "project/garden"),theUser());
        VERIFY_OK(folder);
        VERIFY_OK(forum);
        VERIFY_OK(garden);
        QCOMPARE(folder->sensitivity,Sensitivity::Sealed);
        QStringList ids{folder->id,forum->id,garden->id};
        auto links = mapLinks(f.db,ids,{{forum->id,{folder->id}},{folder->id,{forum->id}}});
        VERIFY_OK(links);
        QCOMPARE(links->size(),1);
        QCOMPARE(links->first().a,0);
        QCOMPARE(links->first().b,2);
        QCOMPARE(links->first().reason,"Matching terms in document text");
        QVERIFY(!f.store->get(folder->id)->body.contains("Marigold"));
    }

    void ownerAndFirstNames()
    {
        TestStore f;
        QList<Document> files;
        for (int i = 0; i < 4; ++i) {
            Document d;
            d.name = QString("Payroll/%1.txt").arg(i);
            d.text = QString("Payslip for Carlos Daniel Vilaseca Illnait, signed by Marta Pineda, period %1").arg(i);
            d.bytes = d.text.toUtf8();
            d.digest = QString::number(i);
            files << d;
        }
        auto folder = Documents(f.db).save("", 0, draft("Payroll", "general"), {}, files);
        VERIFY_OK(folder);
        auto note = [&](const QString &title, const QString &body) {
            auto fields = draft(body, "general");
            fields.title = title;
            auto made = f.store->create(fields, theUser());
            return made ? made->id : QString();
        };
        const auto namesake = note("Daniel Chico: role on Razia",
                                   "Daniel Chico leads releases. He works in a different timezone from Carlos.");
        const auto trip = note("Vilaseca family trip", "Summer trip with Carlos to the coast.");
        const auto signer = note("Marta Pineda: budget", "Marta Pineda approves the budget.");
        const auto other = note("Marta Lopez: budget", "Marta Lopez checks each payslip.");
        for (const auto &id : {namesake, trip, signer, other}) QVERIFY(!id.isEmpty());
        const QString owner = "Carlos Daniel Vilaseca Illnait";
        auto linked = [&](const QString &id, const QString &name) {
            auto links = mapLinks(f.db, {folder->id, id}, {}, name);
            return links && links->size() == 1;
        };
        // Only the owner's name is shared.
        QVERIFY(linked(trip, {}));
        QVERIFY(!linked(trip, owner));
        // A first name shared with the owner is not a title word without the last name.
        QVERIFY(!linked(namesake, {}));
        QVERIFY(!linked(namesake, owner));
        QVERIFY(linked(signer, owner));
        QVERIFY(!linked(other, owner));
    }

    void keywordOnly()
    {
        TestStore f;
        QStringList ids;
        for (int i = 0; i < 7; ++i) {
            auto note = f.store->create(draft(QString("Common boilerplate %1 %2").arg(i)
                .arg(i < 2 ? "tulip planting" : "unrelated"), "general"),theUser());
            VERIFY_OK(note);
            ids << note->id;
        }
        auto links = mapLinks(f.db,ids,{});
        VERIFY_OK(links);
        QCOMPARE(links->size(),1);
        QCOMPARE(links->first().a,0);
        QCOMPARE(links->first().b,1);
        QVERIFY(!links->first().reason.contains("common"));
    }
};
QTEST_GUILESS_MAIN(MapLinksTest)
#include "tst_maplinks.moc"
