/*
This file is part of UFO2000 (http://ufo2000.sourceforge.net)

Copyright (C) 2000-2001  Alexander Ivanov aka Sanami
Copyright (C) 2002-2003  ufo2000 development team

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
#include <stdlib.h>
#include <string.h>
#include <stdexcept>

#include "server_protocol.h"
#include "server_config.h"
#include "server_socket.h"
#include "server_game.h"
#include "server_password.h"
#include "packet_format.h"
#include "md5/md5.h"

//! New users need a password with at least this number of characters
#define PASSWORD_SIZE_MIN 6

//! Checking a password is slow, and everybody else has to wait meanwhile. So if a round has already
//! taken this time (in milliseconds), the next user who wants to log in has to wait for another one
#define PASSWORD_TIME_LIMIT 100

/**
 * Calculate password hash for secure transmission of it over network and
 * storing it in the database. In order to protect from services like
 * http://passcracking.com/ a prefix 'ufo2000:' is always added to the 
 * password before calculating md5 hash.
 * @param pass password
 * @return password hash value
 */
static std::string ufo2000_get_password_hash(const std::string &pass)
{
    std::string result;
    md5_state_t md5_state;
    unsigned char md5_data[16];
    md5_init(&md5_state);
    md5_append(&md5_state, (md5_byte_t *)"ufo2000:", 8);
    md5_append(&md5_state, (md5_byte_t *)pass.data(), pass.size());
    md5_finish(&md5_state, (md5_byte_t *)md5_data);
    for (int i = 0; i < 16; i++) {
        char tmp[3];
        sprintf(tmp, "%02x", md5_data[i]);
        result.append(tmp);
    }
    return result;
}

bool split_with_colon(const std::string &str, std::string &login, std::string &password)
{
    bool colon_found = false;
    for (unsigned int i = 0; i < str.size(); i++) {
        if (!colon_found && str[i] == ':') {
            colon_found = true;
        } else if (!colon_found) {
            login.append(str.substr(i, 1));
        } else {
            password.append(str.substr(i, 1));
        }
    }
    return colon_found;
}

#ifdef ENABLE_UFO2K_SERVER

std::string ServerClientUfo::m_last_user_name = "";
double      ServerClientUfo::m_last_user_disconnect_time = 0;
int         ServerClientUfo::m_games_started = 0;

//! Time in milliseconds
#define ONE_HOUR (3600 * 1000.0)
#define ONE_DAY  (24 * ONE_HOUR)

ServerClientUfo::EventCounter ServerClientUfo::m_failed_logins(ONE_HOUR);
ServerClientUfo::EventCounter ServerClientUfo::m_new_users(ONE_DAY);
std::set<std::string> ServerClientUfo::m_known_users;

static std::string time_to_string(double t)
{
    char buffer[64];
    long days    = (long)(t / (24 * 3600 * 1000)); t -= (double)days * (24 * 3600 * 1000);
    long hours   = (long)(t / (3600 * 1000)); t -= (double)hours * (3600 * 1000);
    long minutes = (long)(t / (60 * 1000)); t -= (double)minutes * (60 * 1000);
    long seconds = (long)(t / 1000);

    if (days > 0)
        sprintf(buffer, "%ldd %02ldh %02ldm %02lds", days, hours, minutes, seconds);
    else if (hours > 0)
        sprintf(buffer, "%02ldh %02ldm %02lds", hours, minutes, seconds);
    else if (minutes > 0)
        sprintf(buffer, "%02ldm %02lds", minutes, seconds);
    else
        sprintf(buffer, "%lds", seconds);

    return buffer;
}

static std::string num_to_string(int x)
{
    char buffer[32];
    sprintf(buffer, "%d", x);
    return buffer;
}

/**
 * Replace the characters that have a special meaning in HTML. This is necessary for everything
 * that comes from the clients, otherwise they could put scripts on the status page.
 */
static std::string escape_html(const std::string &text)
{
    std::string result;
    for (size_t i = 0; i < text.size(); i++) {
        switch (text[i]) {
            case '&':  result += "&amp;";  break;
            case '<':  result += "&lt;";   break;
            case '>':  result += "&gt;";   break;
            case '"':  result += "&quot;"; break;
            case '\'': result += "&#39;";  break;
            default:   result += text[i];
        }
    }
    return result;
}

