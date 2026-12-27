#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <brain/clock.h>
#include <brain/database.h>
#include <brain/result.h>

namespace brain
{
// An audit compares the library with the real world: repositories, releases, installed apps. The
// background learner can't do that, because its model gets no tools. So a capable agent does the
// reading and checking, following auditPrompt(), and Brain supplies the notes and applies the result.

// The instructions for the agent. `cli` is the command to call Brain with, already quoted.
// Automatic runs have nobody to ask, so they fix what is clear and leave the rest in Activity.
QString auditPrompt(const QString &cli, bool automatic);

// Whether a model may apply an audit. The small models behind learning are refused by name.
Outcome checkAuditModel(const QString &model);

// Where to look: notes per area, near-identical pairs and links that lead nowhere. Both reads cover
// every project, except those the owner excluded. Sealed notes never appear and private ones only
// with `allowPrivate`; `withheld` counts the rest.
Result<QJsonObject> auditOverview(Database &db, bool allowPrivate);
// Active notes in full, in this area and below. An empty area means all of them.
Result<QJsonArray> auditNotes(Database &db, const QString &area, bool allowPrivate);

// Learned suggestions wait in Activity when the learner's small model can't be trusted to save them, for
// example from threads that only agents read. A strong agent decides these, so the owner doesn't have to.
// This is the prompt for that. It reads only the suggestions, so it can run far more often than an audit.
QString suggestionsPrompt(const QString &cli);
// The oldest suggestions an agent may decide, each with the saved notes it resembles, and the newest
// findings of NoteChecks with their notes in full. `for_user` counts the rest: imports, preferences,
// and whatever is private or needs the owner's own decision.
Result<QJsonObject> auditSuggestions(Database &db);

struct AuditRun {
    QString agent, model;
    QString why;            // the owner's approval; not needed for a dry run or an automatic one
    bool automatic = false; // nobody approved the plan
    bool allowPrivate = false; // the agent was shown private notes too
    bool dryRun = false;    // report what would happen and change nothing
};

// Changes one automatic run may ask for. More than this suggests a mistake, or a first cleanup that
// the owner should see.
constexpr int kAutomaticAuditLimit = 50;

// Reads a plan. Unlike Qt's parser, it refuses a property given twice: Qt keeps one and drops the other,
// which could be the text of a merge.
Result<QJsonObject> parseAuditPlan(const QByteArray &json);

// Applies {"findings":[{"why","changes":[{"id","rev","action":"archive"|"update","fields","duplicate_of"}]}]}.
// `duplicate_of` {"id","rev"} names the note that makes an archived one redundant. The archive only
// happens while that note is still as it was read.
//
// Each finding is saved completely or not at all, so a merge can't archive a duplicate and then lose
// the text meant for the note that stays. A finding whose notes changed since they were read is
// skipped, and so is one that would move private text into a Normal note. A plan with an unknown property or an empty value is refused outright. Everything saved belongs to one batch that undoBatch() reverses.
//
// An automatic run saves a finding only if none of its changes needs the owner's decision. Otherwise
// a single change waits in Activity. Changes that depend on another note, such as a merge, are left to
// the agent's report, because Activity decides each suggestion on its own and later. It also leaves
// alone what the owner has already decided: notes they restored, audits they undid or dismissed, and notes with a pending suggestion.
Result<QJsonObject> applyAudit(Database &db, const QJsonObject &plan, const AuditRun &run,
                               const Clock &clock = SystemClock::instance());

// Applies {"suggestions":[{"id","action":"save"|"dismiss"|"leave","why","fields"}],
// "checks":[{"check","action":"keep_both"|"leave","why","recommend"}]} to what auditSuggestions() offers.
// `fields` {"title","body","kind","keywords"} saves a suggestion in the agent's own words, which may turn a
// fixed bug into its lesson. The new text has to pass the same checks, or the suggestion stays as it was.
// A check whose notes need correcting goes through applyAudit() instead: the finding ends with the text.
// undoBatch() archives what was saved, and returns what was dismissed, reworded or kept to Activity, where it then
// stays for the owner. What a run leaves is the owner's too.
Result<QJsonObject> decideSuggestions(Database &db, const QJsonObject &plan, const AuditRun &run,
                                      const Clock &clock = SystemClock::instance());
} // namespace brain
