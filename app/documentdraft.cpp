#include "documentdraft.h"
#include <QCryptographicHash>
#include <QDirIterator>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QSaveFile>
#include <QTextDocument>
#include <QThread>
#include <algorithm>
#include <brain/paths.h>
#include <cstdio>

using namespace brain;
namespace {
constexpr qint64 mb = 1024 * 1024;
constexpr int maxText = 250000;
constexpr int maxFiles = 64;
constexpr int maxEntries = 10000;

struct Source {
    QString path, name;
};

bool link(const QFileInfo &info)
{
    return info.isSymLink() || info.isJunction() || info.isAlias();
}

bool supported(const QString &ext)
{
    static const QSet<QString> formats{"png", "jpg", "jpeg", "pdf", "html", "htm", "txt", "md", "csv", "json"};
    return formats.contains(ext);
}

struct Batch {
    QList<Source> inputs;
    int ignored = 0, unavailable = 0, duplicate = 0, overSize = 0, overflow = 0;
    bool folder = false;
    QString error;

    void collect(const QList<QUrl> &urls)
    {
        QList<Source> stack;
        for (const auto &url : urls) {
            if (!url.isLocalFile() || !url.host().isEmpty() || !QDir::isAbsolutePath(url.toLocalFile())) {
                ++unavailable;
                continue;
            }
            const auto path = QDir::cleanPath(url.toLocalFile());
            stack.prepend({path, QFileInfo(path).fileName()});
        }
        int visited = 0;
        while (!stack.isEmpty()) {
            if (QThread::currentThread()->isInterruptionRequested())
                return;
            const Source source = stack.takeLast();
            QFileInfo info(source.path);
            if (info.fileName().startsWith('.') || link(info) || info.isBundle() || info.isHidden()) {
                ++ignored;
            } else if (!info.isReadable()) {
                ++unavailable;
            } else if (info.isDir()) {
                folder = true;
                if (info.isRoot() || source.name.isEmpty()) {
                    error = "Choose a folder inside the drive.";
                    return;
                }
                QDirIterator entries(source.path, QDir::AllEntries | QDir::NoDotAndDotDot);
                while (entries.hasNext()) {
                    if (QThread::currentThread()->isInterruptionRequested())
                        return;
                    if (++visited > maxEntries) {
                        error = "This folder is too large to scan. Choose a smaller subfolder.";
                        return;
                    }
                    entries.next();
                    stack.append(Source{entries.filePath(), source.name + '/' + entries.fileName()});
                }
            } else if (info.isFile() && supported(info.suffix().toLower())) {
                inputs.append(source);
            } else {
                ++ignored;
            }
        }
        if (folder)
            std::stable_sort(inputs.begin(), inputs.end(), [](const Source &a, const Source &b) {
                return a.name < b.name;
            });
    }

    QString summary(int total) const
    {
        if (!error.isEmpty())
            return error;
        QStringList parts;
        if (overflow) parts << QString("%1 over the %2-file limit").arg(overflow).arg(maxFiles);
        if (overSize) parts << QString("%1 too large (20 MiB each, 64 MiB total)").arg(overSize);
        if (unavailable) parts << QString("%1 unreadable or empty").arg(unavailable);
        if (ignored) parts << QString("%1 unsupported or linked").arg(ignored);
        if (duplicate) parts << QString("%1 already attached").arg(duplicate);
        if (parts.isEmpty())
            return inputs.isEmpty() ? QString("No supported files found in this folder.") : QString();
        return QString("%1 attached · ").arg(total) + parts.join(" · ");
    }
};

class LocalHtml : public QTextDocument {
    // A dropped page must never fetch linked images or stylesheets.
    QVariant loadResource(int, const QUrl &) override { return {}; }
};

Result<Document> readDocument(const Source &source)
{
    QFileInfo info(source.path);
    if (!info.isFile() || link(info))
        return Outcome::error("File no longer available.");
    const auto limit = 20 * mb;
    QFile input(info.filePath());
    if (!input.open(QIODevice::ReadOnly))
        return Outcome::error("Check that the file is available on this device.");
    Document file;
    file.name = source.name;
    file.bytes = input.read(limit + 1);
    file.size = file.bytes.size();
    if (file.size == 0 || file.size != info.size() || file.size > limit || input.error() != QFile::NoError)
        return Outcome::error("The file is empty or could not be fully read.");
    file.digest = QCryptographicHash::hash(file.bytes, QCryptographicHash::Sha256).toHex();
    return file;
}

void extractText(Document &file)
{
    const QString ext = QFileInfo(file.name).suffix().toLower();
    const bool image = ext == "png" || ext == "jpg" || ext == "jpeg";
    const bool pdf = ext == "pdf";
    const bool html = ext == "html" || ext == "htm";
    if (image || pdf) {
#ifdef Q_OS_MACOS
        readAppleDocument(file, pdf);
#endif
    } else {
        file.text = QString::fromUtf8(file.bytes.first(qMin(file.size, qint64(maxText * 4))));
        file.partial = file.size > maxText * 4;
        if (file.text.contains(QChar::Null))
            file.text.clear();
        else if (html) {
            LocalHtml page;
            page.setHtml(file.text);
            file.text = page.toPlainText();
        }
    }
    file.text = file.text.trimmed();
    file.partial |= file.text.size() > maxText;
    file.text.truncate(maxText);
    file.searchable = !file.text.isEmpty();
}
} // namespace