void ServerDispatch::MakeHtmlReport(std::string &html_body)
{
    double now = get_time();

    long traffic_in_cur = 0;
    long traffic_out_cur = 0;

    html_body = "<html><head><title>UFO2000 Matchmaker</title></head><body>";
    html_body += "<h3>UFO2000 matchmaking server.</h3><blockquote>";
    html_body += "<a href='http://ufo2000.sourceforge.net/'>Project home page (and the latest version download link)</a><br>";
    html_body += "<a href='http://www.xcomufo.com/forums/index.php?showforum=266'>Official Forum</a><br>";
    html_body += "<a href='http://ufo2000.xcomufo.com/results.php'>Official server battle statistics</a><br>";
    html_body += "<br></blockquote><hr><table border=1>";
    html_body += "<tr><td>user name<td>ufo2000 version<td>system<td>bytes from<td>bytes to<td>max average traffic<td>time online<td>status";

    // Report other players status
    std::map<std::string, ServerClient *>::iterator it = m_clients_by_name.begin();
    while (it != m_clients_by_name.end()) {
        ServerClientUfo *client = dynamic_cast<ServerClientUfo *>(it->second);

        html_body += "<tr><td>";
        html_body += escape_html(client->m_name);
        html_body += "<td>";
        if (client->get_version() == "" || client->get_realm() == "") {
            html_body += "?";
        } else {
            html_body += escape_html(client->get_realm() + " " + client->get_version());
        }
        html_body += "<td>";
        html_body += client->get_system() == "" ? "?" : escape_html(client->get_system());
        html_body += "<td>";
        html_body += num_to_string(client->m_traffic_in);
        traffic_in_cur += client->m_traffic_in;
        html_body += "<td>";
        html_body += num_to_string(client->m_traffic_out);
        traffic_out_cur += client->m_traffic_out;
        html_body += "<td>";
        html_body += num_to_string(client->m_max_ave_traffic);
        html_body += "<td>";
        html_body += time_to_string(get_time_diff(client->m_connection_time, now));
        html_body += "<td>";
        if (client->game) {
            char tmp_buff[100];
            sprintf(tmp_buff, "in game %d", (int)client->game->game_id);
            html_body += tmp_buff;
        } else if (client->is_in_server_chat()) {
            html_body += "in server chat";
        } else {
            html_body += "busy";
        }
        it++;
    }

    html_body += "</table>";
    html_body += "<br>";

    if (m_clients_by_name.size() == 0 && !ServerClientUfo::m_last_user_name.empty()) {
        html_body += "the last user ";
        html_body += escape_html(ServerClientUfo::m_last_user_name);
        html_body += " was here ";
        html_body += time_to_string(get_time_diff(ServerClientUfo::m_last_user_disconnect_time, now));
        html_body += " ago<br><br>";
    }

    html_body += "game server uptime = ";
    html_body += time_to_string(get_time_diff(m_connection_time, now)) + "<br>";
    html_body += "number of games started up to this moment = ";
    html_body += num_to_string(ServerClientUfo::m_games_started) + "<br>";
    html_body += "total incoming game traffic = ";
    html_body += num_to_string(m_traffic_in + traffic_in_cur) + "<br>";
    html_body += "total outcoming game traffic = ";
    html_body += num_to_string(m_traffic_out + traffic_out_cur) + "<br>";
    html_body += "total incoming HTTP traffic = ";
    html_body += num_to_string(m_http_traffic_in) + "<br>";
    html_body += "total outcoming HTTP traffic = ";
    html_body += num_to_string(m_http_traffic_out) + "<br>";
    html_body += "</body></html>";
}

//! Time in seconds until the server gives up if a user in the lobby does not answer. Other
//! users see this user in their list all the time, and can not know that nobody is there
#define LOBBY_TIMEOUT 60
//! The same during a match, which should survive a short network failure
#define MATCH_TIMEOUT 120

void ServerDispatch::SaveChanges(int busy_timeout)
{
    Server_Game_UFO::SaveChanges(busy_timeout);
}

ServerClient *ServerDispatch::CreateServerClient(int socket)
{
    tcp_set_timeout(socket, LOBBY_TIMEOUT);
    return new ServerClientUfo(this, socket);
}

ServerClientUfo::~ServerClientUfo()
{
    logout();
}

/**
 * Everything that has to be done when a user leaves the server
 */
void ServerClientUfo::logout()
{
    if(game)
        Server_Game_UFO::DeactivatePlayer(this);
        
    if (m_name != "") {
        // send information that the user is offline to all other users
        send_packet_all(SRV_USER_OFFLINE, m_name);

        // remove this user from challenge lists of other players
        std::map<std::string, ServerClient *>::iterator it = m_server->m_clients_by_name.begin();
        while (it != m_server->m_clients_by_name.end()) {
            ServerClientUfo *opponent = dynamic_cast<ServerClientUfo *>(it->second);
            opponent->m_challenged_opponents.erase(m_name);
            it++;
        }

        try {
            db_conn.executenonquery("\
            update ufo2000_user_sessions\
            set end=julianday('now') \
            where id=(%d);", session_id);
        } catch(std::exception &ex) {
            LOG_EXCEPTION(ex.what());
        }

        remember_user();

        // Save the name and disconnect time of user
        m_last_user_name = m_name;
        m_last_user_disconnect_time = get_time();

        m_server->m_clients_by_name.erase(m_name);
    }
}

/**
 * Check how long a client has to wait until it can send a new packet
 *
 * @return  time in milliseconds, 0 = it does not have to wait
 */
double ServerClientUfo::Traffic::get_waiting_time(double size, double limit, double rate)
{
    double now = get_time();
    double elapsed = get_time_diff(m_time, now);
    m_time = now;

//  It is negative if somebody has set the clock back
    if (elapsed > 0) m_amount -= rate * elapsed;
    if (m_amount < 0) m_amount = 0;

    return m_amount + size > limit ? (m_amount + size - limit) / rate : 0;
}

/**
 * Limit the amount of data from a client. It can send a lot at once, but not all the time.
 *
 * @param size   size of the new packet
 * @param limit  the client can send this amount at once
 * @param rate   after that, it can only send this amount per millisecond
 * @return       false if this is too much
 */
bool ServerClientUfo::Traffic::check(double size, double limit, double rate)
{
    if (get_waiting_time(size, limit, rate) > 0) return false;
    m_amount += size;
    return true;
}

