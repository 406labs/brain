#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <brain/database.h>
#include <brain/result.h>
#include <brain/types.h>
#include <functional>

namespace brain
{
// Two saved notes about the same thing, as they read when they were picked for a check.
struct NotePair {
    Memory a, b;
};

// Something the model found and the owner has not settled. It never changes a note by itself.
struct NoteFinding {
    qint64 id = 0;
    bool confirmed = false; // two separate reads agreed, or a chat gave evidence
    QString verdict; // conflict, outdated or duplicate
    Memory note;
    std::optional<Memory> other; // empty when a chat contradicted the note
    QString staleId;             // the side that no longer holds or can go; empty when neither is known
    QString reason;
    QString quote, otherQuote; // from note and other, or from the chat
    QString agent;
    qint64 at = 0;
    // An agent's recommendation, in settle()'s terms: "keep" or the id of the note to archive.
    QString advice, adviceWhy, adviceAgent;
};

// Finds saved notes that contradict each other, repeat each other or went out of date.
//
// Local rules in reconcile() compare wording, so they miss "merge when green" against "merge only
// when I say so". Here a local search picks each note's nearest neighbours and the learning model
// reads those pairs. Only notes that automatic recall can use are read: active, Normal, current and
// without files.
//
// A flagged pair is read again in a later batch, unmarked. On a real library about two in three real
// problems were flagged again and one in three false alarms, so only agreement makes a finding worth
// the owner's time. A pair flagged once stays a quiet hint on its notes. Settled pairs, and pairs
// with nothing wrong, are read again only after one of their notes changes.
//
// Notes can change while a model reads them, so every step looks them up again: before sending,
// before recording, before showing and before settling.
class NoteChecks
{
public:
    explicit NoteChecks(Database &db) : m_db(db) {}

    // On by default, and only ever active while learning is. Reads only.
    static bool enabled(Database &db);
    Outcome setEnabled(bool on);

    // Pairs to read: flagged ones first, then those with the newest notes. `total` gets the number left.
    // Pairs from a failed read come last, in smaller batches, after a pause that doubles each time.
    Result<QList<NotePair>> waiting(int limit, int *total = nullptr, qint64 now = 0);
    // Whether a note may still be sent, shown or changed because of a check: active, Normal, valid
    // today, without files or detected secrets, and worded as it was. Errors count as no.
    static bool unchanged(Database &db, const Memory &seen);
    static QJsonArray input(const QList<NotePair> &pairs);
    // Whether a reply has the agreed shape for this many pairs.
    static bool valid(const QJsonObject &reply, int pairs);
    // Stores one answer per pair. A finding without real evidence says nothing about its pair, which is
    // read again later. Pairs whose notes changed meanwhile are skipped.
    Outcome record(const QList<NotePair> &pairs, const QJsonObject &reply, const QString &agent, qint64 now);
    // The model gave no usable answer for these pairs.
    Outcome missed(const QList<NotePair> &pairs, const QString &agent, qint64 now);
    // A chat showed that a note no longer holds. A note the owner recently kept is left alone.
    Outcome recordChat(const Memory &note, const QString &quote, const QString &reason, const QString &agent,
                       qint64 now);

    // Confirmed findings that still hold: the notes are active, Normal and unchanged since.
    // With `hints`, also those flagged only once.
    Result<QList<NoteFinding>> open(bool hints = false);
    // choice is "keep" or the id of the note to archive. Revisions are those the owner saw.
    Outcome settle(qint64 id, const QString &choice, int noteRev, int otherRev = 0);
    // Takes back a "keep". False if the finding is gone, for example because a note changed since.
    Result<bool> reopen(qint64 id);
    // Records what an agent recommends for an open finding, replacing an earlier recommendation. The
    // notes stay as they are: only settle() acts. It lasts until either note gets a new revision, even
    // one that restores the old text.
    Outcome advise(qint64 id, const QString &choice, const QString &why, const QString &agent);
    // Counts, and findings by note id and title for the CLI. With `allows`, only findings whose notes
    // are all in accepted areas; `outside` counts the rest.
    Result<QJsonObject> status(const std::function<bool(const QString &area)> &allows = {});
    // A short warning for each of these notes that has an open finding. Reads only. It names the other
    // note only if `allows` accepts that note's area.
    static QHash<QString, QString> warnings(Database &db, const QStringList &ids,
                                            const std::function<bool(const QString &area)> &allows);

private:
    Database &m_db;
};
} // namespace brain
