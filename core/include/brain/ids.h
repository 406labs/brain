#pragma once

#include <QString>

#include <functional>

namespace brain {

namespace ids {

constexpr int RandomLength = 8; // characters after the prefix; 40 bits

// prefix + 8 random characters of lowercase base32 (a-z, 2-7).
QString generate(const QString &prefix);

QString newMemoryId();   // "m_xxxxxxxx"
QString newProposalId(); // "p_xxxxxxxx"

// Shape checks only; they don't say whether the row exists.
bool isMemoryId(const QString &text);
bool isProposalId(const QString &text);

} // namespace ids

// Replaceable so tests can force collisions. Receives the prefix ("m_" or "p_").
using IdGenerator = std::function<QString(const QString &prefix)>;

} // namespace brain
