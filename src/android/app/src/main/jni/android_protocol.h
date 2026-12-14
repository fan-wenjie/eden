// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <string>
#include <sys/socket.h>
#include <sys/uio.h>

// fd 3 is handed to the backend process by the frontend (fork + fexecve);
// all other channels (per-thread message sockets, hardware buffer socket,
// vibrator pipe) are created by the backend and passed to the frontend as
// file descriptors over this fd.
static const int fileDescriptorFd = 3;

// Frame format on the message sockets: int32 header {method, size} followed
// by `size` payload bytes (a serialized protobuf *Request/*Reply message).
// A positive method id is a call; the negated id acknowledges a call and
// carries the reply payload.
// A message payload is a serialized protobuf *Request/*Reply; anything beyond this bound is a
// corrupt header (stream desync) and is rejected instead of being allocated.
static const int32_t kMaxMessagePayload = 1 << 20;

// Writes the whole buffer, retrying on EINTR and on partial writes. Returns false on any write
// error or if the peer stopped accepting data; callers must treat that as a broken channel.
static inline bool SendAll(int fd, const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    size_t sent = 0;
    while (sent < size) {
        const ssize_t n = send(fd, bytes + sent, size - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (n == 0) {
            errno = EPIPE;
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

// Sends one message with no attached descriptor. Returns false on any write error.
static inline bool SendMessage(int fd, int32_t method, const std::string& payload) {
    int32_t header[2] = {method, static_cast<int32_t>(payload.size())};
    if (!SendAll(fd, header, sizeof(header))) {
        return false;
    }
    if (!payload.empty() && !SendAll(fd, payload.data(), payload.size())) {
        return false;
    }
    return true;
}

// Sends one descriptor as a one-byte message with SCM_RIGHTS. The byte must be the first byte of
// its own sendmsg: the kernel attaches SCM_RIGHTS to the first byte of the data written by that
// call, so a descriptor bundled with a payload that is later read with plain recv() is dropped.
// Returns false when the descriptor could not be handed over.
static inline bool SendFileDescriptorChecked(int fd, int value) {
    struct msghdr msg = {nullptr};
    char control[CMSG_SPACE(sizeof(int))];
    std::memset(control, 0, sizeof(control));
    uint8_t unused = 0;
    struct iovec iov = {.iov_base = &unused, .iov_len = sizeof(unused)};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof(control);
    struct cmsghdr* ctrl_msg = CMSG_FIRSTHDR(&msg);
    ctrl_msg->cmsg_level = SOL_SOCKET;
    ctrl_msg->cmsg_type = SCM_RIGHTS;
    ctrl_msg->cmsg_len = CMSG_LEN(sizeof(int));
    std::memcpy(CMSG_DATA(ctrl_msg), &value, sizeof(int));
    for (;;) {
        const ssize_t n = sendmsg(fd, &msg, MSG_NOSIGNAL);
        if (n == 1) {
            return true;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n >= 0) {
            errno = EIO;
        }
        return false;
    }
}

// Returns the frame's method id: > 0 for a call, < 0 for a reply, 0 when the
// peer closed the connection or the frame could not be read.
static inline int32_t RecvMessage(int fd, std::string* payload) {
    int32_t header[2] = {0, 0};
    size_t got_header = 0;
    while (got_header < sizeof(header)) {
        const ssize_t n = recv(fd, reinterpret_cast<char*>(header) + got_header,
                               sizeof(header) - got_header, MSG_WAITALL);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            payload->clear();
            return 0;
        }
        got_header += static_cast<size_t>(n);
    }
    if (header[1] < 0 || header[1] > kMaxMessagePayload) {
        payload->clear();
        errno = EBADMSG;
        return 0;
    }
    payload->assign(static_cast<size_t>(header[1]), '\0');
    if (header[1] > 0) {
        ssize_t got = 0;
        while (got < header[1]) {
            const ssize_t n = recv(fd, &(*payload)[static_cast<size_t>(got)],
                                   static_cast<size_t>(header[1]) - static_cast<size_t>(got),
                                   MSG_WAITALL);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                payload->clear();
                return 0;
            }
            got += n;
        }
    }
    return header[0];
}

static inline void sendFileDescriptor(int fd, int value) {
    (void)SendFileDescriptorChecked(fd, value);
}

static inline int recvFileDescriptor(int fd) {
    uint8_t unused;
    struct msghdr msg = {nullptr};
    struct cmsghdr* ctrl_msg = nullptr;
    char control[CMSG_SPACE(sizeof(int))];
    struct iovec iov = {.iov_base = &unused, .iov_len = sizeof(unused)};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof(control);
    ssize_t n;
    do {
        n = recvmsg(fd, &msg, MSG_WAITALL);
    } while (n < 0 && errno == EINTR);
    if (n <= 0) {
        return -1;
    }
    if ((ctrl_msg = CMSG_FIRSTHDR(&msg)) != nullptr &&
        ctrl_msg->cmsg_level == SOL_SOCKET && ctrl_msg->cmsg_type == SCM_RIGHTS &&
        ctrl_msg->cmsg_len >= CMSG_LEN(sizeof(int))) {
        int received = -1;
        std::memcpy(&received, CMSG_DATA(ctrl_msg), sizeof(int));
        return received;
    }
    // The byte arrived without a descriptor; report a framing error instead of a generic failure.
    errno = EBADMSG;
    return -1;
}
