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

#include <time.h>
#include <math.h>
#include <string.h>
#include <vector>
#include "server_game.h"
#include "server_config.h"

std::map<long int, Server_Game_UFO *> Server_Game_UFO::active_games;

//! Space in bytes that is needed for a packet in addition to its data
#define PACKET_COST 100

//! Each match counts at least this number of bytes, so their number is also limited
#define GAME_COST 10000

//! Maximum size of a match in bytes. This is enough for about 200 turns with the largest map
//! and 20 soldiers on each side. Usually, it is enough for more than 600
#define MATCH_SIZE_LIMIT (256 * PACKET_SIZE_LIMIT)

//! Memory in bytes that a match can use for packets that are not saved yet. This is enough
//! for several hours, even if the database does not work the whole time
#define UNSAVED_PACKETS_LIMIT (32 * PACKET_SIZE_LIMIT)

//! Maximum number of matches without players that are kept because they are not saved yet
#define UNSAVED_GAMES_LIMIT 100

long int Server_Game_UFO::CreateGame(std::string playername1,std::string playername2)
{
//    sqlite3::connection db_conn(DB_FILENAME);
    CheckTransaction();
    try {
        long int game_id;
        db_conn.executenonquery("savepoint create_game;");
        do {
            db_conn.executenonquery("update ufo2000_sequences set seq_val=seq_val+1 where name='ufo2000_games';");
            game_id = db_conn.executeint32("select seq_val from ufo2000_sequences where name='ufo2000_games';");
        // The number is still in use if a running match got lost in the database
        } while (active_games.find(game_id) != active_games.end());
        db_conn.executenonquery("\
            insert into ufo2000_games\
            (id, last_received_packed, is_finished, errors, result, size, last_change) \
            values \
            (%d, 0, 'N', NULL, 0, %d, julianday('now'));", game_id, GAME_COST);
        db_conn.executenonquery("\
            insert into ufo2000_game_players\
            (game, player, last_sended_packet, position)\
            values\
            (%d, '%q', 0, 1);", game_id, playername1.c_str());
        db_conn.executenonquery("\
            insert into ufo2000_game_players\
            (game, player, last_sended_packet, position)\
            values\
            (%d, '%q', 0, 2);", game_id, playername2.c_str());
        db_conn.executenonquery("release create_game;");

        // The packets of a match are useless without the information who has played it, so
        // the players can not start if this can not be saved
        return Commit(0) == CHANGES_LOST ? 0 : game_id;
    }
    catch(std::exception &ex) {
        LOG_EXCEPTION(ex.what());
    }

    // Do not leave an incomplete match in the database. Without a transaction, SQLite has
    // already cancelled everything
    if (!db_conn.intransaction()) return 0;
    try {
        db_conn.executenonquery("rollback to create_game;");
        db_conn.executenonquery("release create_game;");
    }
    catch(std::exception &ex) {
        LOG_EXCEPTION(ex.what());
    }
    return 0;
}


bool Server_Game_UFO::ActivatePlayer(int game_id,ServerClientUfo* player)
{
    if(player->game)
        DeactivatePlayer(player);
    player->stop_sending_match();

    int position = 0;
    long int last_packet = 0, size = 0;
    try {
        // Not all packets are stored, so the last one may have a higher number than the last
        // one in the table
        last_packet = db_conn.executeint32("select max(last_received_packed,"
            " (select ifnull(max(id), 0) from ufo2000_game_packets where game=%d)) from ufo2000_games where id=%d;",
            game_id, game_id);
        size = db_conn.executeint32("select size from ufo2000_games where id=%d;", game_id);
        position = db_conn.executeint32(
        "select position from ufo2000_game_players where game=%d and player='%q';",
        game_id,player->m_name.c_str());
    }
    catch(std::exception &ex) {
        LOG_EXCEPTION(ex.what());
    }
    if (position != 1 && position != 2) {
        server_log("User '%s' does not take part in match %d.\n", player->m_name.c_str(), game_id);
        return false;
    }

    if (active_games.find(game_id) == active_games.end()) {
        active_games[game_id]=new Server_Game_UFO(game_id, last_packet, size);
        server_log("Game %d activated.\n", game_id);
    }
    player->position = position;
    player->game=active_games[game_id];
    player->game->players[player->position - 1] = player;
    return true;
}

