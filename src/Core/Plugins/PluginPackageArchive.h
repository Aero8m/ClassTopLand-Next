#pragma once

#include <QString>

class QIODevice;

namespace Plugins::PackageArchive
{
bool hasSuffix(const QString &path);
bool validFileName(const QString &name);
bool extract(const QString &path, const QString &emptyDirectory, QString *error);
bool write(const QString &directory, QIODevice &output, QString *error);
}
