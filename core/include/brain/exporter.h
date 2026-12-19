#pragma once

#include "brain/database.h"
#include "brain/result.h"
#include "brain/types.h"

#include <QString>

namespace brain {

struct ExportReport
{
    QString directory; // absolute
    int files = 0;
};

// Writes the memories out as plain files: the user's way out of Brain.
class Exporter
{
public:
    // Works on a read-only or a read-write Database.
    explicit Exporter(Database &db);

    // One Markdown file per memory at <dir>/<area>/<id>-<slug>.md: YAML front matter with every
    // column except the body and the vectors, then the body. Everything is exported: archived and
    // superseded memories, private and sealed ones.
    //
    // `dir` is created if needed. If it exists and is not empty the export is Rejected/InvalidState
    // unless `force`; with `force` files of the same name are overwritten and nothing else in the
    // folder is touched or removed. The folder and the files are readable by the owner only.
    Result<ExportReport> toMarkdown(const QString &dir, bool force = false);

    // The pieces, for tests and for anyone who wants one memory as text.
    // Lowercase ASCII letters, digits and '-', at most 50 characters; may be empty.
    static QString slug(const QString &title);
    // <area>/<id>-<slug>.md, or <area>/<id>.md when the title gives no slug.
    static QString relativePath(const Memory &memory);
    static QString toMarkdown(const Memory &memory);

private:
    Database &m_db;
};

} // namespace brain
