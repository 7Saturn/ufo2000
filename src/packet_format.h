/*
This file is part of UFO2000 (http://ufo2000.sourceforge.net)

Copyright (C) 2000-2001  Alexander Ivanov aka Sanami
Copyright (C) 2002-2005  ufo2000 development team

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

/**
 * @file packet_format.h
 * @brief Format of the packets that the players send to each other in a match
 *
 * Nobody can rely on these packets, because they come from the computer of
 * another player. So everything has to be checked before it is used. The server
 * does the same before it forwards a packet.
 */

#ifndef PACKET_FORMAT_H
#define PACKET_FORMAT_H

#include <string>

//@{
/**
 * Read a value from a packet and move on to the next one
 *
 * @param packet  packet or a part of it
 * @param pos     position of the value, it is changed to that of the next one
 * @param value   the value, or 0 or an empty text if it cannot be read
 * @return        false if there is no such value
 */
bool read_packet_value(const std::string &packet, std::string::size_type &pos, int &value);
bool read_packet_value(const std::string &packet, std::string::size_type &pos, unsigned int &value);
bool read_packet_value(const std::string &packet, std::string::size_type &pos, std::string &value);
//@}

/**
 * Check if a packet is complete and all its values are within the limits of
 * the game. This does not mean that it makes sense in the current situation.
 *
 * @param packet  packet from one of the players
 * @param sender  position of this player (1 or 2), or 0 if the packet can come
 *                from both of them and from the server
 */
bool is_valid_game_packet(const std::string &packet, int sender);

#endif