void Server_Game_UFO::DeactivatePlayer(ServerClientUfo* player)
{
    // If both players have left, Commit() removes the match as soon as everything is saved
    player->game->players[player->position - 1] = NULL;
    player->game = NULL;
}

/**
 * Check if SQLite has cancelled the transaction because of an error. In this case, all
 * packets since the last commit have to be written again.
 */
void Server_Game_UFO::CheckTransaction()
{
    if (db_conn.intransaction()) return;

    std::map<long int, Server_Game_UFO *>::iterator it;
    for (it = active_games.begin(); it != active_games.end(); it++)
        it->second->m_written = 0;
    begin_changes();
}

/**
 * Write all new packets to the database. If this is not possible at the moment, they stay
 * in memory, so that SaveChanges() can try it again.
 */
void Server_Game_UFO::WritePackets()
{
    CheckTransaction();

    try {
        while (m_written < m_packets.size() && db_conn.intransaction()) {
            const Packet &packet = m_packets[m_written];

            // The debug info is already in ufo2000_debug_log, and nobody needs it to continue
            // the match
            if (packet.type != SRV_SAVE_DEBUG_INFO) {
                sqlite3::command sql_cmd(db_conn, "\
                    insert or replace into ufo2000_game_packets\
                    (game, id, sender, time, command, packet_type, session) values \
                    (?, ?, ?, julianday('now'), ?, ?, ?);");
                sql_cmd.parameters.push_back(sqlite3::parameter(1, (long long int)game_id));
                sql_cmd.parameters.push_back(sqlite3::parameter(2, (int)packet.id));
                sql_cmd.parameters.push_back(sqlite3::parameter(3, packet.sender));
                sql_cmd.parameters.push_back(sqlite3::parameter(4, (const void *)packet.data.data(), packet.data.size()));
                sql_cmd.parameters.push_back(sqlite3::parameter(5, packet.type));
                sql_cmd.parameters.push_back(sqlite3::parameter(6, (long long int)packet.session_id));
                sql_cmd.executenonquery();
            }
            m_written++;

            WriteDetails(packet);
        }
    }
    catch(std::exception &ex) {
        LOG_EXCEPTION(ex.what());
    }
}

/**
 * Write everything else that belongs to a packet, for example the result of the match
 */
