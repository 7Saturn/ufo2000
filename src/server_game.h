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

#ifndef SERVER_GAME_H
#define SERVER_GAME_H

#include <deque>
#include "server_protocol.h"
#include "server_config.h"

#ifdef ENABLE_UFO2K_SERVER

class Server_Game_UFO
{
public:
    //! Creating record about a new game between a chosen users. Returns 0
    //! if the match could not be stored.
    static long int CreateGame(std::string playername1,std::string playername2);
    //! User tries to play in his unfinished game. If game is active (the opponent
    //! is active), method returns pointer to existing object, otherwise
    //! method creates a new object. Returns false if the user does not take
    //! part in this match.
    static bool ActivatePlayer(int game_id,ServerClientUfo* player);
    //! The user is getting offline, if his opponent is offline, the game
    //! object can be deleted till a next user activation.
    static void DeactivatePlayer(ServerClientUfo* player);
    //! Check if the match is in the database and nothing of it is missing
    static bool IsStored(long int game_id);
    //! Write everything to the database and save it permanently, see commit_changes()
    static void SaveChanges(int busy_timeout);
    //! Packet from user
    void PacketToServer(ServerClientUfo* sender, int packet_type,const std::string &packet);

    //! Packet of a match
    struct Packet {
        long int    id;         //!< the packets of each match are numbered starting from 1
        int         sender;     //!< position of the player who has sent it
        bool        delivered;  //!< the other player has received it immediately
        int         type;
        std::string data;
        long int    session_id;
    };
    //! Get the next packet of a match that is not in the database yet. Returns NULL if there
    //! is none
    static const Packet *GetUnsavedPacket(long int game_id, long int previous_id);

    long int game_id;
private:
    //! All packets that are not saved permanently yet. Some of them are already written to
    //! the database, but SQLite can still cancel this if there is an error
    std::deque<Packet> m_packets;
    std::deque<Packet>::size_type m_written;    //!< number of written packets
    std::string::size_type m_packets_size;      //!< memory in bytes
    long int m_last_packet;                     //!< number of the last packet
    unsigned long m_size;                       //!< size of all packets in bytes

    //! Pointers to clients, NULL if a client is not active
    ServerClientUfo *players[2];
    static std::map<long int, Server_Game_UFO *> active_games;

    static CommitResult Commit(int busy_timeout);
    static void CheckTransaction();
    static void DeleteOldGames();
    void WritePackets();
    void WriteDetails(const Packet &packet);
    void ForgetWrittenPackets();

    Server_Game_UFO(long int _game_id, long int last_packet, unsigned long size)
        : game_id(_game_id), m_written(0), m_packets_size(0), m_last_packet(last_packet), m_size(size)
    {
        players[0] = NULL;
        players[1] = NULL;
    }
};

#endif

#endif