/**
 * Check if something has happened too often. It is possible several times at once, but
 * after that, there has to be some time in between.
 *
 * @param key    there is a separate counter for each key, for example for each IP address
 * @param limit  maximum number within the period, 0 = no limit
 * @return       time in milliseconds until it is possible again, 0 = right now
 */
double ServerClientUfo::EventCounter::get_waiting_time(const std::string &key, unsigned long limit)
{
    std::map<std::string, Traffic>::iterator it = m_events.find(key);
    if (limit == 0 || it == m_events.end()) return 0;
    return it->second.get_waiting_time(1, limit, limit / m_period);
}

void ServerClientUfo::EventCounter::add(const std::string &key, unsigned long limit)
{
    if (limit == 0) return;
//  Forget them from time to time, most of the addresses do not come back
    if (next_period(m_start_time, 24 * m_period)) m_events.clear();
    m_events[key].check(1, limit, limit / m_period);
}

/**
 * Remember that the user has been online with this IP address. If somebody else with the
 * same address tries out passwords, this user can still log in, for example to continue a
 * match after a connection loss.
 */
void ServerClientUfo::remember_user()
{
    static double start_time = 0;
    if (next_period(start_time, ONE_DAY)) m_known_users.clear();
    m_known_users.insert(get_address() + " " + m_name);
}

//! Number of bytes that a user can send in the lobby at once. After some time without a
//! message, the user can do this again, because the counter decreases by 1000 per second
#define LOBBY_TRAFFIC_LIMIT 5000
//! This is added to the size of each packet, because many short ones are a problem, too
#define LOBBY_PACKET_COST 500

/**
 * Everybody else has to receive the messages from the lobby, so a user can only send a
 * limited amount of them. Nobody can type that fast.
 *
 * @param size  size of the packet
 * @return      false if this is too much
 */
bool ServerClientUfo::check_lobby_traffic(int size)
{
    return m_lobby_traffic.check(LOBBY_PACKET_COST + size, LOBBY_TRAFFIC_LIMIT, 1);
}

//! Number of bytes for the database that can come from an IP address at once. After that,
//! it is only STORED_TRAFFIC_RATE (in bytes per millisecond) for each of the players that
//! are allowed there. This is several times as much as they need for a match
#define STORED_TRAFFIC_LIMIT (16 * PACKET_SIZE_LIMIT)
#define STORED_TRAFFIC_RATE 5
//! This is added to the size of each packet, because it also needs space in the database
#define STORED_PACKET_COST 100

/**
 * Everything that belongs to a match and all debug messages are stored in the database, so
 * a client can only send a limited amount of them. The limit is valid for all players with
 * the same IP address, otherwise it would be enough to log in again.
 *
 * @param size   size of the packet
 * @param limit  this amount can come from the IP address at once
 * @return       false if this is too much
 */
bool ServerClientUfo::check_stored_traffic(int size, int limit)
{
    static std::map<std::string, Traffic> traffic_by_ip;
    static double start_time = 0;
//  Forget the addresses from time to time, most of them do not come back
    if (next_period(start_time, 600000)) traffic_by_ip.clear();

//  If there is no limit for an address, each connection has its own one
    std::string address = m_ip;
    double rate = STORED_TRAFFIC_RATE;
    if (CONNECTIONS_PER_IP_LIMIT > 0) {
        address = get_address();
        rate *= CONNECTIONS_PER_IP_LIMIT;
    }
    return traffic_by_ip[address].check(STORED_PACKET_COST + size, limit, rate);
}

/**
 * Check if a client has just asked for the same match, for example because the user has
 * pressed the key twice. The client can not handle it if the match starts from the
 * beginning again.
 */
bool ServerClientUfo::is_repeated_request(long int game_id, bool watch_only)
{
    if (m_stored_match.game_id != game_id || m_stored_match.watch_only != watch_only) return false;

    double elapsed = get_time_diff(m_stored_match.request_time, get_time());
    if (m_stored_match.complete && (elapsed < 0 || elapsed > 3000)) return false;

    send_packet_back(SRV_MESSAGE, "server: The match is already on its way, please wait a moment");
    return true;
}

/**
 * Prepare to send a match from the database, send_more_data() does the rest
 *
 * @param watch_only   the user does not continue the match, but only watches it
 * @param seen_packet  the user has already seen everything up to this packet
 */
void ServerClientUfo::start_sending_match(long int game_id, bool watch_only, long int seen_packet)
{
    m_stored_match.game_id = game_id;
    m_stored_match.watch_only = watch_only;
    m_stored_match.complete = false;
    m_stored_match.started = false;
    m_stored_match.last_packet = 0;
    m_stored_match.seen_packet = seen_packet;
    m_stored_match.request_time = get_time();
}

//! Maximum number of packets from the database that are read for one client in one round
#define STORED_PACKETS_PER_ROUND_LIMIT 1000

/**
 * Send the next packets of a stored match. A long match has several megabytes, so it is
 * sent in portions. The rest stays in the database until the client is ready to receive it.
 */
