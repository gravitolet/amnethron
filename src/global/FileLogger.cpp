#include "include/global/FileLogger.hpp"

#include "include/global/Configs.hpp"

#include <QDateTime>
#include <QDir>

namespace {
    constexpr qint64 kMaxLogFileSize = 2 * 1024 * 1024;
}

bool FileLogger::open() {
    if (file.isOpen()) return true;
    if (file.fileName().isEmpty()) {
        const QDir dir(Configs::GetBasePath() + "/logs");
        if (!dir.mkpath(".")) return false;
        file.setFileName(dir.filePath("throne.log"));
    }
    return file.open(QIODevice::WriteOnly | QIODevice::Append);
}

void FileLogger::rotate() {
    const QString path = file.fileName();
    file.close();
    QFile::remove(path + ".1");
    QFile::rename(path, path + ".1");
}

void FileLogger::append(const QString &line) {
    if (!open()) return;
    if (file.size() > kMaxLogFileSize) {
        rotate();
        if (!open()) return;
    }
    file.write((QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss") + " " + line + "\n").toUtf8());
    file.flush();
}
