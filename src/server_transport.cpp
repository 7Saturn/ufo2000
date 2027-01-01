/*
This file is part of UFO2000 (http://ufo2000.sourceforge.net)

Copyright (C) 2000-2001  Alexander Ivanov aka Sanami
Copyright (C) 2002-2003  ufo2000 development team

This file is partially based on clientserver example from HawkNL library
Copyright (C) 2000-2002  Phil Frisbie, Jr. (phil@hawksoft.com)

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
#include <time.h>
#include <stdlib.h>
#include <string.h>

#ifdef WIN32
#include <windows.h>
#define usleep(t) Sleep((t + 999) / 1000)
#else
#include <unistd.h>
#endif

#include "server.h"
#include "server_protocol.h"
#include "server_config.h"
#include "server_socket.h"

/**
 * Convert a number between the byte order of this computer and the one in packets,
 * which is big endian on all systems
 */
static unsigned int swap_bytes(unsigned int x)
{
    int tmp = 1;
    if (*(char *)&tmp == 1)
    {
        // swap is needed
        return ((x & 0x000000ff) << 24) | ((x & 0x0000ff00) << 8) |
            ((x & 0x00ff0000) >> 8) | ((x & 0xff000000) >> 24);
    } else {
        // swap is not needed
        return x;
    }
}

#ifdef ENABLE_UFO2K_SERVER

/**
 * Check if a period of time is over, and start the next one in this case
 *
 * @param start   start of the period, see get_time()
 * @param length  length of the period in milliseconds
 */
bool next_period(double &start, double length)
{
    double now = get_time();
    double elapsed = get_time_diff(start, now);
//  It is negative if somebody has set the clock back
    if (elapsed >= 0 && elapsed < length) return false;
    start = now;
    return true;
}

ServerClient::ServerClient(ServerDispatch *server, int socket)
    :m_socket(socket), m_server(server)
{
    m_error = false;
    m_connection_time = get_time();
    m_traffic_in = 0;
    m_traffic_out = 0;
    m_max_ave_traffic = 0;
    m_ave_traffic_bytes = 0;
    m_ave_traffic_time = m_connection_time;
    m_last_receive_time = m_connection_time;
    m_check_time = 0;
    m_http = false;
    m_server->m_clients_by_socket[m_socket] = this;
}

ServerClient::~ServerClient()
{
    if (m_http) {
        m_server->m_http_traffic_in  += m_traffic_in;
        m_server->m_http_traffic_out += m_traffic_out;
    } else {
        m_server->m_traffic_in  += m_traffic_in;
        m_server->m_traffic_out += m_traffic_out;
    }
    m_server->m_clients_by_socket.erase(m_socket);
    tcp_close(m_socket);

    server_log("connection closed (name='%s', max_ave_traffic=%d, ip=%s)\n", 
        m_name.c_str(), m_max_ave_traffic, m_ip.c_str());
}

/**
 * Update the traffic statistics. The average traffic is the number of bytes per
 * second, measured over periods of 8 seconds.
 */
void ServerClient::count_received_bytes(int bytes)
{
    if (next_period(m_ave_traffic_time, 8000)) m_ave_traffic_bytes = 0;

    m_last_receive_time = get_time();
    m_traffic_in += bytes;
    m_ave_traffic_bytes += bytes;
    if (m_ave_traffic_bytes / 8 > m_max_ave_traffic)
        m_max_ave_traffic = m_ave_traffic_bytes / 8;
}

/**
 * Send as much of the waiting data as possible, the rest has to wait for the next round
 *
 * @return  false if the connection is lost
 */
bool ServerClient::send_waiting_data()
{
    int size_written = tcp_write(m_socket, m_stream_out.data(), m_stream_out.size());
    if (size_written == -1) return false;

    m_traffic_out += size_written;
    m_stream_out.erase(m_stream_out.begin(), m_stream_out.begin() + size_written);
    return true;
}

