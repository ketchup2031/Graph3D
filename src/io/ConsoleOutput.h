#pragma once

#include <QFile>
#include <cstdio>

#ifdef Q_OS_WIN
#include <io.h>
#else
#include <unistd.h>
#endif

namespace graph3d::io {

// Keep machine-readable stdout separate from messages printed by CAD libraries.
inline bool reserveConsoleOutput(QFile& output)
{
#ifdef Q_OS_WIN
    const int channel = _dup(_fileno(stdout));
    if (channel < 0 || _dup2(_fileno(stderr), _fileno(stdout)) != 0) { return false; }
#else
    const int channel = dup(STDOUT_FILENO);
    if (channel < 0 || dup2(STDERR_FILENO, STDOUT_FILENO) < 0) { return false; }
#endif
    return output.open(channel, QIODevice::WriteOnly | QIODevice::Unbuffered, QFileDevice::AutoCloseHandle);
}

}  // namespace graph3d::io
