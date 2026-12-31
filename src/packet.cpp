/*
This file is part of UFO2000 (http://ufo2000.sourceforge.net)

Copyright (C) 2000-2001  Alexander Ivanov aka Sanami
Copyright (C) 2002       ufo2000 development team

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

#include "stdafx.h"

#include "server_protocol.h"
#include "global.h"
#include "packet.h"
#include "packet_format.h"
#include "multiplay.h"
#include "units.h"

const char *Packet::strCommand[COMMAND_NUM] = {
    "NOTE", "QUIT", "TURN", "DOOR", "POSE", "PRIM", "UNLO", "LOAD",
    "TAKE", "DROP", "MOVE", "FACE", "TACT", "ADUN", "PDSZ", "PDAT",
    "SEUN", "DEUN", "MDAT", "STRT", "REST", "TLIM", "TCRC", "ELEV",
    "SCEN", "RULE", "OPTN", "PANI", "MORL", "RTIM", "P2ST", "EQLS",
    "DRAW", "IRND", "RSTP", "VSRC", "EQCH"
};

Packet::Packet()
{
    Position = 0;
    reset();
}

void Packet::reset()
{
    cur = 0;
    data = "";
}

extern Units local;
extern int build_crc();
extern int GAMELOOP;

void Packet::create(Command cmd)
{
    reset();
    assert (local.Position >= 1 && local.Position <= 2);
    char header[100];
    sprintf(header, "_Xcom_%d_%05d_%s_", local.Position, local.packet_num, strCommand[(int)cmd]);
    data = header;
    g_current_packet_num=local.packet_num;
    g_current_packet_pos=local.Position;
    local.packet_num++;
    
    if(GAMELOOP && net->gametype == GAME_TYPE_INTERNET_SERVER)
    {
        // send debug info to the server (crc)
        char debug_info[1000];
        sprintf(debug_info, "%d_%05d_%d", g_current_packet_pos, g_current_packet_num, build_crc());
        net->m_internet_server->send_packet(SRV_SAVE_DEBUG_INFO, std::string(debug_info));
    }
}

/**
 * Start reading a packet
 *
 * @param packet  received packet, is_valid_game_packet() has to be true for it
 * @return        command of the packet, or CMD_NONE if it does not have one
 */
Command Packet::command(const std::string &packet)
{
    reset();
    if (packet.compare(0, 6, "_Xmes_") == 0) {
        data = packet.substr(6);
        return CMD_MESSAGE;
    }
    if (packet.compare(0, 6, "_Xcom_") != 0) return CMD_NONE;

    // _Xcom_1_00042_MOVE_
    //       6 8     14   19
    Position = packet[6] - '0';
    g_current_packet_num = atol(packet.substr(8, 5).c_str());
    g_current_packet_pos = Position;
    data = packet.substr(19);

    std::string name = packet.substr(14, 4);
    for (int i = 0; i < COMMAND_NUM; i++)
        if (name == strCommand[i]) return (Command)i;
    return CMD_NONE;
}

Packet &Packet::operator<<(const std::string &x)
{
    for (int i = 0; i < (int)x.size(); i++) {
        if (x[i] == '_' || x[i] == '\\') {
            data += '\\';
            data += x[i];
        } else if (x[i] == '\n') {
            data += "\\n";
        } else if (x[i] < 0x20) {
            char code[10];
            sprintf(code, "\\%02X", (uint8)x[i]);
            data += code;
        } else {
            data += x[i];
        }
    }
    data += '_';
    return *this;
}

Packet &Packet::operator>>(std::string &x)
{
    read_packet_value(data, cur, x);
    return *this;
}

Packet &Packet::operator<<(int i)
{
    char number[100];
    sprintf(number, "%d_", i);
    data += number;
    return *this;
}

Packet &Packet::operator>>(int &i)
{
    read_packet_value(data, cur, i);
    return *this;
}

Packet &Packet::operator<<(uint32 i)
{
    char number[100];
    sprintf(number, "%08lX_", (unsigned long)i);
    data += number;
    return *this;
}

Packet &Packet::operator>>(uint32 &i)
{
    read_packet_value(data, cur, i);
    return *this;
}

BQ::BQ(int sz) {
}

BQ::~BQ() {
}

void BQ::put(const std::string &str)
{
    bq.push_back(str);
}

int BQ::get(std::string &str)
{
    if (bq.empty()) return 0;

    str = bq.front();
    bq.pop_front();
    return 1;
}