DocumentDraft::~DocumentDraft()
{
    for (auto thread : findChildren<QThread *>()) {
        thread->requestInterruption();
        thread->wait();
    }
}

void DocumentDraft::stopReading()
{
    ++generation;
    for (auto thread : findChildren<QThread *>())
        thread->requestInterruption();
    remaining = 0;
    feedback = "Stopped reading. Completed files are still attached.";
    emit changed();
}

void DocumentDraft::reset(QString id)
{
    if (busy())
        stopReading();
    feedback.clear();
    memoryId = id;
    files.clear();
    original.clear();
    if (!id.isEmpty()) {
        auto loaded = documents.list(id);
        if (loaded) {
            files = loaded.take();
            for (const auto &file : files)
                original.insert(file.id, file.name);
        } else {
            feedback = loaded.message();
        }
    }
    emit changed();
}

QVariantList DocumentDraft::rows() const
{
    QVariantList rows;
    for (const auto &file : files)
        rows << QVariantMap{{"fileId", QString::number(file.id)}, {"name", file.name}, {"basename", file.name.section('/', -1)},
                            {"size", QLocale().formattedDataSize(file.size)},
                            {"searchable", file.searchable}, {"partial", file.partial}};
    return rows;
}

QVariantMap DocumentDraft::links()
{
    QVariantMap result;
    auto links = documents.related(memoryId);
    if (!links) {
        emit notice(links.message());
        return result;
    }
    for (auto it = links->cbegin(); it != links->cend(); ++it) {
        QStringList ids;
        for (auto id : it.value()) ids << QString::number(id);
        result.insert(QString::number(it.key()), ids);
    }
    return result;
}

QString DocumentDraft::message() const
{
    if (remaining < 0)
        return "Looking for files on this device…";
    return busy() ? QString("Reading files on this device… %1 left").arg(remaining) : feedback;
}

QStringList DocumentDraft::names() const
{
    QStringList list;
    for (const auto &file : files)
        list << file.name;
    return list;
}

QStringList DocumentDraft::folders() const { return brain::folders::all(names()); }

QString DocumentDraft::move(int index, QString folder)
{
    if (busy() || index < 0 || index >= files.size())
        return {};
    const auto target = brain::folders::resolve(names(), folder, true);
    if (!target)
        return target.message();
    auto &name = files[index].name;
    const auto base = name.section('/', -1);
    name = target->isEmpty() ? base : *target + '/' + base;
    feedback.clear();
    emit changed();
    return {};
}

