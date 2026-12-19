#pragma once
#include <QJsonObject>
#include <brain/database.h>
namespace brain
{
struct Extractor;
Result<QString> importProvider(Database &, const QString &batch);
Result<QJsonObject> refineImport(Database &, QString batch, Extractor provider, QString previewId = {});
Result<QJsonObject> importNotes(Database &, QString, QString, int, bool);
Result<QJsonObject> undoImport(Database &, QString);
} // namespace brain
