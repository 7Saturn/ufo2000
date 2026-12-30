/*
This file is part of UFO2000 (http://ufo2000.sourceforge.net)

Copyright (C) 2026  ufo2000 development team

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
*/

#include <stdio.h>
#include <string.h>

#ifdef WIN32

#include <winsock2.h>
#include <windows.h>

typedef int socklen_t;

#define LAST_SOCKET_ERROR WSAGetLastError()
#define ERROR_CODE(x) WSA##x

#else

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>

#define LAST_SOCKET_ERROR errno
#define ERROR_CODE(x) x

#endif

// A lost connection must not end the server with a SIGPIPE signal
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#include "server_socket.h"
#include "server_config.h"

static std::string error_text(int error)
{
#ifdef WIN32
    char buffer[64];
    sprintf(buffer, "Winsock error %d", error);
    return buffer;
#else
    return strerror(error);
#endif
}

//! Is this only a sign that nothing can be done at the moment?
static bool try_again_later(int error)
{
#ifndef WIN32
    if (error == EAGAIN) return true;
#endif
    return error == ERROR_CODE(EWOULDBLOCK) || error == ERROR_CODE(EINTR);
}

static bool set_nonblocking(int socket)
{
#ifdef WIN32
    unsigned long enable = 1;
    return ioctlsocket(socket, FIONBIO, &enable) == 0;
#else
    int flags = fcntl(socket, F_GETFL, 0);
    return flags != -1 && fcntl(socket, F_SETFL, flags | O_NONBLOCK) != -1;
#endif
}

int tcp_listen(int port, std::string &error_message)
{
#ifdef WIN32
    WSADATA data;
    int error = WSAStartup(MAKEWORD(2, 2), &data);
    if (error != 0) {
        error_message = error_text(error);
        return -1;
    }
#endif

    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons((unsigned short)port);

    int listen_socket = (int)socket(AF_INET, SOCK_STREAM, 0);
    if (listen_socket != -1 &&
            bind(listen_socket, (struct sockaddr *)&address, sizeof(address)) == 0 &&
            listen(listen_socket, SOMAXCONN) == 0 &&
            set_nonblocking(listen_socket)) {
        return listen_socket;
    }

    error_message = error_text(LAST_SOCKET_ERROR);
    if (listen_socket != -1) tcp_close(listen_socket);
    return -1;
}

int tcp_accept(int listen_socket, std::string &address)
{
    static int last_error = 0;

    struct sockaddr_in remote;
    int new_socket, error;

    do {
        socklen_t length = sizeof(remote);
        new_socket = (int)accept(listen_socket, (struct sockaddr *)&remote, &length);
        error = LAST_SOCKET_ERROR;
    //  Skip connections if the other side is already gone again
    } while (new_socket == -1 &&
        (error == ERROR_CODE(ECONNABORTED) || error == ERROR_CODE(ECONNRESET)));

    if (new_socket == -1) {
        if (try_again_later(error)) return -1;

    //  For example, too many open files. Do not repeat this message all the time
        if (error != last_error)
            server_log("can not accept a new connection: %s\n", error_text(error).c_str());
        last_error = error;
        return -1;
    }
    last_error = 0;

    if (!set_nonblocking(new_socket)) {
        server_log("can not configure a new connection: %s\n", error_text(LAST_SOCKET_ERROR).c_str());
        tcp_close(new_socket);
        return -1;
    }

    unsigned int ip = ntohl(remote.sin_addr.s_addr);
    char buffer[32];
    sprintf(buffer, "%u.%u.%u.%u:%u", (ip >> 24) & 0xff, (ip >> 16) & 0xff,
        (ip >> 8) & 0xff, ip & 0xff, (unsigned int)ntohs(remote.sin_port));
    address = buffer;
    return new_socket;
}

int tcp_read(int socket, char *buffer, size_t size)
{
    int received = recv(socket, buffer, size, 0);
    if (received > 0) return received;

//  The other side has closed the connection
    if (received == 0) return -1;

    int error = LAST_SOCKET_ERROR;
    if (try_again_later(error)) return 0;
    if (error != ERROR_CODE(ECONNRESET))
        server_log("connection lost: %s\n", error_text(error).c_str());
    return -1;
}

int tcp_write(int socket, const char *data, size_t size)
{
//  More does not fit into the send buffer of the operating system anyway
    const size_t max_size = 16 * 1024 * 1024;
    if (size > max_size) size = max_size;

    int sent = send(socket, data, size, MSG_NOSIGNAL);
    if (sent >= 0) return sent;
    return try_again_later(LAST_SOCKET_ERROR) ? 0 : -1;
}

//! Number of checks without an answer until the connection is lost, it is always 10 on Windows
#define KEEP_ALIVE_COUNT 10

void tcp_set_timeout(int socket, int seconds)
{
//  Time without any data until the first check, and time until it is repeated
    int idle_time = seconds / 3 < 60 ? seconds / 3 : 60;
    int interval = (seconds - idle_time) / KEEP_ALIVE_COUNT;

//  There are no such checks while sent data is not confirmed. In this case, the operating
//  system has its own limit (usually less than a minute on Windows, about 16 minutes on
//  Linux), so it has to be changed, too
#ifdef WIN32
#ifndef SIO_KEEPALIVE_VALS
#define SIO_KEEPALIVE_VALS _WSAIOW(IOC_VENDOR, 4)
#endif
//  The same as struct tcp_keepalive, but not every compiler has a header for it
    unsigned long settings[3];
    settings[0] = 1;
    settings[1] = idle_time * 1000;
    settings[2] = interval * 1000;
    unsigned long size = 0;
    WSAIoctl(socket, SIO_KEEPALIVE_VALS, settings, sizeof(settings), NULL, 0, &size, NULL, NULL);
#ifndef TCP_MAXRT
#define TCP_MAXRT 5
#endif
    setsockopt(socket, IPPROTO_TCP, TCP_MAXRT, (const char *)&seconds, sizeof(seconds));
#else
    int enable = 1;
    setsockopt(socket, SOL_SOCKET, SO_KEEPALIVE, &enable, sizeof(enable));
#ifdef TCP_KEEPIDLE
    setsockopt(socket, IPPROTO_TCP, TCP_KEEPIDLE, &idle_time, sizeof(idle_time));
#endif
#ifdef TCP_KEEPINTVL
    setsockopt(socket, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof(interval));
#endif
#ifdef TCP_KEEPCNT
    int count = KEEP_ALIVE_COUNT;
    setsockopt(socket, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count));
#endif
#ifdef TCP_USER_TIMEOUT
    unsigned int milliseconds = seconds * 1000;
    setsockopt(socket, IPPROTO_TCP, TCP_USER_TIMEOUT, &milliseconds, sizeof(milliseconds));
#endif
#endif
}

double tcp_last_confirmation(int socket)
{
#if defined(__linux__) && defined(TCP_INFO)
    struct tcp_info info;
    socklen_t length = sizeof(info);
    if (getsockopt(socket, IPPROTO_TCP, TCP_INFO, &info, &length) == 0)
        return info.tcpi_last_ack_recv;
#endif
    return -1;
}

void tcp_close(int socket)
{
#ifdef WIN32
    closesocket(socket);
#else
    close(socket);
#endif
}

double get_time()
{
#ifdef WIN32
//  Number of 100 nanosecond intervals
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    return (now.dwHighDateTime * 4294967296.0 + now.dwLowDateTime) / 10000.0;
#else
    struct timeval now;
    gettimeofday(&now, NULL);
    return now.tv_sec * 1000.0 + now.tv_usec / 1000.0;
#endif
}
