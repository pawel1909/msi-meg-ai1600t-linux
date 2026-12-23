#define _GNU_SOURCE

#include "sd_notify.h"

#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

int notify_send(const char *message)
{
    const char *path = getenv("NOTIFY_SOCKET");
    struct sockaddr_un address;
    size_t path_length;
    socklen_t address_length;
    ssize_t sent;
    int descriptor;

    if (path == NULL || path[0] == '\0' || message == NULL) {
        return 0;
    }
    if (path[0] != '/' && path[0] != '@') {
        return -1;
    }
    path_length = strlen(path);
    if (path_length >= sizeof(address.sun_path)) {
        return -1;
    }
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, path, path_length);
    if (path[0] == '@') {
        address.sun_path[0] = '\0';   /* gniazdo abstrakcyjne */
    }
    address_length = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + path_length +
                                 (path[0] == '@' ? 0u : 1u));
    descriptor = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (descriptor < 0) {
        return -1;
    }
    do {
        sent = sendto(descriptor, message, strlen(message), MSG_NOSIGNAL,
                      (const struct sockaddr *)&address, address_length);
    } while (sent < 0 && errno == EINTR);
    (void)close(descriptor);
    return sent == (ssize_t)strlen(message) ? 1 : -1;
}

uint64_t notify_watchdog_usec(void)
{
    const char *usec_text = getenv("WATCHDOG_USEC");
    const char *pid_text = getenv("WATCHDOG_PID");
    char *end = NULL;
    unsigned long long usec;

    if (usec_text == NULL || usec_text[0] == '\0') {
        return 0u;
    }
    errno = 0;
    usec = strtoull(usec_text, &end, 10);
    if (errno != 0 || end == usec_text || *end != '\0' || usec == 0u) {
        return 0u;
    }
    if (pid_text != NULL && pid_text[0] != '\0') {
        unsigned long pid;

        end = NULL;
        errno = 0;
        pid = strtoul(pid_text, &end, 10);
        if (errno != 0 || end == pid_text || *end != '\0' ||
            (pid_t)pid != getpid()) {
            return 0u;
        }
    }
    return (uint64_t)usec;
}
