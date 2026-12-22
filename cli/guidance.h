#pragma once
#include <QString>
#include <QStringList>

// What a hooked agent is told about Brain itself, as opposed to recalled notes.
namespace brain::guidance
{
enum class Intent { None, Save, Recall, Write };
struct Cue {
    Intent intent = Intent::None;
    QString noun;      // Write: "issue" or "PR"
    QStringList words; // Write: the forms a convention note may use for the noun
};

// How the agent's shell can run this executable: "brain" when PATH resolves to it.
QString command();
// "project/<name>" for a project folder, else empty.
QString projectArea(const QString &projectPath);
// Session-start text: the same for every allowed session-start budget, empty if it exceeds `limit`.
QString brief(const QString &command, const QString &area, bool learning, int limit);
Cue classify(const QString &prompt);
QString cueText(const Cue &cue, const QString &command, const QString &area);
} // namespace brain::guidance