void ServerClientUfo::send_more_data()
{
    StoredMatch &match = m_stored_match;
    std::string::size_type size = m_stream_out.size();
    if (match.complete || m_error || size >= PACKET_SIZE_LIMIT) return;

//  The server adds some packets in the name of the other player
    char packet_header[100];
    sprintf(packet_header, "_Xcom_%d_99999_", match.watch_only ? 2 : 3 - position);

    try {
        sqlite3::reader reader = db_conn.executereader("select command, packet_type, id "
            "from ufo2000_game_packets where game=%ld and id>%ld order by id;",
            match.game_id, match.last_packet);
        bool in_database = true;

        for (int i = 0; i < STORED_PACKETS_PER_ROUND_LIMIT && size < PACKET_SIZE_LIMIT; i++) {
            std::string packet;
            int packet_type;

            if (in_database) in_database = reader.read();
            if (in_database) {
                packet = reader.getstring(0);
                packet_type = reader.getint32(1);
                match.last_packet = reader.getint32(2);
            } else {
            //  If the database does not work, the last packets are only in memory
                const Server_Game_UFO::Packet *unsaved_packet =
                    Server_Game_UFO::GetUnsavedPacket(match.game_id, match.last_packet);
                if (unsaved_packet == NULL) {
                    match.complete = true;
                    break;
                }
                packet = unsaved_packet->data;
                packet_type = unsaved_packet->type;
                match.last_packet = unsaved_packet->id;
            }
            if (packet_type != SRV_GAME_PACKET) continue;

            bool is_start = (packet == "START");
            if (!is_start || !match.started) {
                send_packet_back(SRV_GAME_PACKET, packet);
                size += packet.size();
            }
            if (is_start) match.started = true;

        //  After this packet, the client shows the user what happens
            if (match.watch_only ? is_start : match.last_packet == match.seen_packet)
                send_packet_back(SRV_GAME_PACKET, std::string(packet_header) + "VSRC_");
        }
        reader.close();
    }
    catch(std::exception &ex) {
        LOG_EXCEPTION(ex.what());
    //  The user can log in again and try it once more
        m_error = true;
        return;
    }

//  The client has everything now, so the match goes on
    if (match.complete && !match.watch_only)
        send_packet_back(SRV_GAME_PACKET, std::string(packet_header) + "RSTP_");
}

/**
 * Check if a user can have this name. It must not be possible to send messages that look like
 * the ones of the server.
 */
static bool is_valid_name(const std::string &name)
{
    std::string lower_case;
    for (size_t i = 0; i < name.size(); i++) {
        if (is_control_character(name[i])) return false;
        lower_case += (char)tolower(name[i]);
    }
    return lower_case != "server";
}

/**
 * Check if a new user can have this name. Users who already have such a name can still use it.
 *
 * @param name  name in UTF-8
 * @return      the reason if the name is not possible, otherwise an empty string
 */
static std::string check_new_name(const std::string &name)
{
    if (name[0] == ' ' || name[name.size() - 1] == ' ')
        return "user name starts or ends with a space";

    // Many letters look exactly like one from another alphabet. If it was possible to mix them,
    // somebody could have the same name as another user or the server, at least on the screen.
    // The font of the client only contains these three alphabets
    bool latin = false, greek = false, cyrillic = false;
    for (size_t i = 0; i < name.size(); i++) {
        unsigned int c = (unsigned char)name[i];
        // All letters of these alphabets have one or two bytes
        if (c >= 0xC2 && c <= 0xDF && i + 1 < name.size() && (name[i + 1] & 0xC0) == 0x80) {
            i++;
            c = ((c & 0x1F) << 6) | (name[i] & 0x3F);
        }
        else if (c >= 128) {
            return "user name contains an invalid character";
        }

        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                (c >= 0x00C0 && c <= 0x024F && c != 0x00D7 && c != 0x00F7)) {
            latin = true;
        }
        else if (c >= 0x0370 && c <= 0x03FF) {
            greek = true;
        }
        else if ((c >= 0x0400 && c <= 0x045F) || c == 0x0490 || c == 0x0491) {
            cyrillic = true;
        }
        else if (c >= 128 || c == ':') {
            return "user name contains an invalid character";
        }
    }
    if (latin + greek + cyrillic > 1) return "user name contains different alphabets";

    try {
        std::string other_name = db_conn.executestring(
            "select name from ufo2000_users where name='%q' collate nocase;", name.c_str());
        if (!other_name.empty()) return "there is already a user '" + other_name + "'";
    }
    catch(std::exception &ex) {
        LOG_EXCEPTION(ex.what());
        return "database error";
    }
    return "";
}

//! Maximum length of a debug message, clients do not send more than this
#define DEBUG_MESSAGE_SIZE_LIMIT 2048
//! Maximum length of SRV_SAVE_DEBUG_INFO, for example "1_00042_-1234567890"
#define DEBUG_INFO_SIZE_LIMIT 32

