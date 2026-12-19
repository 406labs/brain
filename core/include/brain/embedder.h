#pragma once

#include <QByteArray>
#include <QDeadlineTimer>
#include <QString>

#include <optional>
#include <vector>

namespace brain {

// Turns text into a vector. Phase 1 installs none; the vector retriever in Search is written
// against this interface and tested with a fake.
class Embedder
{
public:
    virtual ~Embedder();

    // Identifies the model and its settings. Vectors from different ids are never compared.
    virtual QString modelId() const = 0;

    // Nothing when the model is unavailable, fails, or cannot finish before the deadline. Must
    // not throw.
    virtual std::optional<std::vector<float>> embed(const QString &text, const QDeadlineTimer &deadline) = 0;
};

namespace embedding {

// The stored form of a vector: 32-bit IEEE floats, little-endian, nothing else.
QByteArray encode(const std::vector<float> &vector);
// Nothing if the blob is empty or not a whole number of floats.
std::optional<std::vector<float>> decode(const QByteArray &blob);

// Cosine similarity in [-1, 1]. Nothing when the sizes differ, a vector is empty or all zeros,
// or a value is not finite.
std::optional<double> cosine(const std::vector<float> &a, const std::vector<float> &b);

} // namespace embedding
} // namespace brain
