#include <QCoreApplication>
#include <QObject>
#include <QThread>
#include <QFile>
#include <QTextStream>
#include "keyboard.h"

#ifndef Q_OS_WIN
#include <cerrno>
#include <unistd.h>
#endif

keyboard::keyboard(void)
{
}

keyboard::~keyboard(void)
{
}

void keyboard::run()
{
    // 'q' quits. Stop when input ends (for example stdin is /dev/null),
    // rather than spinning on EOF.
    while (!isInterruptionRequested())
    {
#ifdef Q_OS_WIN
        const int key = getchar();
        if (key == EOF)
            break;
#else
        // read() rather than getchar(): getchar() holds the stdin lock while it
        // waits, and exit() then blocks on that lock, so wfserver never ended.
        char c = 0;
        const ssize_t got = ::read(STDIN_FILENO, &c, 1);
        if (got == 0 || (got < 0 && errno != EINTR))
            break;
        if (got < 0)
            continue;
        const int key = c;
#endif
        if (key == 'q') {
            QCoreApplication::quit();
        }
    }
}