//! Time in milliseconds for the answer to check_connection(). The client that wants to log
//! in meanwhile does not wait longer than 5 seconds
#define CONNECTION_CHECK_TIME 3000

/**
 * Find out if a client is still there, because it takes a while until a lost connection
 * is noticed. The first call sends a request, which is answered by all clients.
 *
 * @return  1 - the client is there\n
 *          0 - there was no answer\n
 *         -1 - not known yet, try it again in the next round
 */
int ServerClient::check_connection()
{
    double now = get_time();
    double elapsed = get_time_diff(m_check_time, now);
//  Start again if nobody was interested in the result of the last check anymore
    if (m_check_time == 0 || elapsed < 0 || elapsed > 2 * CONNECTION_CHECK_TIME) {
        m_check_time = now;
        send_packet_back(SRV_KEEP_ALIVE, "");
        return -1;
    }

    double confirmation = tcp_last_confirmation(m_socket);
    if (m_last_receive_time > m_check_time || (confirmation >= 0 && confirmation < elapsed)) {
        m_check_time = 0;
        return 1;
    }
    return elapsed < CONNECTION_CHECK_TIME ? -1 : 0;
}

#endif

#define PACKET_HEADER_SIZE 8

static int stream_to_packet(std::string &stream, unsigned int &id, std::string &packet)
{
    if (stream.size() < PACKET_HEADER_SIZE) return 0;

    const char *p = stream.data();

    unsigned int size = swap_bytes(*(unsigned int *)p);
    if (size > PACKET_SIZE_LIMIT) return -1;

//  if the packet is still not completely transmitted, exit from this cycle
    if (stream.size() < PACKET_HEADER_SIZE + size) return 0;

    id = swap_bytes(*(unsigned int *)(p + 4));
    packet = std::string(p + PACKET_HEADER_SIZE, size);
    stream.erase(stream.begin(), stream.begin() + PACKET_HEADER_SIZE + size);
    return 1;
}

static bool packet_to_stream(std::string &stream, unsigned int id, const std::string &packet)
{
    unsigned int size = swap_bytes(packet.size());
    id = swap_bytes(id);
    
    stream += std::string((const char *)&size, sizeof(size));
    stream += std::string((const char *)&id, sizeof(id));
    stream += packet;

    return true;
}

#ifdef ENABLE_UFO2K_SERVER

//! Maximum number of packets from one client that are processed in one round
#define PACKETS_PER_ROUND_LIMIT 100

/**
 * Process the data that was received from a client
 *
 * @return  true  - everything is processed\n
 *          false - there may be more packets, they have to wait for the next round
 */
bool ServerDispatch::HandleSocket(int socket)
{
    ServerClient *client = m_clients_by_socket[socket];
    std::string &stream = client->m_stream;

    if (client->m_http) {
    //  The reply is already prepared, the rest of the request does not matter
        stream.clear();
        return true;
    }

    if (client->m_name.empty() && stream.size() >= 3 && stream[0] == 'G' && 
        stream[1] == 'E' && stream[2] == 'T') {
    //  HTTP request        
        client->m_http = true;
        std::string http_reply;
        http_reply += "HTTP/1.1 200 OK\r\n";
        http_reply += "Content-Type: text/html;charset=utf-8\r\n";
        http_reply += "Connection: close\r\n\r\n";
        std::string html_body;
        MakeHtmlReport(html_body);
        http_reply += html_body;
        client->m_stream_out += http_reply;
        server_log("http request from %s\n", client->m_ip.c_str());
        return true;
    }

    for (int i = 0; i < PACKETS_PER_ROUND_LIMIT; i++) {
        unsigned int id;
        std::string packet;

        int result = stream_to_packet(stream, id, packet);
        if (result == 0) return true;
        if (result < 0) {
            client->m_error = true;
            return true;
        }

        bool processed = false;
        try {
            processed = client->recv_packet(id, packet);
        }
        catch(std::exception &ex) {
        //  Nobody knows what is missing now, so it is better if this user starts again
            LOG_EXCEPTION(ex.what());
            client->m_error = true;
        }
    //  The connection will be closed, so ignore everything after an error
        if (client->m_error) return true;

        if (!processed) {
        //  Put the packet back to try it again in the next round
            std::string waiting_packet;
            packet_to_stream(waiting_packet, id, packet);
            stream.insert(0, waiting_packet);
            return true;
        }
    }

    return false;
}

