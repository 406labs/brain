#pragma once
#include <brain/documents.h>
#include <QObject>
#include <QUrl>
#include <QVariantList>

#ifdef Q_OS_MACOS
void readAppleDocument(brain::Document &file, bool pdf);
#endif

class DocumentDraft : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    brain::Documents documents;
    QString memoryId;
    QMap<qint64, QString> original;
    QList<brain::Document> files;
    QString feedback;
    int generation = 0;
    int remaining = 0;

public:
    explicit DocumentDraft(brain::Database &db) : documents(db) {}
    ~DocumentDraft() override;
    QVariantList rows() const;
    bool busy() const { return remaining != 0; }
    QString message() const;
    Q_INVOKABLE void reset(QString id);
    Q_INVOKABLE void add(QList<QUrl> urls);
    Q_INVOKABLE void stopReading();
    Q_INVOKABLE void remove(int index);
    Q_INVOKABLE QString preview(int index);
    Q_INVOKABLE QVariantMap links();
    Q_INVOKABLE void saveCopy(int index, QUrl destination);
    bool hasFiles() const { return !original.isEmpty() || !files.isEmpty(); }
    brain::Result<brain::Memory> save(QString id, int rev, brain::MemoryFields fields);
signals:
    void changed();
    void attached();
    void notice(QString message);
};
