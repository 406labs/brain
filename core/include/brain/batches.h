#pragma once

#include <brain/result.h>
#include <brain/types.h>

#include <QJsonObject>
#include <QStringList>

namespace brain {

class Database;
class Store;

// A batch is the work of one import, one learning run or one agent session. Receipts and undo work
// per batch, so the user can authorize, read and reverse it as a unit.
//
// The key is the import batch id when there is one, "session:<agent>/<session>" for an agent session,
// or empty when the proposal can't be traced to either.
QString batchKey(const Proposal &p);

// An optional name an agent gives its batch, such as "Slack import". Empty when unnamed.
QString batchLabel(Store &store, const QString &key);
// Not empty and no secrets; checked before anything is proposed.
Outcome checkBatchLabel(const QString &label);
Outcome setBatchLabel(Store &store, const QString &key, const QString &label);
// True once the batch was undone.
bool batchUndone(Store &store, const QString &key);

// How an accepted proposal was decided: "auto" (learning auto-save), "agent" (an agent accepted it
// on the user's behalf) or "user".
QString acceptedBy(Store &store, const Proposal &p);
// The reason an agent gave for saving on the user's behalf; empty when it didn't.
QString onBehalfWhy(Store &store, const Proposal &p);
// The decided reason an agent's accept on the user's behalf records, and its check (no secrets).
QString onBehalfReason(const QString &why);
Outcome checkOnBehalf(const QString &why);

// The note a conflict card's "Replace old" archived alongside this proposal's save, as
// {memory id, archived revision}; empty when there was none. Undo brings that note back.
Result<QStringList> conflictReplaced(Store &store, const QString &proposalId);

// Reverses a batch: pending suggestions are dismissed, and each saved change is undone unless the
// note changed since (those are listed as skipped). Adds move to Archive, edits go back to the
// previous text, replacements bring the old note back, and forgotten notes are restored.
// Import and learning batches keep their all-or-nothing rollback.
Result<QJsonObject> undoBatch(Database &db, const QString &key);

// Learned suggestions keep the batch they were learned in, so an agent that decides them across batches
// records its own run. undoBatch() takes its key.
struct DecisionRun {
    QString key, at, model;
    int saved = 0, dismissed = 0, keptBoth = 0;
    QStringList ids;  // suggestions, and note checks as "check/<id>"
    QStringList left; // it handed these to the owner, undecided
    bool undone = false;
};
Outcome recordDecisions(Store &store, const DecisionRun &run);
// Every such run, newest first. The owner has the last word on what an undone one
// decided and on what any of them left.
Result<QList<DecisionRun>> decisionRuns(Database &db);

} // namespace brain