//! Time in milliseconds for new connections in one round. This is enough to reject
//! thousands of them. But each login is written to the disk, which can take so long
//! that everybody else would have to wait if there were no limit
#define NEW_CONNECTIONS_TIME_LIMIT 100

//! Within this time (in milliseconds), an IP address can open five times as many
//! connections as it can have at the same time
#define NEW_CONNECTIONS_PERIOD 10000

/**
 * Count the connections from the same IP address
 *
 * @param address     IP address and port, the port does not matter
 * @param only_users  count only users who are logged in
 */
unsigned long ServerDispatch::CountConnections(const std::string &address, bool only_users)
{
    std::string::size_type length = address.find(':') + 1;
    unsigned long count = 0;

    std::map<int, ServerClient *>::iterator it = m_clients_by_socket.begin();
    while (it != m_clients_by_socket.end()) {
        ServerClient *client = it->second; it++;
        if (only_users && client->m_name.empty()) continue;
    //  This connection is about to be closed
        if (client->m_error) continue;
        if (client->m_ip.compare(0, length, address, 0, length) == 0) count++;
    }
    return count;
}

/**
 * Check if another connection from an IP address can be accepted
 */
bool ServerDispatch::CheckAddressLimits(const std::string &address)
{
    if (CONNECTIONS_PER_IP_LIMIT == 0) return true;

//  More connections than users are possible. A user can not log in with them, but gets
//  a message about the reason, and the status page is still available. In addition, all
//  users can come back at the same time while their lost connections are still open
    if (CountConnections(address, false) >= 2 * CONNECTIONS_PER_IP_LIMIT) return false;

//  Nobody has to connect again and again in a short time, except to try out
//  passwords or to keep the server busy
    if (next_period(m_new_connections_time, NEW_CONNECTIONS_PERIOD)) m_new_connections_by_ip.clear();
    unsigned long &count = m_new_connections_by_ip[address.substr(0, address.find(':'))];
    if (count >= 5 * CONNECTIONS_PER_IP_LIMIT) return false;
    count++;
    return true;
}

/**
 * Close the oldest connection without a login to make room for a new one
 *
 * @return  false if everybody is logged in
 */
bool ServerDispatch::CloseOldestConnection()
{
    ServerClient *oldest = NULL;

    std::map<int, ServerClient *>::iterator it = m_clients_by_socket.begin();
    while (it != m_clients_by_socket.end()) {
        ServerClient *client = it->second; it++;
        if (!client->m_name.empty()) continue;
        if (oldest == NULL || client->m_connection_time < oldest->m_connection_time) oldest = client;
    }
    if (oldest == NULL) return false;

    server_log("too many connections, closing the oldest one without login ip=%s\n", oldest->m_ip.c_str());
    delete oldest;
    return true;
}

/**
 * Close a new connection right away. There is only one log message per second, so
 * nobody can fill the disk just by trying again and again.
 */
void ServerDispatch::RejectConnection(int socket, const std::string &address, const char *reason)
{
    tcp_close(socket);
    m_rejected_connections++;

    if (next_period(m_last_rejection_time, 1000))
        server_log("rejected connection from %s, %s (%lu rejected so far)\n",
            address.c_str(), reason, m_rejected_connections);
}

