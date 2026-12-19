#pragma once
#include "models.h"
#include <QClipboard>
#include <QDir>
#include <QGuiApplication>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QThread>
#include <QTimer>
#include <atomic>
#include <brain/imports.h>
#include <brain/store.h>

using namespace brain;
class Window : public QObject
{
    Q_OBJECT
    Database db;
    Store store{db};
    QNetworkAccessManager network;
    QNetworkReply *reply = nullptr;
    QFile partial;
    std::atomic<bool> pause{false};
    QThread *worker = nullptr;
    int queryId = 0;
    bool dirtyIndex = false;
    void fail(const QString &msg) { emit notice(msg); }
    template <class T> bool ok(const Result<T> &r)
    {
        if (!r)
            fail(r.message());
        return r.ok();
    }
    void index(QString id)
    {
        if (id == "keyword")
            return;
        if (worker) {
            dirtyIndex = true;
            return;
        }
        pause = false;
        dirtyIndex = false;
        emit activity("Indexing memories", true);
        worker = QThread::create([this, id] {
            Database d;
            auto opened = d.open(Paths::fromEnvironment().databasePath());
            Result<int> result =
                opened ? indexNotes(d, id,
                                    [this](int i, int total) {
                                        emit activity(QString("Indexing %1 of %2").arg(i + 1).arg(total), true);
                                        return !pause.load();
                                    })
                       : Result<int>(opened);
            QString error;
            if (!result)
                error = result.message();
            else if (!pause) {
                auto r = Store(d).setSetting("model", id);
                if (!r)
                    error = r.message();
            }
            QMetaObject::invokeMethod(this, [this, error, id] {
                worker->wait();
                worker->deleteLater();
                worker = nullptr;
                emit activity("", false);
                if (!error.isEmpty())
                    fail(error);
                else if (!pause) {
                    emit modelChanged();
                    if (dirtyIndex)
                        index(id);
                }
            });
        });
        worker->start();
    }
    QVariantMap row(Proposal p)
    {
        auto obj = p.toJson();
        QJsonObject target;
        if (p.targetId) {
            auto old = store.get(*p.targetId);
            if (old)
                target = old->toJson();
        }
        obj["previous"] = target;
        auto fields = p.fields.toJson();
        for (auto k : {"title", "body", "kind", "area", "sensitivity", "keywords"})
            obj[k] = fields.contains(k) ? fields.value(k) : target.value(k);
        return obj.toVariantMap();
    }

