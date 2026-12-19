#include "models.h"
#include <QCoreApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QTimer>
#include <cmath>
#include <llama.h>
using namespace brain;
namespace
{
QByteArray compute(llama_model *model, llama_context *ctx, llama_batch_ext *batch, QByteArray input)
{
    const auto vocab = llama_model_get_vocab(model);
    std::vector<llama_token> tokens(input.size() + 32);
    int n = llama_tokenize(vocab, input.data(), input.size(), tokens.data(), tokens.size(), true, false);
    if (n <= 0)
        return {};
    if (n > 512) {
        tokens[511] = tokens[n - 1];
        n = 512;
    }
    llama_batch_ext_clear(batch);
    for (llama_pos i = 0; i < n; ++i) {
        auto idx = llama_batch_ext_add_token(batch, 0, tokens[i]);
        if (idx < 0)
            return {};
        llama_batch_ext_set_pos(batch, idx, &i);
        llama_batch_ext_set_output_embd(batch, idx, true);
    }
    llama_memory_clear(llama_get_memory(ctx), true);
    if (llama_process(ctx, LLAMA_PROCESS_TYPE_DECODE, batch))
        return {};
    auto e = llama_get_embeddings_seq(ctx, 0);
    if (!e)
        return {};
    std::vector<float> v(e, e + llama_model_n_embd_out(model));
    double norm = 0;
    for (float x : v)
        norm += x * x;
    if (!(norm > 0))
        return {};
    for (float &x : v)
        x /= std::sqrt(norm);
    return embedding::encode(v);
}
} // namespace
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    auto m = lookup(app.arguments().value(1));
    if (m.id.isEmpty())
        return 1;
    QLockFile lock(m.socket() + ".lock");
    lock.setStaleLockTime(0);
    if (!lock.tryLock() || !verified(m, m.path()))
        return 1;
    QLocalServer server;
    server.setSocketOptions(QLocalServer::UserAccessOption);
    QLocalServer::removeServer(m.socket());

    llama_backend_init();
    auto mp = llama_model_default_params();
    mp.n_gpu_layers = 99;
    auto model = llama_model_load_from_file(QFile::encodeName(m.path()).constData(), mp);
    if (!model)
        return 1;
    auto cp = llama_context_default_params();
    cp.n_ctx = cp.n_batch = cp.n_ubatch = 512;
    cp.n_threads = cp.n_threads_batch = 6;
    cp.embeddings = true;
    auto ctx = llama_init_from_model(model, cp);
    if (!ctx)
        return 1;
    auto batch = llama_batch_ext_init(ctx);
    if (!batch)
        return 1;
    if (!server.listen(m.socket()))
        return 1;
    QTimer idle;
    idle.setInterval(600000);
    QObject::connect(&idle, &QTimer::timeout, &app, &QCoreApplication::quit);
    idle.start();
    QObject::connect(&server, &QLocalServer::newConnection, [&] {
        while (auto s = server.nextPendingConnection()) {
            s->setReadBufferSize(128 * 1024);
            QObject::connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
            QTimer::singleShot(5000, s, &QLocalSocket::abort);
            auto receive = [&, s] {
                if (!s->canReadLine() || s->property("done").toBool())
                    return;
                s->setProperty("done", true);
                auto input = QByteArray::fromBase64(s->readLine().trimmed());
                if (!QFileInfo::exists(m.path()) || input.isEmpty()) {
                    s->abort();
                    return;
                }
                idle.start();
                s->write(compute(model, ctx, batch, input).toBase64() + "\n");
                s->disconnectFromServer();
            };
            QObject::connect(s, &QLocalSocket::readyRead, s, receive);
            receive();
        }
    });
    int result = app.exec();
    server.close();
    llama_batch_ext_free(batch);
    llama_free(ctx);
    llama_model_free(model);
    llama_backend_free();
    return result;
}
