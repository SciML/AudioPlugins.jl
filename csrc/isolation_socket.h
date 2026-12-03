#ifndef AUDIOPLUGINS_ISOLATION_SOCKET_H
#define AUDIOPLUGINS_ISOLATION_SOCKET_H

#include <errno.h>
#include <sys/socket.h>

#ifdef __APPLE__
#define ISOLATION_NO_SIGNAL 0

static ssize_t isolation_receive(int fd, void *data, size_t length, int flags) {
    struct iovec vec = { .iov_base = data, .iov_len = length };
    struct msghdr message = { .msg_iov = &vec, .msg_iovlen = 1 };
    ssize_t received = recvmsg(fd, &message, flags);
    if (received >= 0 && (message.msg_flags & MSG_TRUNC)) {
        errno = EMSGSIZE;
        return -1;
    }
    return received;
}
#else
#define ISOLATION_NO_SIGNAL MSG_NOSIGNAL

static ssize_t isolation_receive(int fd, void *data, size_t length, int flags) {
    return recv(fd, data, length, flags | MSG_TRUNC);
}
#endif

static inline int isolation_peer_closed(int error) {
#ifdef __APPLE__
    if (error == ENOTCONN || error == ECONNREFUSED) return 1;
#endif
    return error == EPIPE || error == ECONNRESET;
}

#endif
