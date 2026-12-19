#pragma once

#include <QString>

namespace brain {

// The result of a secret check. It names the kind of secret and never repeats the text.
struct SecretCheck
{
    bool ok = true;
    QString kind; // e.g. "GitHub token"; empty when ok

    explicit operator bool() const { return ok; }
    // "looks like it contains a secret (GitHub token)"; empty when ok.
    QString reason() const;
};

// Refuses text that looks like it carries a credential. It runs locally, before anything is
// stored. It is a net for accidents, not a guarantee: a secret in an unusual shape can pass.
class SecretFilter
{
public:
    static SecretCheck check(const QString &text);
};

} // namespace brain
