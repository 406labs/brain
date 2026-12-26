#pragma once

#include <QString>

namespace brain::t3
{
// T3 Code's own database. T3CODE_HOME moves it, as it does for T3 Code.
QString databasePath();

// The T3 thread that runs an agent's session, or an empty string when T3 Code doesn't know it.
// `driver` is T3's name for the agent. Never writes to T3's database.
QString threadFor(const QString &driver, const QString &session);

// "ok", "not found" without T3 Code, or why its threads can't be read.
QString status();
} // namespace brain::t3
