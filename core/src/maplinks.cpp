#include <brain/maplinks.h>
#include "searchterms_p.h"
#include "internal_p.h"
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#ifdef Q_OS_UNIX
#include <pwd.h>
#include <unistd.h>
#endif

namespace brain {
namespace {
struct Profile {
    QSet<QString> terms, heading, references;
    QList<QSet<QString>> samples;
    QList<QStringList> names; // capitalised runs in the title, such as a full name
    QString excerpt;
    bool sensitive = false, files = false;
};

QSet<QString> terms(const QString &text)
{
    QSet<QString> result;
    for (const auto &word : detail::significantTerms(text)) {
        if (word.size() < 4 || word.size() > 48) continue;
        if (word.size() < 7 && std::all_of(word.begin(), word.end(), [](QChar c){ return c.isDigit(); }))
            continue;
        result.insert(word);
    }
    static const QRegularExpression ticket(R"(\b[a-zA-Z]{2,12}-[0-9]{2,10}\b)");
    auto matches = ticket.globalMatch(text);
    while (matches.hasNext()) result.insert(matches.next().captured().toLower());
    return result;
}

// Sample throughout the collection, so a long first folder can't crowd out
// the others. Prefer subjects repeated across files over incidental mentions.
Outcome documentTerms(Database &db, const QString &id, const QSet<QString> &owner, Profile &profile)
{
    auto rows = db.prepare("SELECT id FROM documents WHERE memory_id=? ORDER BY id");
    rows.bind(1, id);
    QList<qint64> files;
    while (rows.next()) files << rows.int64Value(0);
    BRAIN_TRY(rows.outcome());
    const int count = std::min<int>(files.size(), 64);
    auto sample = db.prepare("SELECT substr(content,1,4096) FROM document_text WHERE rowid=?");
    QHash<QString,int> frequency;
    for (int i = 0; i < count; ++i) {
        const int index = i * (files.size()-1) / std::max(1, count-1);
        sample.bind(1, files[index]);
        if (sample.next()) {
            auto words = terms(sample.text(0)) - owner;
            for (const auto &word : std::as_const(words)) ++frequency[word];
            profile.samples.append(std::move(words));
        }
        BRAIN_TRY(sample.outcome());
        sample.reset();
    }
    auto ranked = frequency.keys();
    std::sort(ranked.begin(), ranked.end(), [&](const QString &a, const QString &b) {
        return frequency[a] != frequency[b] ? frequency[a] > frequency[b] : a < b;
    });
    for (const auto &word : ranked) {
        if (profile.terms.size() == 48 || (count > 3 && frequency[word] < 2)) break;
        profile.terms.insert(word);
    }
    for (auto &words : profile.samples)
        words.intersect(profile.terms);
    return Outcome::success();
}

bool identifier(const QString &s)
{
    return (s.size() >= 7 || s.contains('-')) && std::any_of(s.begin(),s.end(),[](QChar c){ return c.isDigit(); });
}

QList<QStringList> names(const QString &title)
{
    QList<QStringList> result;
    static const QRegularExpression run(R"(\p{Lu}\p{Ll}+(?:[ \t]+\p{Lu}\p{Ll}+)+)");
    auto matches = run.globalMatch(title);
    while (matches.hasNext()) {
        QStringList words;
        for (const auto &word : matches.next().captured().split(' ', Qt::SkipEmptyParts))
            words << detail::significantTerms(word).value(0, word.toCaseFolded());
        result << words;
    }
    return result;
}

// A first name in a title ("Daniel Chico") is shared by many people. It
// counts as a title word only alongside the last name.
bool titleWord(const Profile &p, const QString &word, const QStringList &shared)
{
    if (!p.heading.contains(word)) return false;
    return std::none_of(p.names.cbegin(), p.names.cend(), [&](const QStringList &name) {
        const auto at = name.indexOf(word);
        return at >= 0 && at < name.size() - 1 && !shared.contains(name.last());
    });
}

// A folder can cover unrelated subjects. Only score words supported by a
// single file on each side, even when both endpoints are collections.
QStringList collectionEvidence(const Profile &a, const Profile &b, const QStringList &shared)
{
    const auto subjectSize = a.files && b.files ? std::min(a.terms.size(), b.terms.size())
                                               : (a.files ? b : a).terms.size();
    // A long note needs more than a passing mention in the body.
    const auto bodyMinimum = std::max<qsizetype>(3, (subjectSize + 4) / 5);
    const auto sufficient = [&](const QStringList &words) {
        if (words.isEmpty()) return false;
        if (identifier(words.first()) || words.size() >= bodyMinimum) return true;
        return words.size() >= 2 && std::any_of(words.cbegin(), words.cend(), [&](const QString &word) {
            return titleWord(a, word, words) || titleWord(b, word, words);
        });
    };
    if (!sufficient(shared)) return {};

    QStringList best;
    for (const auto &left : a.samples) {
        for (const auto &right : b.samples) {
            QStringList words;
            for (const auto &word : shared) {
                if (!left.contains(word) || !right.contains(word)) continue;
                words << word;
            }
            if (words.size() == shared.size()) return words;
            if (words.size() >= best.size() && sufficient(words) &&
                (words.size() > best.size() || words < best))
                best = std::move(words);
        }
    }
    return best;
}

QString explanation(const Profile &a, const Profile &b, QStringList words, bool direct, bool named)
{
    if (direct) return "One memory directly references the other";
    QString reason = named ? "Both mention the same identifier" :
        a.files || b.files ? "Matching terms in document text" : "Shared terms";
    if (a.sensitive || b.sensitive) return reason;

    words.removeIf(identifier);
    if (words.isEmpty()) return reason;
    // Keep names in reading order only when both notes use that exact phrase.
    const auto best = words.mid(0,3);
    if (!a.excerpt.isEmpty() && !b.excerpt.isEmpty()) {
        for (const auto &first : best) {
            for (const auto &second : best) {
                if (first == second) continue;
                const auto phrase = first + " " + second;
                if (detail::containsWord(a.excerpt,phrase) && detail::containsWord(b.excerpt,phrase))
                    return QStringLiteral("Both mention “%1”").arg(phrase);
            }
        }
    }
    return reason + " · " + best.join(", ");
}

struct Candidate {
    int other;
    double score;
    QString reason;
};
} // namespace

Result<QList<MapLink>> mapLinks(Database &db, const QStringList &ids,
                                const QHash<QString, QStringList> &nearest,
                                const QString &owner)
{
    const auto ownerTerms = terms(owner);
    QList<Profile> profiles(ids.size());
    QHash<QString, QList<int>> index;
    QHash<QString,int> targets;
    auto row = db.prepare("SELECT title,body,keywords,sensitivity,"
                          "EXISTS(SELECT 1 FROM documents WHERE memory_id=m.id) "
                          "FROM memories m WHERE id=? AND status='active'");
    static const QRegularExpression reference(R"(\b(m_[a-z0-9]{8})\b|\[\[([^\]\n]+)\]\])");
    for (int i = 0; i < ids.size(); ++i) {
        row.bind(1, ids[i]);
        if (row.next()) {
            auto &p = profiles[i];
            p.sensitive = row.text(3) != "normal";
            p.files = row.intValue(4);
            const auto title = row.text(0).simplified().toCaseFolded();
            targets[ids[i]] = i;
            if (!title.isEmpty()) {
                const auto key = "[[" + title + "]]";
                targets[key] = targets.contains(key) ? -1 : i;
            }
            if (p.files) {
                // A generated note body may be nothing but a list of filenames.
                BRAIN_TRY(documentTerms(db, ids[i], ownerTerms, p));
            } else {
                const auto body = row.text(1);
                if (!p.sensitive) p.excerpt = title + "\n" + body.left(512).simplified().toCaseFolded();
                p.heading = terms(title + " " + row.text(2));
                p.names = names(row.text(0));
                p.terms = terms(body) | p.heading;
                p.samples << p.terms;
                auto refs = reference.globalMatch(body);
                while (refs.hasNext()) p.references.insert(refs.next().captured().simplified().toCaseFolded());
            }
            for (const auto &word : std::as_const(p.terms)) index[word] << i;
        }
        BRAIN_TRY(row.outcome());
        row.reset();
    }

    QList<QSet<int>> references(ids.size());
    for (int i = 0; i < ids.size(); ++i) {
        for (const auto &ref : profiles.at(i).references) {
            const int j = targets.value(ref,-1);
            if (j < 0 || j == i) continue;
            references[i].insert(j);
            references[j].insert(i);
        }
    }

    QList<QList<Candidate>> candidates(ids.size());
    for (int i = 0; i < ids.size(); ++i) {
        const auto &a = profiles.at(i);
        QHash<int,QStringList> shared;
        for (int j : references.at(i)) if (j > i) shared.insert(j,{});
        for (const auto &word : a.terms) {
            const auto &hits = index.constFind(word).value();
            if (hits.size() > std::max<int>(2,ids.size()/5)) continue;
            for (int j : hits) if (j > i) shared[j] << word;
        }
        for (auto it = shared.begin(); it != shared.end(); ++it) {
            const int j = it.key();
            const auto &b = profiles.at(j);
            const bool direct = references.at(i).contains(j);
            const bool files = a.files || b.files;
            // Collections use their own content, not a vector of the folder label.
            if (!direct && !files && !nearest.isEmpty() &&
                (!nearest.value(ids[i]).contains(ids[j]) || !nearest.value(ids[j]).contains(ids[i])))
                continue;
            auto &words = it.value();
            auto weight = [&](const QString &word) {
                return (identifier(word) ? 4. : 1.) + a.heading.contains(word) + b.heading.contains(word)
                    + 1. / index.constFind(word)->size();
            };
            std::sort(words.begin(),words.end(),[&](const QString &x,const QString &y) {
                return weight(x) != weight(y) ? weight(x) > weight(y) : x < y;
            });
            if (files && !direct) {
                words = collectionEvidence(a, b, words);
                if (words.isEmpty()) continue;
            }
            const bool named = !words.isEmpty() && identifier(words.first());
            if (!files && !direct && !named) {
                if (words.size() < 2) continue;
                if (nearest.isEmpty() && words.size() < 3) {
                    const bool titled = std::any_of(words.cbegin(), words.cend(), [&](const QString &word) {
                        return titleWord(a, word, words) || titleWord(b, word, words);
                    });
                    if (!titled) continue;
                }
            }
            double score = direct ? 100. : 0.;
            for (const auto &word : words.mid(0, 6)) score += weight(word);
            const auto reason = explanation(a,b,words,direct,named);
            candidates[i].append({j,score,reason});
            candidates[j].append({i,score,reason});
        }
    }
    // Bound both ends, including popular targets and keyword-only maps.
    for (int i = 0; i < candidates.size(); ++i) {
        auto &row = candidates[i];
        std::sort(row.begin(),row.end(),[&](const Candidate &a,const Candidate &b) {
            if (a.score != b.score) return a.score > b.score;
            const int x = std::abs(a.other-i), y = std::abs(b.other-i);
            return x != y ? x < y : a.other < b.other;
        });
        if (row.size() > 4) row.resize(4);
    }
    QList<MapLink> links;
    for (int i = 0; i < candidates.size(); ++i) {
        for (const auto &c : candidates.at(i)) {
            if (c.other <= i) continue;
            const auto &back = candidates.at(c.other);
            if (std::any_of(back.begin(),back.end(),[i](const Candidate &other){ return other.other == i; }))
                links.append({i,c.other,c.reason});
        }
    }
    return links;
}

QString ownerName()
{
#ifdef Q_OS_UNIX
    if (const auto *account = getpwuid(getuid()); account && account->pw_gecos)
        return QString::fromLocal8Bit(account->pw_gecos).section(',', 0, 0).trimmed();
#endif
    return {};
}
} // namespace brain
