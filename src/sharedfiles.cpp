#include "sharedfiles.h"

#include <QDBusArgument>
#include <QDBusUnixFileDescriptor>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QUrl>

#include <optional>

namespace {

std::optional<QByteArray> readAll(QFile &file)
{
    const QByteArray contents = file.read(LargestShare + 1);
    if (contents.size() > LargestShare)
        return std::nullopt;
    return contents;
}

SharedFile shared(const QByteArray &contents, const QString &fileName, const QString &type)
{
    SharedFile file;
    file.contents = contents;
    file.fileName = fileName;
    file.contentType = type.isEmpty()
        ? QMimeDatabase().mimeTypeForFileNameAndData(fileName, contents).name()
        : type;
    return file;
}

std::optional<QByteArray> readDescriptor(const QDBusUnixFileDescriptor &descriptor)
{
    QFile file;
    if (!descriptor.isValid()
        || !file.open(descriptor.fileDescriptor(), QIODevice::ReadOnly, QFileDevice::DontCloseHandle))
        return std::nullopt;
    return readAll(file);
}

std::optional<SharedFile> fromDescriptor(const QDBusUnixFileDescriptor &descriptor)
{
    const std::optional<QByteArray> contents = readDescriptor(descriptor);
    if (!contents)
        return std::nullopt;
    // The descriptor's link names the file it was opened on.
    const QString name =
        QFileInfo(QFile::symLinkTarget(QStringLiteral("/proc/self/fd/%1").arg(descriptor.fileDescriptor())))
            .fileName();
    return shared(*contents, name, QString());
}

std::optional<SharedFile> fromPath(const QString &pathOrUrl)
{
    const QString path = pathOrUrl.startsWith(QLatin1String("file://"))
        ? QUrl(pathOrUrl).toLocalFile()
        : pathOrUrl;
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly))
        return std::nullopt;
    const std::optional<QByteArray> contents = readAll(file);
    if (!contents)
        return std::nullopt;
    return shared(*contents, QFileInfo(path).fileName(), QString());
}

// A map holds the file's name and type, and either its descriptor (as
// Sailfish.Share passes files) or its data inline.
std::optional<SharedFile> fromMap(const QVariantMap &map)
{
    const QString name = map.value(QStringLiteral("name")).toString();
    const QString type = map.value(QStringLiteral("type")).toString();
    const QVariant descriptor = map.value(QStringLiteral("fileDescriptor"));
    if (descriptor.userType() == qMetaTypeId<QDBusUnixFileDescriptor>()) {
        const std::optional<QByteArray> contents =
            readDescriptor(descriptor.value<QDBusUnixFileDescriptor>());
        return contents ? shared(*contents, name, type) : std::optional<SharedFile>();
    }
    const QVariant data = map.value(QStringLiteral("data"));
    if (!data.isValid() || data.toByteArray().size() > LargestShare)
        return std::nullopt;
    return shared(data.toByteArray(), name, type);
}

// D-Bus hands nested values over as QDBusArgument.
QVariant unwrapped(const QVariant &value)
{
    if (value.userType() != qMetaTypeId<QDBusArgument>())
        return value;
    const QDBusArgument argument = value.value<QDBusArgument>();
    if (argument.currentType() == QDBusArgument::MapType)
        return qdbus_cast<QVariantMap>(argument);
    if (argument.currentType() == QDBusArgument::ArrayType)
        return qdbus_cast<QVariantList>(argument);
    return value;
}

std::optional<SharedFile> fromResource(const QVariant &resource)
{
    const QVariant value = unwrapped(resource);
    if (value.userType() == qMetaTypeId<QDBusUnixFileDescriptor>())
        return fromDescriptor(value.value<QDBusUnixFileDescriptor>());
    if (value.userType() == QMetaType::QVariantMap)
        return fromMap(value.toMap());
    if (value.userType() == QMetaType::QString || value.userType() == QMetaType::QUrl)
        return fromPath(value.toString());
    return std::nullopt;
}

} // namespace

QList<SharedFile> sharedFiles(const QVariantList &resources)
{
    QList<SharedFile> files;
    for (const QVariant &resource : resources) {
        if (const std::optional<SharedFile> file = fromResource(resource))
            files << *file;
    }
    return files;
}