bool ServerClientUfo::recv_packet(unsigned int id, const std::string &raw_packet)
{
    std::string packet = raw_packet;
    std::map<std::string, std::string> packet_properties;

    if (id & SRV_ADVANCED_PACKET_MASK) {
        id &= ~SRV_ADVANCED_PACKET_MASK;
        decode_stringmap(packet_properties, raw_packet);
    }

    // a connection belongs to one user only, so it is an error to log in again
    if (m_name != "" && id == SRV_LOGIN) {
        server_log("login failed: '%s' is already logged in on this connection\n", m_name.c_str());
        send_packet_back(SRV_FAIL, "You are already logged in");
        m_error = true;
        return false;
    }

    // only SRV_LOGIN packet is accepted from not authenticated users
    if (m_name == "" && id != SRV_LOGIN) {
        m_error = true;
        return false;
    }

    // this is only the answer to check_connection()
    if (id == SRV_KEEP_ALIVE)
        return true;

    // Old clients do not check what they receive, so the other player does not
    // get anything that could do harm to his computer
    if (game && id == SRV_GAME_PACKET && !is_valid_game_packet(packet, position)) {
        if (!m_invalid_packet)
            server_log("invalid packets from '%s' in match %ld\n", m_name.c_str(), game->game_id);
        m_invalid_packet = true;
        return true;
    }

    if (id == SRV_DEBUG_MESSAGE && packet.size() > DEBUG_MESSAGE_SIZE_LIMIT)
        packet.resize(DEBUG_MESSAGE_SIZE_LIMIT);

    if (id == SRV_SAVE_DEBUG_INFO) {
        // There is one for each packet of the match, but nobody needs to have all of them.
        // They can not use up everything, so the moves do not have to wait because of them
        if (packet.size() < 8 || packet.size() > DEBUG_INFO_SIZE_LIMIT ||
                !check_stored_traffic(packet.size(), STORED_TRAFFIC_LIMIT / 2))
            return true;
    } else if (game || id == SRV_DEBUG_MESSAGE) {
        // Nothing of this can be left out, so it has to wait. After this has happened once,
        // other players with the same IP address have priority
        if (!check_stored_traffic(packet.size(), STORED_TRAFFIC_LIMIT - (m_slowed_down ? PACKET_SIZE_LIMIT : 0))) {
            if (!m_slowed_down)
                server_log("user '%s' sends too much data, slowing down the connection\n", m_name.c_str());
            m_slowed_down = true;
            return false;
        }
    }

    if ((id == SRV_MESSAGE || id == SRV_CHALLENGE || id == SRV_ENDGAME ||
            id == SRV_GAME_REPLAY_REQUEST || id == SRV_GAME_CONTINUE_REQUEST) &&
            !check_lobby_traffic(packet.size())) {
        send_packet_back(SRV_MESSAGE, "server: That was too fast, please wait a moment and try it again");
        return true;
    }

    if (game) {
        game->PacketToServer(this, id, packet);
    } else {
        if (id == SRV_DEBUG_MESSAGE) {
        std::string param, val;
        split_with_colon(packet, param, val);

        try {
            sqlite3::command sql_cmd(db_conn, "\
            insert into ufo2000_debug_packets\
            (game, id, sender, time, param, value, session) values \
            (null, null, null, julianday('now'), ?, ?, ?);");
            sql_cmd.parameters.push_back(sqlite3::parameter(1, param.c_str(), param.size()));
            sql_cmd.parameters.push_back(sqlite3::parameter(2, val.c_str(), val.size()));
            sql_cmd.parameters.push_back(sqlite3::parameter(3, (long long int) session_id));
            sql_cmd.executenonquery();
        }
        catch(std::exception &ex) {
            LOG_EXCEPTION(ex.what());
        }
        }
    }

    // process incoming packet
    switch (id) {
        case SRV_LOGIN: {
            // some value just to stay alive with unexpected debug packet
            debug_game_id = 0;

            std::string login, password;
            bool short_password;

            if (packet_properties.empty()) {
                split_with_colon(packet, login, password);
                short_password = password.size() < PASSWORD_SIZE_MIN;
                password = ufo2000_get_password_hash(password);
            } else {
                login = packet_properties["name"];
                if (packet_properties.find("password_hash") != packet_properties.end()) {
                    password = packet_properties["password_hash"];
                    // Only the client knows the length. Old clients do not report it, but at least
                    // it is possible to recognize an empty password
                    short_password = packet_properties.find("short_password") != packet_properties.end() ||
                        password.size() < 32 || password == ufo2000_get_password_hash("");
                }
                else {
                    short_password = packet_properties["password"].size() < PASSWORD_SIZE_MIN;
                    password = ufo2000_get_password_hash(packet_properties["password"]);
                }
            }

            m_realm = packet_properties["realm"].substr(0, CLIENT_INFO_SIZE_LIMIT);
            m_system = packet_properties["system"].substr(0, CLIENT_INFO_SIZE_LIMIT);
            m_version = packet_properties["version"].substr(0, CLIENT_INFO_SIZE_LIMIT);

            if (login.size() > USERNAME_SIZE_LIMIT) {
                server_log("login failed: user name is too long (ip=%s)\n", m_ip.c_str());
                send_packet_back(SRV_FAIL, "User name is too long");
                m_error = true;
                break;
            }

            if (!is_valid_name(login)) {
                server_log("login failed: user name is not possible (ip=%s)\n", m_ip.c_str());
                send_packet_back(SRV_FAIL, "This user name is not possible");
                m_error = true;
                break;
            }

            // Nobody needs more attempts, except to find out the password of another player.
            // Users who have already been online with this address have a separate counter
            std::string failed_logins_key = get_address();
            if (m_known_users.count(failed_logins_key + " " + login) > 0)
                failed_logins_key += " " + login;

            double waiting_time = m_failed_logins.get_waiting_time(failed_logins_key, FAILED_LOGINS_PER_IP_LIMIT);
            if (waiting_time > 0) {
                server_log("login failed: too many failed logins from the same address (ip=%s)\n", m_ip.c_str());
                send_packet_back(SRV_FAIL, "Too many failed logins from your address, please try it again in " +
                    time_to_string(waiting_time + 1000));
                m_error = true;
                break;
            }

            if (!m_login_delayed)
                server_log("user login (name='%s', ip=%s)\n", login.c_str(), m_ip.c_str());

            if (login.size() == 0) {
                server_log("login failed: user name is too short\n");
                send_packet_back(SRV_FAIL, "User name is too short");
                m_error = true;
                break;
            }
            
            // This is not done again if the login has to wait for something else after it
            int validate_user_result = 1;
            if (!m_password_valid) {
                if (get_time_diff(m_server->m_round_time, get_time()) > PASSWORD_TIME_LIMIT) {
                    m_login_delayed = true;
                    return false;
                }
                validate_user_result = validate_user(login, password);
            }

            if (validate_user_result == -2) {
                server_log("login failed: the database does not work\n");
                send_packet_back(SRV_FAIL, "Login failed (database error), please try it again later");
                m_error = true;
                break;
            } else if (validate_user_result < 0) {
                m_failed_logins.add(failed_logins_key, FAILED_LOGINS_PER_IP_LIMIT);
                server_log("login failed: invalid password (ip=%s)\n", m_ip.c_str());
                send_packet_back(SRV_FAIL, "Login failed (invalid password)");
                m_error = true;
                break;
            } else if (validate_user_result == 0) {
                if (short_password) {
                    server_log("registration failed: password is too short\n");
                    send_packet_back(SRV_FAIL, "Registration failed (password is too short)");
                    m_error = true;
                    break;
                }

                std::string error_message = check_new_name(login);
                if (!error_message.empty()) {
                    server_log("registration failed: %s\n", error_message.c_str());
                    send_packet_back(SRV_FAIL, "Registration failed (" + error_message + ")");
                    m_error = true;
                    break;
                }

                waiting_time = m_new_users.get_waiting_time(get_address(), NEW_USERS_PER_IP_LIMIT);
                if (waiting_time > 0) {
                    server_log("registration failed: too many new users from the same address (ip=%s)\n", m_ip.c_str());
                    send_packet_back(SRV_FAIL, "Too many new users from your address, please try it again in " +
                        time_to_string(waiting_time + 1000));
                    m_error = true;
                    break;
                }

                if (!add_user(login, password)) {
                    server_log("registration failed: the database does not work\n");
                    send_packet_back(SRV_FAIL, "Registration failed (database error), please try it again later");
                    m_error = true;
                    break;
                }
                m_new_users.add(get_address(), NEW_USERS_PER_IP_LIMIT);
                server_log("successful registration: %s\n", login.c_str());
            }
            m_password_valid = true;

            // The user may be back before the server has noticed that the old connection is lost
            if (m_server->m_clients_by_name.find(login) != m_server->m_clients_by_name.end()) {
                ServerClientUfo *old_client = dynamic_cast<ServerClientUfo *>(m_server->m_clients_by_name[login]);
                int result = old_client->check_connection();
                if (result == -1) {
                    m_login_delayed = true;
                    return false;
                }
                if (result == 1) {
                    server_log("login failed: already online\n");
                    send_packet_back(SRV_FAIL, "User with this name is already online");
                    m_error = true;
                    break;
                }

                server_log("old connection does not answer (name='%s', ip=%s)\n",
                    login.c_str(), old_client->m_ip.c_str());
                old_client->send_packet_back(SRV_MESSAGE, "server: You have logged in again, so this connection is closed");
                old_client->logout();
                // The connection does not belong to the user anymore. It is closed in this or
                // the next round, because ServerDispatch::Run() may need it right now
                old_client->m_name = "";
                old_client->m_error = true;
            }

            // check clients number limit
            if (m_server->m_clients_by_name.size() >= PLAYERS_COUNT_LIMIT) {
                server_log("login failed: too many players\n");
                send_packet_back(SRV_FAIL, "Too many players on server");
                m_error = true;
                break;
            }

            // check limit for users with the same address
            if (CONNECTIONS_PER_IP_LIMIT > 0 &&
                    m_server->CountConnections(m_ip, true) >= CONNECTIONS_PER_IP_LIMIT) {
                server_log("login failed: too many players from the same address\n");
                send_packet_back(SRV_FAIL, "Too many players from your address");
                m_error = true;
                break;
            }

            try {
                db_conn.executenonquery("update ufo2000_sequences set seq_val=seq_val+1 where name='ufo2000_user_sessions';");
                session_id = db_conn.executeint32("select seq_val from ufo2000_sequences where name='ufo2000_user_sessions';");
                db_conn.executenonquery("\
                insert into ufo2000_user_sessions\
                (id, user, begin, realm, system, version) \
                values \
                (%d, '%q', julianday('now'), '%q', '%q', '%q');", session_id, login.c_str(),
                m_realm.c_str(), m_system.c_str(), m_version.c_str());
                db_conn.executenonquery("update ufo2000_users set last_login=julianday('now') where name='%q'",
                    login.c_str());
            } catch(std::exception &ex) {
                LOG_EXCEPTION(ex.what());
            }

            server_log("login ok\n");

            m_name = login;
            remember_user();
            send_packet_back(SRV_OK, "login ok");
            // send user list to a newly created user
            std::map<std::string, ServerClient *>::iterator it = m_server->m_clients_by_name.begin();
            while (it != m_server->m_clients_by_name.end()) {
                ServerClientUfo *opponent = dynamic_cast<ServerClientUfo *>(it->second);

                if (opponent->m_realm == m_realm) {
                    opponent->send_packet_back(SRV_USER_ONLINE, m_name);
                    if (opponent->m_busy)
                        send_packet_back(SRV_USER_BUSY, opponent->m_name);
                    else
                        send_packet_back(SRV_USER_ONLINE, opponent->m_name);
                }

                it++;
            }

        //  If we are alone on the server, show information about the last user disconnected
            if (m_server->m_clients_by_name.size() == 0 && !m_last_user_name.empty()) {
                double now = get_time();
                std::string message;
                send_packet_back(SRV_MESSAGE, "server: There are no other users connected now");
                send_packet_back(SRV_MESSAGE, "server: You have to wait for someone else before you can play games");
                message += "server: ";
                message += m_last_user_name;
                message += " was here ";
                message += time_to_string(get_time_diff(m_last_user_disconnect_time, now));
                message += " ago";
                send_packet_back(SRV_MESSAGE, message);
            }

            m_server->m_clients_by_name[m_name] = this;
            break;
        }
        case SRV_CHALLENGE: {
        //  Nobody can play against themselves
            if (packet == m_name) {
                server_log("challenge refused: '%s' vs '%s'\n", m_name.c_str(), packet.c_str());
                break;
            }

        //  Check that the opponent is currently online
            std::map<std::string, ServerClient *>::iterator it = m_server->m_clients_by_name.find(packet);
            if (it == m_server->m_clients_by_name.end()) {
                send_packet_back(SRV_USER_OFFLINE, packet);
                break;
            }

            ServerClientUfo *opponent = dynamic_cast<ServerClientUfo *>(it->second);

        //  Check that the opponent is not busy now
            if (opponent->m_busy) {
                send_packet_back(SRV_USER_BUSY, packet);
                break;
            }

        //  Try to find self in the opponent's challenge list
            if (opponent->m_challenged_opponents.find(m_name) != opponent->m_challenged_opponents.end()) {
            //  opponent found in the challenge list
                long int game_id = Server_Game_UFO::CreateGame(opponent->m_name, m_name);
                if (game_id == 0 ||
                    !Server_Game_UFO::ActivatePlayer(game_id, this) ||
                    !Server_Game_UFO::ActivatePlayer(game_id, opponent)) {
                //  The match could not be stored, so both players stay in the lobby
                    server_log("game start failed: '%s' vs '%s'\n", m_name.c_str(), packet.c_str());
                    if (game)
                        Server_Game_UFO::DeactivatePlayer(this);
                    opponent->m_challenged_opponents.erase(m_name);
                    m_challenged_opponents.erase(packet);
                    send_packet_back(SRV_DECLINE_CHALLENGE, packet);
                    opponent->send_packet_back(SRV_DECLINE_CHALLENGE, m_name);
                    send_packet_back(SRV_MESSAGE, "server: The match could not be started");
                    opponent->send_packet_back(SRV_MESSAGE, "server: The match could not be started");
                    break;
                }
                debug_game_id = game_id;
                opponent->debug_game_id = game_id;

                server_log("game start: '%s' vs '%s'\n", m_name.c_str(), packet.c_str());
                m_games_started++;

                send_packet_all(SRV_USER_BUSY, m_name);
                opponent->send_packet_all(SRV_USER_BUSY, packet);
                send_packet_back(SRV_GAME_START_JOIN, packet);
                opponent->send_packet_back(SRV_GAME_START_HOST, m_name);
                m_busy = true;
                opponent->m_busy = true;
                tcp_set_timeout(m_socket, MATCH_TIMEOUT);
                tcp_set_timeout(opponent->m_socket, MATCH_TIMEOUT);
                m_challenged_opponents.clear();
                opponent->m_challenged_opponents.clear();
            } else {
            //  insert the opponent into challenge list
                m_challenged_opponents.insert(packet);
                opponent->send_packet_back(SRV_USER_CHALLENGE_IN, m_name);
                send_packet_back(SRV_USER_CHALLENGE_OUT, packet);
            }
            break;
        }
        case SRV_MESSAGE: {
        // send message to all other logged in users
            for (size_t i = 0; i < packet.size(); i++)
                if (is_control_character(packet[i])) packet[i] = ' ';
            send_packet_all(SRV_MESSAGE, m_name + ": " + packet);
            break;
        }
        case SRV_ENDGAME: {
            m_busy = false;
            tcp_set_timeout(m_socket, LOBBY_TIMEOUT);

        //  Report other players status
            std::map<std::string, ServerClient *>::iterator it = m_server->m_clients_by_name.begin();
            while (it != m_server->m_clients_by_name.end()) {
                ServerClientUfo *opponent = dynamic_cast<ServerClientUfo *>(it->second);
                if (opponent->m_name != m_name && opponent->m_realm == m_realm) {
                    opponent->send_packet_back(SRV_USER_ONLINE, m_name);
                    if (opponent->m_busy)
                        send_packet_back(SRV_USER_BUSY, opponent->m_name);
                    else
                        send_packet_back(SRV_USER_ONLINE, opponent->m_name);
                }
                it++;
            }

            break;
        }
        case SRV_GAME_REPLAY_REQUEST: {
            long int game_id = atol(packet.c_str());
            if (is_repeated_request(game_id, true)) break;
            if (!Server_Game_UFO::IsStored(game_id)) {
                send_packet_back(SRV_MESSAGE, "server: There is no stored match with this number");
                break;
            }

            debug_game_id = game_id;
            send_packet_back(SRV_GAME_RECOVERY_START, "1");
            start_sending_match(game_id, true, 0);
            break;
        }
        case SRV_GAME_CONTINUE_REQUEST: {
            long int game_id, seen_packet;
            try {
                game_id = db_conn.executeint32("select max(game) from ufo2000_game_players where player='%q';", m_name.c_str());
                seen_packet = db_conn.executeint32("select last_sended_packet from ufo2000_game_players where player='%q' and game=%ld;", m_name.c_str(), game_id);
            }
            catch(std::exception &ex) {
                LOG_EXCEPTION(ex.what());
                send_packet_back(SRV_MESSAGE, "server: The match can not be continued at the moment, please try it again later");
                break;
            }
            if (is_repeated_request(game_id, false)) break;
            if (!Server_Game_UFO::IsStored(game_id)) {
                send_packet_back(SRV_MESSAGE, "server: There is no stored match that you can continue");
                break;
            }

            debug_game_id = game_id;
            if (Server_Game_UFO::ActivatePlayer(game_id, this)) {
                tcp_set_timeout(m_socket, MATCH_TIMEOUT);
                send_packet_back(SRV_GAME_RECOVERY_START, position == 1 ? "1" : "2");
                start_sending_match(game_id, false, seen_packet);
            }
            break;
        }
        case SRV_SAVE_DEBUG_INFO: {
            char str_packet_debug_id[100];
            strncpy(str_packet_debug_id, packet.c_str()+2, 5);
            str_packet_debug_id[5]=0;
            long int packet_debug_id=atol(str_packet_debug_id);
            try {
                db_conn.executenonquery("\
                insert into ufo2000_debug_log\
                (game, session, sender, id, time, type, value) \
                values (%d, %d, %d, %d, julianday('now'), 1, '%q');",
                debug_game_id, session_id, (int) (packet.c_str()[0]-'0'), packet_debug_id, packet.c_str()+8);
            } catch(std::exception &ex) {
                LOG_EXCEPTION(ex.what());
            }
            break;
        }
    }
    return true;
}

