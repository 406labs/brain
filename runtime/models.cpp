#include "models.h"
#include <QCoreApplication>
#include <QLocalSocket>
#include <QProcess>
#include <QThread>
#include <brain/store.h>
namespace brain
{
QString activeModel(Database &db)
{
    auto key = Store(db).setting("model");
    if (key) {
        auto m = lookup(*key);
        if (!m.id.isEmpty() && QFileInfo(m.path()).size() == m.size)
            return m.id;
    }
    return "keyword";
}
namespace
{
class Client : public Embedder
{
    Model m;

  public:
    explicit Client(QString id) : m(lookup(id)) {}
    QString modelId() const override { return m.embeddingKey(); }
    std::optional<std::vector<float>> embed(const QString &text, const QDeadlineTimer &d) override
    {
        return send(text, d, false);
    }
    std::optional<std::vector<float>> send(QString text, const QDeadlineTimer &d, bool note)
    {
        if (m.id.isEmpty() || !Paths::fromEnvironment().ensureCacheDir())
            return {};
        if (m.id == "gemma")
            text.prepend(note ? "title: none | text: " : "task: search result | query: ");
        QLocalSocket sock;
        bool started = false;
        while (!d.hasExpired()) {
            if (QFileInfo::exists(m.socket())) {
                sock.connectToServer(m.socket());
                if (sock.waitForConnected(qMin<qint64>(20, d.remainingTime())))
                    break;
            }
            sock.abort();
            if (!started) {
                QProcess proc;
                proc.setProgram(QCoreApplication::applicationDirPath() + "/brain-embed");
                proc.setArguments({m.id});
                proc.setStandardInputFile(QProcess::nullDevice());
                proc.setStandardOutputFile(QProcess::nullDevice());
                proc.setStandardErrorFile(QProcess::nullDevice());
                if (!proc.startDetached())
                    return {};
                started = true;
            }
            QThread::msleep(5);
        }
        if (d.hasExpired() || sock.write(text.left(20500).toUtf8().toBase64() + "\n") < 0)
            return {};
        sock.flush();
        while (!sock.canReadLine()) {
            if (d.hasExpired() || !sock.waitForReadyRead(d.remainingTime()))
                return {};
        }
        return embedding::decode(QByteArray::fromBase64(sock.readLine(16384)));
    }
};
} // namespace
Result<QList<SearchResult>> hybrid(Database &db, SearchRequest r, int timeout)
{
    Search search(db);
    SearchTuning tuning;
    tuning.focused = true;
    // A single uncommon word in a full question is often incidental. Keep the
    // lower threshold for terse lookups. Exact identifiers always qualify.
    if (r.mode == SearchMode::Injection && r.query.simplified().count(' ') >= 3)
        tuning.requireTwoKeywords = true;
    search.setTuning(tuning);
    QString id = activeModel(db);
    if (id == "keyword" || (r.mode == SearchMode::Injection &&
                            (timeout <= 0 || r.query.startsWith('/') || r.query.simplified().count(' ') < 3)))
        return search.run(r);
    Client client(id);
    tuning.cosineThreshold = id == "gemma" ? ModeValue{0.675, 0.78} : ModeValue{0.825, 0.85};
    tuning.semanticWindow = id == "gemma" ? 0.065 : 0.04;
    tuning.rrfK = 5;
    tuning.embedTimeoutMs = {3500, double(timeout)};
    search.setTuning(tuning);
    search.setEmbedder(&client);
    return search.run(r);
}
Result<int> indexNotes(Database &db, QString id, std::function<bool(int, int)> progress)
{
    if (id == "keyword")
        return 0;
    Client client(id);
    Store store(db);
    QStringList todo;
    {
        auto q = db.prepare(
            "SELECT m.id FROM memories m WHERE status='active' AND NOT EXISTS (SELECT 1 FROM embeddings e "
            "WHERE e.model_id=?1 AND e.memory_id=m.id AND e.content_hash=m.content_hash)");
        q.bind(1, client.modelId());
        while (q.next())
            todo << q.text(0);
        if (q.failed())
            return q.outcome();
    }
    int done = 0;
    for (auto &key : todo) {
        if (progress && !progress(done, todo.size()))
            return Outcome::error("Indexing paused");
        auto m = store.get(key);
        if (!m)
            return m.outcome();
        auto v = client.send(m->title + "\n" + m->body, QDeadlineTimer(6000), true);
        if (!v)
            return Outcome::error(
                "Embedding helper unavailable. Check the model file and local socket access.");
        auto result = store.putEmbedding(key, client.modelId(), m->contentHash, *v);
        if (!result)
            return result;
        ++done;
    }
    return done;
}
} // namespace brain
