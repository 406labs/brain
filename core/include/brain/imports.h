#pragma once
#include <QJsonObject>
#include <brain/database.h>
namespace brain
{
Result<QJsonObject> importNotes(Database &, QString, QString, int, bool);
Result<QJsonObject> undoImport(Database &, QString);
} // namespace brain
