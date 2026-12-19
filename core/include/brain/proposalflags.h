#pragma once

#include <QString>
#include <QStringList>

namespace brain {

// Flags on proposals are advice for the person reviewing the inbox. They never block a proposal,
// and their absence proves nothing.
namespace flags {

// "instruction-like": the text reads as an instruction to an agent.
QString instructionLike();

// "similar:<id>": an active memory in the same area shares most significant terms.
QString similarTo(const QString &memoryId);

// The memory id of a "similar:<id>" flag, or an empty string for any other flag.
QString similarId(const QString &flag);

} // namespace flags

// True when the text reads as an instruction to an agent, in English or Spanish: an imperative
// such as "always", "never", "ignore", "run", "siempre", "nunca", "ignora" or "ejecuta" at the
// start of a sentence, a mention of system prompts or tools, a shell command, or a URL.
bool looksLikeInstruction(const QString &text);

} // namespace brain
