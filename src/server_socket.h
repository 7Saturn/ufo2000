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

#ifndef SERVER_SOCKET_H
#define SERVER_SOCKET_H

#include <stddef.h>
#include <string>

/**
 * @file
 * TCP connections of the server and the client. Only tcp_connect() waits for the
 * other side. The server has only one thread, so if it had to wait for a single
 * client, it would stand still for all of them.
 */

/**
 * The reason if one of the following functions has just returned -1. It is empty
 * if this is nothing unusual, for example if the other side has disconnected.
 */
const std::string &tcp_error();

/**
 * Open a port on all network interfaces and listen for new connections
 *
 * @return  socket for tcp_accept(), or -1 if it failed
 */
int tcp_listen(int port);

/**
 * Connect to a server, and wait up to 10 seconds until this is done
 *
 * @param host  name or IP address
 * @return      socket of the connection, or -1 if it failed
 */
int tcp_connect(const std::string &host, int port);

/**
 * Accept a new connection
 *
 * @param address  address of the other side, for example 192.0.2.1:50000
 * @return         socket of the connection, or -1 if there is no new one
 */
int tcp_accept(int listen_socket, std::string &address);

/**
 * Read the data that has already arrived
 *
 * @return  number of bytes, 0 if there is nothing to read at the moment,
 *          or -1 if the connection was closed or lost
 */
int tcp_read(int socket, char *buffer, size_t size);

/**
 * Send as much data as possible right now
 *
 * @return  number of bytes, 0 if nothing can be sent at the moment,
 *          or -1 if the connection was closed or lost
 */
int tcp_write(int socket, const char *data, size_t size);

/**
 * If a computer crashes or loses its network, it does not close its connections. So let
 * the operating system check regularly if the other side still answers, and give up
 * after a while. Then tcp_read() reports that the connection is lost. These checks also
 * prevent that a router forgets a connection without traffic.
 *
 * @param seconds  time without any answer until the connection is considered lost
 */
void tcp_set_timeout(int socket, int seconds);

/**
 * Time since the computer on the other side has confirmed received data. It also does
 * this while the client program is busy and does not answer.
 *
 * @return  milliseconds, or -1 if the operating system does not provide this information
 */
double tcp_last_confirmation(int socket);

/**
 * Close a connection. The operating system still delivers the data that was
 * already sent, but this happens in the background.
 */
void tcp_close(int socket);

/**
 * Current time in milliseconds, to be used with get_time_diff()
 */
double get_time();

#endif
