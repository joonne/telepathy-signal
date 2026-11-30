#pragma once

#include <QVariantList>

#include "backend.h"

// Larger files are not sent: Presage holds each one in memory whole.
constexpr qint64 LargestShare = 100 * 1000 * 1000;

// The files in a share configuration's resources: file descriptors (as the
// share plugin passes them), local paths or file:// URLs, and maps with the
// data inline. Anything else, unreadable or too large, is left out.
QList<SharedFile> sharedFiles(const QVariantList &resources);