void Server_Game_UFO::WriteDetails(const Packet &packet)
{
    try {
        // TODO: require the results to be confirmed by both players before registering in the database
        if (packet.data == "result:victory") {
            if (packet.sender == 1)
                db_conn.executenonquery("update ufo2000_games set is_finished='Y', result=1 where id=%d;",game_id);
            else
                db_conn.executenonquery("update ufo2000_games set is_finished='Y', result=2 where id=%d;",game_id);
            std::string winner = db_conn.executestring("select p.player from ufo2000_games g,ufo2000_game_players p where g.id=%d and g.id=p.game and g.result=p.position;", game_id);
            std::string looser = db_conn.executestring("select p.player from ufo2000_games g,ufo2000_game_players p where g.id=%d and g.id=p.game and g.result!=p.position;", game_id);
            double winner_score = db_conn.executedouble("select elo_score from ufo2000_users where name='%q';", winner.c_str());
            double looser_score = db_conn.executedouble("select elo_score from ufo2000_users where name='%q';", looser.c_str());
            double winner_expected = 1 / (1 + pow(10, ((looser_score - winner_score) / 400)));
            double looser_expected = 1 / (1 + pow(10, ((winner_score - looser_score) / 400)));
            double k;
            if (winner_score <= 2400)
                k = 32;
            else
                k = 16;
            db_conn.executenonquery("update ufo2000_users set elo_score=%f where name='%q';", winner_score + (k * (1 - winner_expected)), winner.c_str());
            if (looser_score <= 2400)
                k = 32;
            else
                k = 16;
            db_conn.executenonquery("update ufo2000_users set elo_score=%f where name='%q';", looser_score + (k * (0 - looser_expected)), looser.c_str());
            db_conn.executenonquery("update ufo2000_users set defeats=defeats+1 where name='%q';", looser.c_str());
            db_conn.executenonquery("update ufo2000_users set victories=victories+1 where name='%q';", winner.c_str());
        } else if (packet.data == "result:draw") {
            db_conn.executenonquery("update ufo2000_games set is_finished='Y', result=3 where id=%d;",game_id);
            std::string p = db_conn.executestring("select p.player from ufo2000_games g,ufo2000_game_players p where g.id=%d and g.id=p.game and p.position=%d;", 
                game_id, packet.sender);
            db_conn.executenonquery("update ufo2000_users set draws=draws+1 where name='%q';", p.c_str());
        }

        if(strstr(packet.data.c_str(), "UFO2000 REVISION OF YOUR OPPONENT: ")) {
            std::string version = packet.data.substr(strlen("UFO2000 REVISION OF YOUR OPPONENT: "), CLIENT_INFO_SIZE_LIMIT);
            db_conn.executenonquery("update ufo2000_games set client_version='%q' where id=%d;", version.c_str(), game_id);
        }
        if(strstr(packet.data.c_str(), "crc error") || strstr(packet.data.c_str(), "assert")) {
            db_conn.executenonquery("update ufo2000_games set error='%q' where id=%d;", packet.data.c_str(), game_id);
        }
    }
    catch(std::exception &ex) {
        LOG_EXCEPTION(ex.what());
    }

    try {
        db_conn.executenonquery("update ufo2000_games set last_received_packed=%d, size=%ld, last_change=julianday('now') where id=%d;",
            packet.id, (long)m_size, game_id);
        if (packet.delivered)
            db_conn.executenonquery("update ufo2000_game_players set last_sended_packet=%d where game=%d;",
                packet.id, game_id);
        else
            db_conn.executenonquery("update ufo2000_game_players set last_sended_packet=%d where game=%d and position=%d;",
                packet.id, game_id, packet.sender);

        if (packet.type == SRV_DEBUG_MESSAGE) {
            std::string param, val;
            split_with_colon(packet.data, param, val);

            sqlite3::command sql_cmd(db_conn, "\
            insert or replace into ufo2000_debug_packets\
            (game, id, sender, time, param, value, session) values \
            (?, ?, ?, julianday('now'), ?, ?, ?);");
            sql_cmd.parameters.push_back(sqlite3::parameter(1, (long long int)game_id));
            sql_cmd.parameters.push_back(sqlite3::parameter(2, (int)packet.id));
            sql_cmd.parameters.push_back(sqlite3::parameter(3, packet.sender));
            sql_cmd.parameters.push_back(sqlite3::parameter(4, param.c_str(), param.size()));
            sql_cmd.parameters.push_back(sqlite3::parameter(5, val.c_str(), val.size()));
            sql_cmd.parameters.push_back(sqlite3::parameter(6, (long long int)packet.session_id));
            sql_cmd.executenonquery();
        }
    }
    catch(std::exception &ex) {
        LOG_EXCEPTION(ex.what());
    }
}

/**
 * Remove all packets from memory that have been written to the database
 */
void Server_Game_UFO::ForgetWrittenPackets()
{
    for (; m_written > 0; m_written--) {
        m_packets_size -= PACKET_COST + m_packets.front().data.size();
        m_packets.pop_front();
    }
}

CommitResult Server_Game_UFO::Commit(int busy_timeout)
{
    CommitResult result = commit_changes(busy_timeout);
    int unsaved_games = 0;

    std::map<long int, Server_Game_UFO *>::iterator it = active_games.begin();
    while (it != active_games.end()) {
        Server_Game_UFO *game = it->second; it++;

        if (result == CHANGES_SAVED) game->ForgetWrittenPackets();
        if (result == CHANGES_LOST) game->m_written = 0;

        // Both players have left the match. They can continue it later, but until it is
        // saved, this is only possible as long as it stays in memory
        if (!game->players[0] && !game->players[1] &&
                (game->m_packets.empty() || ++unsaved_games > UNSAVED_GAMES_LIMIT)) {
            server_log("Game %ld deactivated.\n", game->game_id);
            active_games.erase(game->game_id);
            delete game;
        }
    }
    return result;
}

/**
 * Delete old matches if all of them together need too much space. Finished ones are deleted
 * first, and then the ones that nobody has played for the longest time.
 */
