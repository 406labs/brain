// Run against a fresh profile and synthetic notes. No downloads or provider CLIs.
#include "models.h"
#include "testsupport.h"
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTextStream>
using namespace brain;

namespace {
struct Case {
    QString group, question, answer;
};
const QList<Case> cases{
    {"translation", "What is the wireless password policy for visitors?", "La clave del wifi para invitados cambia cada lunes."},
    {"translation", "When do I need to water my basil?", "Riega la albahaca al amanecer cuando la tierra esté seca."},
    {"translation", "Where can I park my bicycle overnight?", "El aparcamiento nocturno de bicicletas está junto al ascensor sur."},
    {"translation", "¿A qué hora sale el último ferry?", "The final boat to the island departs at nine in the evening."},
    {"translation", "¿Cómo prefiero que revisen mis cambios de código?", "I prefer code reviews with one small pull request at a time."},
    {"translation", "¿Dónde guardamos la copia de las llaves?", "The spare keys are kept in a tin above the refrigerator."},
    {"paraphrase", "How can I recover a deleted photo?", "Trashed pictures stay in the recycle bin for thirty days."},
    {"paraphrase", "Which tool do we use to format Python?", "Ruff handles automatic source style in our .py files."},
    {"paraphrase", "What should I do if a shipment goes missing?", "Report a lost parcel to the courier within 48 hours."},
    {"paraphrase", "How often does the automatic backup run?", "A snapshot of the database is taken every six hours."},
    {"paraphrase", "How do we stop duplicate order submissions?", "Checkout retries reuse the same idempotency key to prevent double purchases."},
    {"paraphrase", "Which seat do I like on flights?", "I always pick the aisle when travelling by plane."},
    {"literal", "What did ORB-731 fix?", "ORB-731 fixed a missing cursor on external monitors."},
    {"literal", "Where are the violin strings stored?", "Extra violin strings are stored in the green drawer."},
    {"literal", "How is the release manifest signed?", "The release manifest is signed by a hardware token."},
    {"literal", "What is the pottery workshop schedule?", "The pottery workshop schedule is Friday evenings."},
    {"near miss", "How do I replace a broken bicycle chain?", {}},
    {"near miss", "How many passengers can the ferry carry?", {}},
    {"near miss", "Who manufactures the airplane engines?", {}},
    {"near miss", "What is the refund policy for returned orders?", {}},
    {"near miss", "What is the syntax for Python generators?", {}},
    {"near miss", "Which oven temperature should I use to bake basil bread?", {}},
    {"near miss", "What is the guest network upload speed?", {}},
    {"near miss", "When was the violin last tuned?", {}},
    {"unrelated", "What causes the northern lights?", {}},
    {"unrelated", "How do I calculate compound interest?", {}},
    {"unrelated", "Write a short poem about autumn.", {}},
    {"unrelated", "Why do cats purr when content?", {}},
    {"unrelated", "Translate this paragraph into Japanese.", {}},
    {"unrelated", "How do I measure a running route?", {}},
    {"unrelated", "¿Cuál es la capital de Perú?", {}},
    {"unrelated", "Explain how ocean tides work.", {}}
};

QByteArray cli(const QStringList &args, const QByteArray &input = {})
{
    QProcess process;
    process.start(CLI_PATH, args);
    if (!process.waitForStarted())
        qFatal("Could not launch CLI");
    if (!input.isEmpty())
        process.write(input);
    process.closeWriteChannel();
    if (!process.waitForFinished(30000) || process.exitStatus() != QProcess::NormalExit || process.exitCode())
        qFatal("CLI failed: %s", process.readAllStandardError().constData());
    return process.readAllStandardOutput();
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (argc != 2)
        qFatal("Supply a folder containing gemma.gguf and granite.gguf");
    TestStore f;
    if (!f.opened || f.env.root().isEmpty())
        return 1;
    const auto folder = f.env.root();
    qputenv("CODEX_HOME", (folder + "/codex").toUtf8());
    qputenv("CLAUDE_CONFIG_DIR", (folder + "/claude").toUtf8());
    qunsetenv("BRAIN_EXTRACTING");
    QStringList ids;
    for (const auto &item : cases) {
        if (item.answer.isEmpty()) {
            ids << QString();
            continue;
        }
        auto note = f.store->create(draft(item.answer, "general"), theUser());
        if (!note)
            qFatal("Fixture setup failed");
        ids << note->id;
    }
    QJsonArray results;
    for (QString mode : {"keyword", "gemma", "granite"}) {
        if (mode != "keyword") {
            const auto model = lookup(mode);
            const auto source = QDir(app.arguments()[1]).filePath(mode + ".gguf");
            if (!verified(model, source) || !QDir().mkpath(QFileInfo(model.path()).absolutePath())
                || !QFile::link(source, model.path()))
                qFatal("Stage the verified model weights first");
        }
        if (!f.store->setSetting("model", mode) || activeModel(f.db) != mode)
            qFatal("Model selection failed");
        const auto count = QJsonDocument::fromJson(cli({"reindex", "--json"})).object()["embedded"].toInt(-1);
        if (count != (mode == "keyword" ? 0 : ids.size() - ids.count(QString())))
            qFatal("Unexpected index size");
        for (int i = 0; i < cases.size(); ++i) {
            const auto &item = cases.at(i);
            auto hits = QJsonDocument::fromJson(cli({"search", item.question, "--cwd", folder, "--json"}));
            if (!hits.isArray())
                qFatal("Invalid search result");
            QStringList found;
            for (const auto &hit : hits.array())
                found << hit.toObject()["id"].toString();
            const QJsonObject payload{{"cwd", folder}, {"session_id", mode + QString::number(i)},
                                      {"prompt", item.question}};
            auto out = cli({"hook", "prompt", "--agent", "codex"}, QJsonDocument(payload).toJson());
            if (!out.isEmpty() && !QJsonDocument::fromJson(out).isObject())
                qFatal("Invalid hook response");
            results.append(QJsonObject{{"mode", mode}, {"group", item.group}, {"query", item.question},
                {"positive", !ids[i].isEmpty()}, {"rank", found.indexOf(ids[i]) + 1}, {"hits", found.size()},
                {"injected", !out.isEmpty()}, {"correct", !ids[i].isEmpty() && out.contains(ids[i].toUtf8())}});
        }
    }
    QTextStream(stdout) << QJsonDocument(results).toJson();
}