void ServerDispatch::HandleNewConnections()
{
//  Check timeouts for authentication
    double now = get_time();

    std::map<int, ServerClient *>::iterator it = m_clients_by_socket.begin();
    while (it != m_clients_by_socket.end()) {
        ServerClient *client = it->second; it++;
        if (!client->m_name.empty()) continue;
        if (get_time_diff(client->m_connection_time, now) > (long)LOGIN_TIME_LIMIT) {
            server_log("connection timeout ip=%s\n", client->m_ip.c_str());
            delete client;
        }
    }

//  check for new clients
    do {
        std::string address;
        int newsock = tcp_accept(m_socket, address);
        if (newsock == -1) {
        //  There may be another reason than that nobody wants to connect at the moment
            static double last_error_time = 0;
            if (!tcp_error().empty() && next_period(last_error_time, 60000))
                server_log("can not accept a new connection: %s\n", tcp_error().c_str());
            return;
        }

        if (!validate_ip(address)) {
            RejectConnection(newsock, address, "address found in blacklist");
            continue;
        }

        if (!CheckAddressLimits(address)) {
            RejectConnection(newsock, address, "too many connections from this address");
            continue;
        }

        if (m_clients_by_socket.size() >= CONNECTIONS_COUNT_LIMIT && !CloseOldestConnection()) {
            RejectConnection(newsock, address, "too many connections");
            continue;
        }

        server_log("accepted connection from %s\n", address.c_str());

        ServerClient *client = CreateServerClient(newsock);
        if (client == NULL) {
            server_log("Error (client == NULL in ServerDispatch::HandleNewConnections)");
            exit(1);
        }
        client->m_ip = address;

    //  The login is usually already there
        HandleClient(client);
    } while (get_time_diff(now, get_time()) < NEW_CONNECTIONS_TIME_LIMIT);
}

/**
 * Read the data from a client and process it. The client is deleted if the connection
 * is lost or has to be closed.
 */
void ServerDispatch::HandleClient(ServerClient *client)
{
//  The connection was lost, and the user has logged in again with a new one
    if (client->m_error) {
        delete client;
        return;
    }

    int readlen = 0;
    char buffer[4096];

//  Never buffer more than the largest allowed packet, the rest has to wait
    while (client->m_stream.size() < PACKET_HEADER_SIZE + PACKET_SIZE_LIMIT &&
            (readlen = tcp_read(client->m_socket, buffer, sizeof(buffer))) > 0) {
        client->m_stream.append(buffer, readlen);
        client->count_received_bytes(readlen);
    }

//  Everything that arrived before a disconnect is still processed
    bool disconnected = (readlen == -1);
    if (disconnected && !tcp_error().empty())
        server_log("connection lost: %s\n", tcp_error().c_str());
    bool finished = HandleSocket(client->m_socket);
    if (client->m_error || (disconnected && finished && !client->m_http))
        delete client;
}

void ServerDispatch::Run(int sock)
{
    m_connection_time  = get_time();
    m_traffic_in       = 0;
    m_traffic_out      = 0;
    m_http_traffic_in  = 0;
    m_http_traffic_out = 0;
    m_socket           = sock;

    m_rejected_connections = 0;
    m_last_rejection_time  = 0;
    m_new_connections_time = 0;
    m_round_time           = get_time();

    double save_time     = get_time();
    double save_interval = 1000;

    while (!g_server_shutdown_flag) {

        if (g_server_reload_config_flag) {
            load_config();
            g_server_reload_config_flag = 0;
        }

        HandleNewConnections();
        
    //  This is not done before the new connections, so that the users who already have to wait
    //  are the first ones
        m_round_time = get_time();

    //  Loop through the clients and read the packets
        std::map<int, ServerClient *>::iterator it = m_clients_by_socket.begin();
        while (it != m_clients_by_socket.end()) {
            ServerClient *client = it->second; it++;
            HandleClient(client);
        }

    //  Loop through the clients and write the packets
        it = m_clients_by_socket.begin();
        while (it != m_clients_by_socket.end()) {
            ServerClient *client = it->second; it++;
            client->send_more_data();
            if (client->m_stream_out.empty()) continue;

            bool connected = client->send_waiting_data();
            if (!connected)
                server_log("socket write error: user '%s' from %s\n",
                    client->m_name.c_str(), client->m_ip.c_str());

            if (client->m_http && (!connected || client->m_stream_out.empty()))
                delete client;
        }

    //  Save the changes about once per second. If the disk is slow, do it less often (at
    //  least once per minute), so that the players do not have to wait for it all the time
        if (next_period(save_time, save_interval)) {
            SaveChanges(0);
            double duration = get_time_diff(save_time, get_time());
            save_interval = 1000 + 10 * (duration < 6000 ? duration : 6000);
            limit_log_size();
        }

        usleep(50000);
    }
}