  public:
    ~Window()
    {
        pause = true;
        if (worker) {
            worker->wait();
            delete worker;
        }
        for (auto thread : findChildren<QThread *>())
            thread->wait();
    }
    Outcome open() { return db.open(Paths::fromEnvironment().databasePath()); }
    Q_INVOKABLE QString active() { return activeModel(db); }
    Q_INVOKABLE bool downloaded(QString id)
    {
        auto m = lookup(id);
        return !m.id.isEmpty() && QFileInfo(m.path()).size() == m.size;
    }
    Q_INVOKABLE QString rules()
    {
        auto result = Scopes(db).rules();
        QStringList lines;
        if (result)
            for (auto &r : *result)
                lines << r.pattern + "   →   " + r.areasAllowed.join(", ") +
                             (r.allowPrivate ? "   + private" : "") +
                             (r.areasDenied.isEmpty() ? "" : "   excludes " + r.areasDenied.join(", "));
        return lines.join("\n") + "\nOther folders   →   prefs, general";
    }
    Q_INVOKABLE int pending()
    {
        auto p = store.proposals();
        return p ? p->size() : 0;
    }
    Q_INVOKABLE QVariantList browse(bool inbox, QString status, QString query)
    {
        ++queryId;
        QVariantList rows;
        if (inbox) {
            auto p = store.proposals();
            if (ok(p))
                for (auto &item : *p)
                    rows.append(row(item));
            return rows;
        }
        MemoryFilter f;
        auto parsed = parseMemoryStatus(status);
        if (!parsed)
            return rows;
        f.status = *parsed;
        if (!query.isEmpty() && status == "active") {
            SearchRequest r;
            r.scope = ScopeDecision::everything();
            r.includePrivate = r.includeSealed = true;
            r.limit = 200;
            r.query = query;
            auto found = Search(db).run(r);
            if (ok(found))
                for (auto &m : *found) {
                    auto full = store.get(m.id);
                    if (full)
                        rows.append(full->toJson().toVariantMap());
                }
            if (active() != "keyword")
                semantic(r, queryId);
        } else {
            auto list = store.list(f);
            if (ok(list))
                for (auto &m : *list)
                    rows.append(m.toJson().toVariantMap());
        }
        return rows;
    }
    void semantic(SearchRequest r, int generation)
    {
        // Show keyword results immediately. Only the latest request may replace them.
        QTimer::singleShot(160, this, [this, r, generation] {
            if (generation != queryId)
                return;
            auto thread = QThread::create([this, r, generation] {
                Database d;
                if (!d.open(Paths::fromEnvironment().databasePath(), {Database::Mode::ReadOnly, 100}))
                    return;
                auto hits = hybrid(d, r);
                if (!hits)
                    return;
                QVariantList rows;
                Store s(d);
                for (auto &m : *hits) {
                    auto full = s.get(m.id);
                    if (full)
                        rows.append(full->toJson().toVariantMap());
                }
                QMetaObject::invokeMethod(this, [this, generation, rows] {
                    if (generation == queryId)
                        emit ranked(rows);
                });
            });
            thread->setParent(this);
            connect(thread, &QThread::finished, thread, &QObject::deleteLater);
            thread->start();
        });
    }
    Q_INVOKABLE bool apply(QString op, QString id, int rev, QVariantMap map)
    {
        auto fields = MemoryFields::fromJson(QJsonObject::fromVariantMap(map));
        if (!ok(fields))
            return false;
        bool success = false;
        auto who = Actor::user();
        if (op == "accept")
            success = ok(store.accept(id, who, *fields));
        else if (op == "reject")
            success = ok(store.reject(id, who));
        else if (op == "archive")
            success = ok(store.archive(id, rev, who));
        else if (op == "restore")
            success = ok(store.restore(id, who, rev));
        else if (op == "replace")
            success = ok(store.supersede(id, rev, *fields, who));
        else if (op == "save")
            success = id.isEmpty() ? ok(store.create(*fields, who)) : ok(store.update(id, rev, *fields, who));
        else if (op == "rollback")
            success = ok(undoImport(db, id));
        if (success && op != "reject" && op != "archive" && op != "rollback")
            index(active());
        return success;
    }
    Q_INVOKABLE bool acceptMany(QStringList ids)
    {
        Transaction tx(db);
        if (!tx.status()) {
            fail(tx.status().message());
            return false;
        }
        for (auto &id : ids)
            if (!ok(store.accept(id, Actor::user())))
                return false;
        auto done = tx.commit();
        if (!done) {
            fail(done.message());
            return false;
        }
        index(active());
        return true;
    }
    Q_INVOKABLE void copy(QString action)
    {
        auto cli = "'" + (QCoreApplication::applicationDirPath() + "/brain-cli").replace("'", "'\\''") + "'";
        auto prompt = action == "install"
                          ? "Run " + cli + " doctor, then " + cli +
                                " install --agent <your agent: codex or claude> --dry-run. Show me the changes "
                                "and wait for approval. Then install without --dry-run. In Codex guide me "
                                "through /hooks. Verify with a fresh session. Do not change permissions."
                      : action == "import"
                          ? "Preview a local import with " + cli +
                                " import --source <your agent: codex or claude> --limit 30 --dry-run. Report "
                                "counts only. After approval run without --dry-run. Leave all proposals in the "
                                "inbox. Never read or change the other provider's files."
                          : "Review this conversation for durable facts or decisions I stated. Search for "
                            "existing notes using " +
                                cli + " search. Propose only new facts or changes with " + cli +
                                " add TEXT --area AREA or update ID --rev REV --text TEXT. Never approve "
                                "anything. Report proposal IDs.";
        QGuiApplication::clipboard()->setText(prompt);
        emit notice("Prompt copied");
    }
    Q_INVOKABLE void stop()
    {
        pause = true;
        if (reply)
            reply->abort();
    }
    Q_INVOKABLE void model(QString id, QString op)
    {
        auto m = lookup(id);
        if (m.id.isEmpty() || reply || worker)
            return;
        auto path = m.path();
        if (op == "delete") {
            if (active() == id) {
                auto r = store.setSetting("model", "keyword");
                if (!r) {
                    fail(r.message());
                    return;
                }
            }
            if (!QFile::remove(path))
                fail("Could not delete model");
            emit modelChanged();
            return;
        }
        if (downloaded(id)) {
            if (!verified(m, path)) {
                fail("Checksum mismatch. Delete the damaged model first.");
                return;
            }
            index(id);
            return;
        }
        if (!Paths::ensureDir(QFileInfo(path).absolutePath())) {
            fail("Cannot create models directory");
            return;
        }
        partial.setFileName(path + ".part");
        if (!partial.open(QIODevice::ReadWrite | QIODevice::Append)) {
            fail(partial.errorString());
            return;
        }
        if (partial.size() >= m.size)
            partial.resize(0);
        auto offset = partial.size();
        QNetworkRequest request{QUrl(m.url)};
        if (offset)
            request.setRawHeader("Range", "bytes=" + QByteArray::number(offset) + "-");
        request.setTransferTimeout(60000);
        pause = false;
        reply = network.get(request);
        emit activity("Connecting to Hugging Face…", true);
        connect(reply, &QNetworkReply::readyRead, this, [this, m, offset]() mutable {
            int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (status != 200 && status != 206)
                return;
            if (status == 200 && offset) {
                partial.resize(0);
                offset = 0;
            }
            auto data = reply->readAll();
            if (partial.size() + data.size() > m.size || partial.write(data) != data.size()) {
                reply->abort();
                return;
            }
            emit activity(QString("Downloading %1%").arg(100 * partial.size() / m.size), true);
        });
        connect(reply, &QNetworkReply::finished, this, [this, m, path] {
            partial.close();
            QString error = reply->error() ? reply->errorString() : QString();
            reply->deleteLater();
            reply = nullptr;
            emit activity("", false);
            if (pause)
                return;
            if (!error.isEmpty()) {
                fail(error);
                return;
            }
            if (!verified(m, partial.fileName())) {
                partial.remove();
                fail("Checksum mismatch. Download discarded.");
                return;
            }
            if (!partial.rename(path)) {
                fail(partial.errorString());
                return;
            }
            emit modelChanged();
            index(m.id);
        });
    }
  signals:
    void notice(QString message);
    void activity(QString text, bool running);
    void modelChanged();
    void ranked(QVariantList rows);
};