bool ServerClientUfo::add_user(const std::string &login, const std::string &password)
{
    try {
        db_conn.executenonquery("insert into ufo2000_users(name,password) values('%q','%q');", 
            login.c_str(), encode_password(ufo2000_get_password_hash(password)).c_str());
        return true;
    }
    catch(std::exception &ex) {
        LOG_EXCEPTION(ex.what());
    }
    return false;
}

/**
 * @return  0 - not registered\n
 *          1 - password valid\n
 *         -1 - password invalid\n
 *         -2 - the database does not work
 */
int ServerClientUfo::validate_user(const std::string &username, const std::string &password)
{
    try {
        if (!db_conn.executeint32("select count(*) from ufo2000_users where name='%q';", username.c_str()))
            return 0;
        std::string stored_password = db_conn.executestring(
            "select password from ufo2000_users where name='%q';", username.c_str());
        return check_password(ufo2000_get_password_hash(password), stored_password) ? 1 : -1;
    }
    catch(std::exception &ex) {
        LOG_EXCEPTION(ex.what());
    }
    return -2;
}

#else

bool ClientServerUfo::login(
    const std::string &name,
    const std::string &pass,
    const std::string &realm,
    const std::string &system,
    const std::string &version,
    std::string &error_message)
{
    std::map<std::string, std::string> packet;
    packet["name"] = name;
    packet["password_hash"] = ufo2000_get_password_hash(pass);
    // The server can not see this, but it does not accept a short password for new users
    if (pass.size() < PASSWORD_SIZE_MIN) packet["short_password"] = "yes";
    packet["realm"] = realm;
    packet["system"] = system;
    packet["version"] = version;

    if (!send_packet(SRV_LOGIN, packet)) {
        error_message = "Failed to connect";
        return false;
    }

    unsigned int id;
    if (wait_packet(id, error_message) == -1) {
        error_message = "Failed to connect";
        return false;
    }

    return id == SRV_OK;
};

bool ClientServerUfo::message(const std::string &text)
{
    return send_packet(SRV_MESSAGE, text);
}

bool ClientServerUfo::challenge(const std::string &user)
{
    if (!send_packet(SRV_CHALLENGE, user)) return false;
    return true;
}

bool ClientServerUfo::decline_challenge(const std::string &user)
{
    if (!send_packet(SRV_DECLINE_CHALLENGE, user)) return false;
    return true;
}

bool ClientServerUfo::resume_game()
{
    if (!send_packet(SRV_GAME_CONTINUE_REQUEST , "Game request")) return false;
    return true;
}

bool ClientServerUfo::resume_game_debug(std::string game_id)
{
    if (!send_packet(SRV_GAME_REPLAY_REQUEST , game_id)) return false;
    return true;
}

#endif