//! Amount of data in bytes that can wait until a client is ready to receive it. This is
//! the memory that a single client can occupy
#define WAITING_DATA_LIMIT (16 * PACKET_SIZE_LIMIT)

/**
 * Send a packet. Everything that the client does not receive right now has to wait. If
 * this becomes too much, the connection will be closed.
 *
 * @return  false if the connection is lost or will be closed
 */
bool ServerClient::send_packet_back(unsigned int id, const std::string &packet)
{
    if (m_error) return false;

    packet_to_stream(m_stream_out, id, packet);
    if (!send_waiting_data()) return false;

    if (m_stream_out.size() > WAITING_DATA_LIMIT) {
        server_log("user '%s' does not receive the data, closing the connection\n", m_name.c_str());
        m_error = true;
        return false;
    }
    return true;
}

/**
 * Sent packet to all other successfully logged in players
 */
bool ServerClient::send_packet_all(unsigned int id, const std::string &packet)
{
    std::map<std::string, ServerClient *>::iterator it = m_server->m_clients_by_name.begin();
    while (it != m_server->m_clients_by_name.end()) {
        if (it->first != "" && it->first != m_name)
            it->second->send_packet_back(id, packet);
        it++;
    }
    return true;
}

#else

/****************************************************************************/

/**
 * Send as much of the waiting data as possible right now
 *
 * @return  false if the connection is lost
 */
static bool stream_to_socket(int socket, std::string &stream)
{
    int size_written = tcp_write(socket, stream.data(), stream.size());
    if (size_written == -1) return false;
    stream.erase(0, size_written);
    return true;
}

bool string_to_base64(const char *src, std::string &dst)
{
    static unsigned char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int a = 1, b = 1;

    while (true) {
        unsigned char buffer[3];
        unsigned char temp[4];

        int x;

        for (x = 0; x < 3 && *src != 0; x++)
            buffer[x] = (unsigned char)(*src++);

        if (x == 0) return true;

        if (x == 1) a=0;
        if (x == 2) b=0;
        temp[0] = alphabet[buffer[0] >> 2];
        temp[1] = alphabet[((buffer[0] & 3) << 4) | (buffer[1] >> 4) * a];
        temp[2] = x > 1 ? alphabet[((buffer[1] & 0xF) << 2) | (buffer[2] >> 6) * b] : '=';
        temp[3] = x > 2 ? alphabet[buffer[2] & 0x3F] : '=';

        dst.append(std::string((const char *)temp, 4));
    }
    return true;
}

/**
 * Split an address into the name of the host and the port
 */
static void split_address(const std::string &address, int default_port, std::string &host, int &port)
{
    std::string port_str;
    if (split_with_colon(address, host, port_str)) {
        port = atoi(port_str.c_str());
    }
    else {
        host = address;
        port = default_port;
    }
}

//! Time in seconds without an answer until the client gives up. It starts again with the
//! first move that does not arrive, so in the worst case it can take twice as long
#define SERVER_TIMEOUT 60

/**
 * Connect to a server
 *
 * @param ufo2000_server    host or host:port
 * @param http_proxy        host:port of a HTTP proxy, "disabled", or "auto" to use the
 *                          value of the environment variable http_proxy
 * @param http_proxy_login  user:password for the HTTP proxy
 * @param error_message     the reason if it failed
 */
