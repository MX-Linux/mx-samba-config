#pragma once

#include <QCoreApplication>

inline QString sharePath(const QString &relativePath)
{
#ifdef APPIMAGE_BUILD
    return QCoreApplication::applicationDirPath() + QStringLiteral("/../share/") + relativePath;
#else
    return QStringLiteral("/usr/share/") + relativePath;
#endif
}

#ifdef APPIMAGE_BUILD
#include <QFileInfo>
#include <sys/stat.h>
#include <sys/statvfs.h>

// Check from the root down so an unprivileged user cannot replace a component
// already checked. Pass this exact path to pkexec, never the original alias.
inline QString trustedAppImage(const QString &image)
{
    if (!QFileInfo(image).isAbsolute()) {
        return {};
    }
    const QString path = QFileInfo(image).canonicalFilePath();
    if (path.isEmpty() || path == "/") {
        return {};
    }
    const QByteArray bytes = QFile::encodeName(path);
    qsizetype end = 0;
    for (;;) {
        const bool last = end < 0;
        const QByteArray component = last ? bytes : bytes.left(end == 0 ? 1 : end);
        struct stat info {};
        if (lstat(component.constData(), &info) != 0 || info.st_uid != 0 || (info.st_mode & (S_IWGRP | S_IWOTH))
            || (last ? !S_ISREG(info.st_mode) : !S_ISDIR(info.st_mode))) {
            return {};
        }
        if (last) {
            // User-mounted media can supply its own UID and mode bits.
            struct statvfs fs {};
            if (statvfs(component.constData(), &fs) != 0 || (fs.f_flag & ST_NOSUID)) {
                return {};
            }
            return path;
        }
        end = bytes.indexOf('/', end + 1);
    }
}
#endif
