#pragma once

#include <QFile>
#include <QString>

// Appends timestamped lines to <base path>/logs/throne.log (UTF-8). Once the file
// passes 2 MB it is renamed to throne.log.1, replacing the previous one.
// Core (sing-box) lines of level INFO/DEBUG/TRACE are dropped; WARN/ERROR/FATAL and GUI lines are kept.
// Not thread-safe: use it from a single thread.
class FileLogger {
public:
    void append(const QString &line);

private:
    static bool isCoreChatter(const QString &line);
    bool open();
    void rotate();

    QFile file;
};
