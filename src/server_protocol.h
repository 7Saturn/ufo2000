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

#ifndef __SERVER_PROTOCOL_H__
#define __SERVER_PROTOCOL_H__

#include "server.h"

// server replies
#define SRV_FAIL               0
#define SRV_OK                 1

// commands
#define SRV_LOGIN              2
#define SRV_MESSAGE            3
#define SRV_CHALLENGE          4
#define SRV_GAME_START_HOST    5
#define SRV_GAME_START_JOIN    6

// user status update notifications
#define SRV_USER_ONLINE        7
#define SRV_USER_OFFLINE       8
#define SRV_USER_CHALLENGE_IN  9
#define SRV_USER_CHALLENGE_OUT 10
#define SRV_USER_BUSY          11

#define SRV_GAME_PACKET        12
#define SRV_ENDGAME            13

#define SRV_DEBUG_MESSAGE      14

#define SRV_KEEP_ALIVE         15
#define SRV_DECLINE_CHALLENGE  16

#define SRV_GAME_CONTINUE_REQUEST  17
#define SRV_GAME_RECOVERY_START    18
#define SRV_GAME_REPLAY_REQUEST    19

#define SRV_SAVE_DEBUG_INFO        20

#define SRV_ADVANCED_PACKET_MASK   0x80000000

#ifdef ENABLE_UFO2K_SERVER

//! Maximum length of the information about a client in the database, for example its version
#define CLIENT_INFO_SIZE_LIMIT 100

class Server_Game_UFO;

class ServerClientUfo: public ServerClient
{
    std::set<std::string>  m_challenged_opponents;
    bool                   m_busy;
    bool                   m_login_delayed;
    bool                   m_password_valid; //!< has already been checked while the login is delayed
    bool                   m_invalid_packet; //!< has been reported in the log
    bool                   m_slowed_down;    //!< has been reported in the log
    std::string            m_realm;
    std::string            m_system;
    std::string            m_version;

    //! Amount of data that a client has sent recently
    class Traffic {
        double m_amount;
        double m_time;
    public:
        Traffic() : m_amount(0), m_time(0) { }
        double get_waiting_time(double size, double limit, double rate);
        bool check(double size, double limit, double rate);
    };
    Traffic                m_lobby_traffic;  //!< see check_lobby_traffic()

    //! Number of times that something has happened recently, for example with the same IP address
    class EventCounter {
        std::map<std::string, Traffic> m_events;
        double m_period;
        double m_start_time;
    public:
        EventCounter(double period) : m_period(period), m_start_time(0) { }
        double get_waiting_time(const std::string &key, unsigned long limit);
        void add(const std::string &key, unsigned long limit);
    };
    static EventCounter    m_failed_logins;
    static EventCounter    m_new_users;
    static std::set<std::string> m_known_users; //!< see remember_user()

    //! Match from the database that is sent to the client, see send_more_data()
    struct StoredMatch {
        long int game_id;
        bool     watch_only;    //!< the user does not continue the match, but only watches it
        bool     complete;      //!< there is nothing left to send
        bool     started;       //!< "START" has already been sent
        long int last_packet;   //!< number of the last packet that has been sent
        long int seen_packet;   //!< the user has already seen everything up to this packet
        double   request_time;

        StoredMatch() : game_id(0), watch_only(false), complete(true), started(false),
            last_packet(0), seen_packet(0), request_time(0) { }
    } m_stored_match;
public:
    static int             m_games_started;
    static std::string     m_last_user_name;
    static double          m_last_user_disconnect_time;
    
    ServerClientUfo(ServerDispatch *d, int s)
        : ServerClient(d, s), m_busy(false), m_login_delayed(false), m_password_valid(false),
          m_invalid_packet(false), m_slowed_down(false),
          game(NULL), session_id(0), debug_game_id(0), position(0) { }
    virtual ~ServerClientUfo();
    bool recv_packet(unsigned int id, const std::string &packet);
    void send_more_data();

    //! True while the client receives the packets of this match from the database
    bool is_receiving_match(long int game_id)
    {
        return m_stored_match.game_id == game_id && !m_stored_match.complete;
    }
    void stop_sending_match() { m_stored_match.complete = true; }

    const std::string & get_realm() { return m_realm; }
    const std::string & get_system() { return m_system; }
    const std::string & get_version() { return m_version; }

    // TODO - return right opponent.
    bool is_in_server_chat() { return !m_busy; }
    Server_Game_UFO* game;
    long int session_id;
    // game_id for user who doesn't really play the game but can send debug info (debug replay)
    long int debug_game_id;
    int position;

private:
    void logout();
    void remember_user();
    //! IP address without the port
    std::string get_address() { return m_ip.substr(0, m_ip.find(':')); }
    bool check_lobby_traffic(int size);
    bool check_stored_traffic(int size, int limit);
    bool is_repeated_request(long int game_id, bool watch_only);
    void start_sending_match(long int game_id, bool watch_only, long int seen_packet);
    bool add_user(const std::string &username, const std::string &password);
    int validate_user(const std::string &username, const std::string &password);
};

#endif

class ClientServerUfo: public ClientServer
{
public:
    bool login(const std::string &name, const std::string &pass,
        const std::string &realm, const std::string &system, const std::string &version,
        std::string &error_message);
    bool message(const std::string &text);
    bool challenge(const std::string &user);
    bool decline_challenge(const std::string &user);
    //! Send request to server to resume unfinished game
    bool resume_game();
    bool resume_game_debug(std::string game_id);
};

#endif
