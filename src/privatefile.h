#pragma once

#include <QByteArray>
#include <QString>

// Writes the file whole, readable by its owner only, making its directory.
void writePrivately(const QString &path, const QByteArray &data);
// The file's contents; empty when it cannot be read.
QByteArray readFile(const QString &path);
