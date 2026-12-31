#include <QCoreApplication>
#include <QObject>
#include <QThread>
#include <QFile>
#include <QTextStream>
#ifndef Q_OS_WIN
#include <cerrno>
#include <poll.h>
#include <unistd.h>
#endif
#include "keyboard.h"

keyboard::keyboard(void)
{
}

keyboard::~keyboard(void)
{
}

void keyboard::run()
{
#ifdef Q_OS_WIN
    while (!isInterruptionRequested())
    {
        int key = getchar();
        if (key == EOF) {
            break;
        }
        if (key == 'q') {
            QCoreApplication::quit();
            break;
        }
    }
#else
    struct pollfd pfd;
    pfd.fd = STDIN_FILENO;
    pfd.events = POLLIN;
    while (!isInterruptionRequested())
    {
        int rc = ::poll(&pfd, 1, 100);
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (rc == 0) {
            continue;
        }
        if (pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) {
            break;
        }
        if (pfd.revents & POLLIN) {
            char key = 0;
            ssize_t n = ::read(STDIN_FILENO, &key, 1);
            if (n <= 0) {
                break;
            }
            if (key == 'q') {
                QCoreApplication::quit();
                break;
            }
        }
    }
#endif
    return;
}