bool ClientServer::connect(
    const std::string &ufo2000_server,
    const std::string &http_proxy,
    const std::string &http_proxy_login,
    std::string &error_message)
{
    std::string host;
    int port;
    split_address(ufo2000_server, 2000, host, port);

    std::string proxy = http_proxy;
    if (proxy == "disabled") proxy = "";
    if (proxy == "auto") proxy = getenv("http_proxy") ? getenv("http_proxy") : "";

    if (proxy.empty()) {
        m_socket = tcp_connect(host, port);
        if (m_socket == -1) {
            error_message = "Failed to connect to UFO2000 server: " + tcp_error();
            return false;
        }
        tcp_set_timeout(m_socket, SERVER_TIMEOUT);
        return true;
    }

//  The environment variable usually contains an URL like http://proxy.example.com:3128/
    if (proxy.compare(0, 7, "http://") == 0) proxy.erase(0, 7);
    proxy = proxy.substr(0, proxy.find('/'));

    std::string proxy_host;
    int proxy_port;
    split_address(proxy, 80, proxy_host, proxy_port);

    m_socket = tcp_connect(proxy_host, proxy_port);
    if (m_socket == -1) {
        error_message = "Failed to connect to HTTP proxy: " + tcp_error();
        return false;
    }
    tcp_set_timeout(m_socket, SERVER_TIMEOUT);
    char port_str[16];
    sprintf(port_str, ":%d", port);
    return open_http_tunnel(host + port_str, http_proxy_login, error_message);
}

/**
 * Let the HTTP proxy connect to the server. After this, it just forwards everything.
 */
bool ClientServer::open_http_tunnel(
    const std::string &ufo2000_server,
    const std::string &http_proxy_login,
    std::string &error_message)
{
    m_stream_out = "CONNECT " + ufo2000_server + " HTTP/1.1\r\n";
    if (!http_proxy_login.empty()) {
        std::string login_base64;
        string_to_base64(http_proxy_login.c_str(), login_base64);
        m_stream_out += "Proxy-Authorization: Basic " + login_base64 + "\r\n";
    }
    m_stream_out += "\r\n";

    error_message = "Invalid or no reply from HTTP proxy";

    std::string::size_type end_of_header = std::string::npos;
    for (int retry = 0; retry < 200 && end_of_header == std::string::npos; retry++) {
        if (retry > 0) usleep(50000);
        if (!stream_to_socket(m_socket, m_stream_out)) return false;
        bool connected = read_from_socket();
        end_of_header = m_stream.find("\r\n\r\n");
        if (!connected && end_of_header == std::string::npos) return false;
    }
    if (end_of_header == std::string::npos) return false;

    int http_code = 0;
    if (sscanf(m_stream.c_str(), "HTTP/%*s %d", &http_code) != 1) return false;
    if (http_code != 200) {
        char buffer[64];
        sprintf(buffer, "HTTP proxy returned error %d", http_code);
        error_message = buffer;
        return false;
    }

    m_stream.erase(0, end_of_header + 4);
    return true;
}

ClientServer::~ClientServer()
{
    if (m_socket != -1) tcp_close(m_socket);
}

bool ClientServer::send_packet(unsigned int id, const std::string &packet)
{
    packet_to_stream(m_stream_out, id, packet);
    return stream_to_socket(m_socket, m_stream_out);
}

bool ClientServer::send_packet(unsigned int id, const std::map<std::string, std::string> &packet)
{
    std::string buffer;
    encode_stringmap(packet, buffer);
    packet_to_stream(m_stream_out, id | SRV_ADVANCED_PACKET_MASK, buffer);
    return stream_to_socket(m_socket, m_stream_out);
}

bool ClientServer::send_delayed_packet()
{
    return stream_to_socket(m_socket, m_stream_out);
}

bool ClientServer::flush_sent_packets()
{
    while (!m_stream_out.empty()) {
        if (!stream_to_socket(m_socket, m_stream_out))
            return false;
    }
    return true;
}

/**
 * Read all data that has already arrived
 *
 * @return  false if the connection is lost
 */
