#pragma once
#include <QCryptographicHash>
#include <QFileInfo>
#include <brain/paths.h>
#include <brain/search.h>
#include <functional>
namespace brain
{
struct Model {
    QString id, url, sha;
    qint64 size;
    QString embeddingKey() const { return id + "-q8-v1"; }
    QString path() const { return Paths::fromEnvironment().dataDir() + "/models/" + id + ".gguf"; }
    QString socket() const
    {
        const auto paths = Paths::fromEnvironment();
        auto key = QCryptographicHash::hash(path().toUtf8(), QCryptographicHash::Sha256).toHex().left(12);
        return paths.cacheDir() + "/" + key + ".sock";
    }
};
inline const QList<Model> catalog{
    {"gemma",
     "https://huggingface.co/ggml-org/embeddinggemma-2-GGUF/resolve/6ea3e3a309d12a4779cfda98b8c19800d2d5da71/"
     "embeddinggemma-2-Q8_0.gguf",
     "2188ac1deca4b77dffefd603c2776a9d76d9d74ec01841392982ebb840b09135", 309855456},
    {"granite",
     "https://huggingface.co/mykor/granite-embedding-97m-multilingual-r2-GGUF/resolve/"
     "45ce642d3fab2033d167ec09641a159010f7d9d9/granite-embedding-97M-multilingual-r2-Q8_0.gguf",
     "25155b89638e501ac33495fa278d551d7545e1e2f62722a499bba1f064c080f2", 115061088}};
inline Model lookup(QString id)
{
    for (const auto &m : catalog)
        if (m.id == id)
            return m;
    return {};
}
inline bool verified(const Model &m, QString path)
{
    QFile f(path);
    if (m.id.isEmpty() || !f.open(QIODevice::ReadOnly) || f.size() != m.size)
        return false;
    QCryptographicHash h(QCryptographicHash::Sha256);
    return h.addData(&f) && h.result().toHex() == m.sha;
}
QString activeModel(Database &);
Result<QList<SearchResult>> hybrid(Database &, SearchRequest, int timeout = 180);
Result<int> indexNotes(Database &, QString, std::function<bool(int, int)> progress = {});
} // namespace brain