void DocumentDraft::add(QList<QUrl> urls, std::optional<QString> folder)
{
    if (urls.isEmpty() || busy())
        return;
    feedback.clear();
    remaining = -1;
    emit changed();
    qint64 available = 64 * mb;
    QHash<QString, QString> known;
    for (const auto &file : files) {
        known.insert(file.digest, file.name);
        available -= file.size;
    }
    // A loose file would otherwise split a saved collection from its folder name.
    const auto top = memoryId.isEmpty() ? QString() : brain::folders::top(original.values());
    auto thread = QThread::create([this, urls, known, available, folder, top, token = generation]() mutable {
        Batch batch;
        batch.collect(urls);
        for (auto &source : batch.inputs) {
            const auto parent = folder ? *folder : source.name.contains('/') ? QString() : top;
            if (!parent.isEmpty())
                source.name.prepend(parent + '/');
        }
        int left = batch.inputs.size();
        for (const auto &source : std::as_const(batch.inputs)) {
            if (!batch.error.isEmpty())
                break;
            if (QThread::currentThread()->isInterruptionRequested())
                return;
            if (known.size() >= maxFiles) {
                batch.overflow = left;
                break;
            }
            QMetaObject::invokeMethod(this, [this, token, left] {
                if (token == generation) {
                    remaining = left;
                    emit changed();
                }
            });
            --left;
            if (QFileInfo(source.path).size() > 20 * mb) {
                ++batch.overSize;
                continue;
            }
            auto result = readDocument(source);
            if (!result) {
                ++batch.unavailable;
                continue;
            }
            const auto digest = result->digest;
            const auto name = result->name;
            if (known.contains(digest)) {
                ++batch.duplicate;
                if (name.contains('/') && known.value(digest) == name.section('/', -1)) {
                    known[digest] = name;
                    QMetaObject::invokeMethod(this, [this, token, digest, name] {
                        if (token != generation) return;
                        for (auto &file : files)
                            if (file.digest == digest)
                                file.name = name;
                        emit changed();
                    });
                }
                continue;
            }
            if (result->size > available) {
                ++batch.overSize;
                continue;
            }
            // Repeated drops should not re-run OCR on the same bytes.
            known.insert(digest, name);
            available -= result->size;
            extractText(result.value());
            QMetaObject::invokeMethod(this, [this, token, file = result.take()] {
                if (token != generation) return;
                files << file;
                emit attached();
                emit changed();
            });
        }
        QMetaObject::invokeMethod(this, [this, token, message = batch.summary(known.size())] {
            if (token != generation) return;
            remaining = 0;
            feedback = message;
            emit changed();
        });
    });
    thread->setParent(this);
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void DocumentDraft::remove(int index)
{
    if (busy() || index < 0 || index >= files.size())
        return;
    files.removeAt(index);
    feedback.clear();
    emit changed();
}

QString DocumentDraft::preview(int index)
{
    if (index < 0 || index >= files.size())
        return {};
    const auto &file = files.at(index);
    if (!file.id)
        return file.text;
    auto text = documents.text(memoryId, file.id);
    if (!text)
        emit notice(text.message());
    return text ? *text : QString();
}

void DocumentDraft::saveCopy(int index, QUrl destination)
{
    if (index < 0 || index >= files.size() || !destination.isLocalFile())
        return;
    const auto &file = files.at(index);
    auto bytes = file.id ? documents.bytes(memoryId, file.id) : Result<QByteArray>(file.bytes);
    QSaveFile out(destination.toLocalFile());
    if (!bytes || !out.open(QIODevice::WriteOnly) || out.write(*bytes) != bytes->size() || !out.commit())
        emit notice("Could not save the file. Choose another location.");
    else
        emit notice("Copy saved.");
}

Result<Memory> DocumentDraft::save(QString id, int rev, MemoryFields fields)
{
    if (id != memoryId || busy())
        return Outcome::error("Wait for files to finish loading before saving.");
    return documents.save(id, rev, fields, original, files);
}

int attachFilesFromInput()
{
    const auto reply = [](const QJsonObject &result) {
        const auto line = QJsonDocument(result).toJson(QJsonDocument::Compact) + '\n';
        std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
        return result.contains("error") ? 1 : 0;
    };
    QFile input;
    if (!input.open(stdin, QIODevice::ReadOnly))
        return 1;
    const auto request = QJsonDocument::fromJson(input.readAll()).object();
    QList<QUrl> urls;
    for (const auto &path : request["paths"].toArray())
        urls << QUrl::fromLocalFile(path.toString());
    const auto id = request["memory"].toString();
    if (id.isEmpty() || urls.isEmpty())
        return reply({{"error", "Nothing to attach."}});
    Database db;
    const auto opened = db.open(Paths::fromEnvironment().databasePath(), {Database::Mode::ReadWrite, 3000});
    if (!opened)
        return reply({{"error", opened.message()}});
    const auto memory = Store(db).get(id);
    if (!memory)
        return reply({{"error", memory.message()}});
    DocumentDraft draft(db);
    draft.reset(id);
    const auto before = draft.rows();
    QEventLoop loop;
    QObject::connect(&draft, &DocumentDraft::changed, &loop, [&] {
        if (!draft.busy())
            loop.quit();
    });
    draft.add(urls, request.contains("folder") ? std::optional<QString>(request["folder"].toString()) : std::nullopt);
    if (draft.busy())
        loop.exec();
    if (draft.rows() == before)
        return reply({{"error", draft.message().isEmpty() ? QString("Nothing to attach.") : draft.message()}});
    MemoryFields fields;
    fields.body = memory->body; // files alone leave the note as it is, but seal it
    const auto notice = draft.message();
    const auto saved = draft.save(id, memory->rev, fields);
    return reply(saved ? QJsonObject{{"notice", notice}} : QJsonObject{{"error", saved.message()}});
}