bool ClientServer::read_from_socket()
{
    int readlen;
    char buffer[4096];

    while ((readlen = tcp_read(m_socket, buffer, sizeof(buffer))) > 0)
        m_stream.append(buffer, readlen);

    return readlen != -1;
}

/**
 * Get the next packet from the server
 *
 * @return  1 if there is one, 0 if there is none at the moment, or -1 if the connection is lost
 */
int ClientServer::recv_packet(unsigned int &id, std::string &packet)
{
    bool connected = read_from_socket();

//  Everything that arrived before the connection was lost is still processed
    int result = stream_to_packet(m_stream, id, packet);
    if (result == 0 && !connected) result = -1;
    if (result < 0) {
        m_connection_lost = true;
        return -1;
    }

    if (result && (id == SRV_KEEP_ALIVE)) {
        // send the same packet back to the server to confirm that 
        // we are still online, the rest of client code does not 
        // even need to know that we have received this packet
        send_packet(id, packet);
        return 0;
    }

    return result;
}

int ClientServer::wait_packet(unsigned int &id, std::string &buffer)
{
    for (int retry = 0; retry < 100; retry++) {
        if (!flush_sent_packets()) return -1;
        int res = recv_packet(id, buffer);
        if (res != 0) return res;
        usleep(50000);
    }
    return -1;
}

#endif

inline static unsigned char decode_unsigned_char(const unsigned char *& p, const unsigned char *limit)
{
    if (p < limit)
        return *p++;
    else
        return 0;
}

inline static void encode_unsigned_char(unsigned char value, std::string &buffer)
{
    buffer.push_back(value);
}

static unsigned int decode_unsigned_int(const unsigned char *& p, const unsigned char *limit)
{
    int  bitcount;
    unsigned int Value;
    unsigned char b;

    for (Value = 0, bitcount = 0; bitcount <= 32 - 7; bitcount += 7) {
        b = decode_unsigned_char(p, limit);
        if (b & 0x80) { Value |= (b & 0x7F) << bitcount; break; }
        Value |= b << bitcount;
    }

    return Value;
}

static void encode_unsigned_int(unsigned int nValue, std::string &buffer)
{
    unsigned char b;

    while (true) {
        b = (unsigned char)(nValue & 0x7F);
        nValue >>= 7;
        if (nValue == 0) { encode_unsigned_char((unsigned char)(b | 0x80), buffer); break; }
        encode_unsigned_char(b, buffer);
    }
}

int encode_stringmap(const std::map<std::string, std::string> &info, std::string &buffer)
{
    buffer = "";
    encode_unsigned_int(info.size(), buffer);

    std::map<std::string, std::string>::const_iterator it = info.begin();
    while (it != info.end()) {
        encode_unsigned_int(it->first.size(), buffer);
        encode_unsigned_int(it->second.size(), buffer);
        for (int i = 0; i < (int)it->first.size(); i++)
            encode_unsigned_char(it->first[i], buffer);
        for (int i = 0; i < (int)it->second.size(); i++)
            encode_unsigned_char(it->second[i], buffer);
        it++;
    }

    return buffer.size();
}

bool decode_stringmap(std::map<std::string, std::string> &info, const std::string &buffer)
{
    const unsigned char *p = (const unsigned char *)buffer.data();
    const unsigned char *limit = (const unsigned char *)buffer.data() + buffer.size();
    unsigned int num = decode_unsigned_int(p, limit);

    while (num-- && p < limit) {
        unsigned int keysize = decode_unsigned_int(p, limit);
        unsigned int valsize = decode_unsigned_int(p, limit);
        std::string key;
        std::string val;
        for (unsigned int i = 0; i < keysize && p < limit; i++)
            key.push_back(decode_unsigned_char(p, limit));
        for (unsigned int i = 0; i < valsize && p < limit; i++)
            val.push_back(decode_unsigned_char(p, limit));
        info[key] = val;
    }
    return true;
}