void Server_Game_UFO::DeleteOldGames()
{
    static double last_time = 0;
    if (g_srv_matches_size_limit == 0 || !next_period(last_time, 10000)) return;

    try {
        double size = db_conn.executedouble("select sum(size) from ufo2000_games;");
        if (size <= g_srv_matches_size_limit) return;

        // Delete a bit more than necessary, so that it takes a while until the next time. But
        // nobody should have to wait for the server because there are too many at once
        std::vector<long int> games;
        sqlite3::reader reader = db_conn.executereader(
            "select id, size from ufo2000_games where size>0 order by is_finished='N', last_change;");
        while (size > 0.9 * g_srv_matches_size_limit && games.size() < 1000 && reader.read()) {
            long int id = reader.getint32(0);
            if (active_games.find(id) != active_games.end()) continue;
            games.push_back(id);
            size -= reader.getint32(1);
        }
        reader.close();
        if (games.empty()) return;

        for (std::vector<long int>::size_type i = 0; i < games.size(); i++) {
            db_conn.executenonquery("delete from ufo2000_game_packets where game=%ld;", games[i]);
            db_conn.executenonquery("delete from ufo2000_game_players where game=%ld;", games[i]);
            db_conn.executenonquery("delete from ufo2000_games where id=%ld;", games[i]);
        }
        server_log("%d old matches deleted, because all matches together need too much space\n", (int)games.size());
    }
    catch(std::exception &ex) {
        LOG_EXCEPTION(ex.what());
    }
}

bool Server_Game_UFO::IsStored(long int game_id)
{
    // If the database does not work, the first packets may only be in memory
    if (active_games.find(game_id) != active_games.end()) return true;

    try {
        // Incomplete ones do not have a size, see prepare_db()
        return db_conn.executeint32("select count(*) from ufo2000_games where id=%ld and size>0;", game_id) == 1;
    }
    catch(std::exception &ex) {
        LOG_EXCEPTION(ex.what());
    }
    return false;
}

void Server_Game_UFO::SaveChanges(int busy_timeout)
{
    CheckTransaction();
    DeleteOldGames();
    // The server is about to stop, so this is the last chance to write the packets
    if (busy_timeout > 0) db_conn.setbusytimeout(busy_timeout);

    std::map<long int, Server_Game_UFO *>::iterator it;
    for (it = active_games.begin(); it != active_games.end(); it++) {
        it->second->WritePackets();
        // Do not wait again for each of the other matches
        if (it->second->m_written < it->second->m_packets.size()) db_conn.setbusytimeout(0);
    }
    Commit(busy_timeout);
}

const Server_Game_UFO::Packet *Server_Game_UFO::GetUnsavedPacket(long int game_id, long int previous_id)
{
    std::map<long int, Server_Game_UFO *>::iterator it = active_games.find(game_id);
    if (it == active_games.end()) return NULL;

    const std::deque<Packet> &packets = it->second->m_packets;
    if (packets.empty() || packets.back().id <= previous_id) return NULL;
    if (packets.front().id > previous_id) return &packets.front();
    return &packets[previous_id + 1 - packets.front().id];
}

void Server_Game_UFO::PacketToServer(ServerClientUfo* sender, int packet_type, const std::string &packet)
{
    if (packet_type != SRV_SAVE_DEBUG_INFO) {
        if (m_size > MATCH_SIZE_LIMIT) {
            server_log("too much data in match %ld, closing the connection of '%s'\n",
                game_id, sender->m_name.c_str());
            sender->m_error = true;
            return;
        }
        m_size += PACKET_COST + packet.size();
    }

    Packet new_packet;
    new_packet.id         = ++m_last_packet;
    new_packet.sender     = sender->position;
    new_packet.delivered  = false;
    new_packet.type       = packet_type;
    new_packet.data       = packet;
    new_packet.session_id = sender->session_id;

    // The other player receives the packet immediately, no matter if it can be saved. Only a
    // player who is still receiving the stored packets has to wait until it is his turn
    ServerClientUfo* recipient = players[2-sender->position];
    if (packet_type == SRV_GAME_PACKET && recipient && !recipient->is_receiving_match(game_id))
        new_packet.delivered = recipient->send_packet_back(SRV_GAME_PACKET, packet);

    // If the last packet could not be written, SaveChanges() tries it again later
    bool can_write = (m_written == m_packets.size());
    m_packets.push_back(new_packet);
    m_packets_size += PACKET_COST + packet.size();
    if (can_write) WritePackets();

    if (m_packets_size > UNSAVED_PACKETS_LIMIT) {
        server_log("too much unsaved data in match %ld, closing the connection of '%s'\n",
            game_id, sender->m_name.c_str());
        sender->m_error = true;
    }
}
