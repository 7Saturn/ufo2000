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

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <string>

#include "packet_format.h"
#include "unit_data.h"

// Each packet starts with the position of its sender, its number and its name
#define HEADER_SIZE   19    // length of "_Xcom_1_00042_MOVE_"
#define POSITION_POS   6
#define NUMBER_POS     8
#define NAME_POS      14
#define NAME_SIZE      4

// The packet of the version check before the match contains a number after this
#define VERSION_PREFIX "UFO2000 REVISION OF YOUR OPPONENT: "

/**
 * Kinds of values in the packets, see is_valid_number() and is_valid_text()
 */
enum ValueType {
    NO_VALUE = 0,

    NUMBER,         // number without any limits
    POSITIVE,       // number that is not negative
    CHECKSUM,       // hexadecimal number
    FLAG,           // yes or no
    UNIT,           // index of a soldier in the list of one player
    UNIT_COUNT,     // number of soldiers
    LEVEL,          // level of the map
    CELL,           // column or row of the map
    MAP_POINT,      // boundary of an area on the map
    FINE_LEVEL,     // height for shooting and throwing, a level has 12 of them
    FINE_CELL,      // position for shooting and throwing, a cell has 16 of them
    LEVEL_STEP,     // way of an elevator
    MAP_SIZE,       // width or height of the map in blocks of 10 cells
    LEVEL_COUNT,    // number of levels
    SCENARIO,       // type of the match
    OPTION,         // option of a scenario
    RULE,           // index of a rule
    SETTING,        // value of an option or a rule
    ACTION,         // see enum Action
    HAND,           // right or left hand
    PLACE,          // hands, backpack, ground etc.
    TIME_UNITS,     // time units for an action
    RESERVE_MODE,   // time that is kept for a reaction shot
    MORALE,         // change of the morale

    TEXT,           // text without any limits
    WEAPON_SET,     // name of a weapon set
    WEAPON_SETS,    // list of weapon sets
    TERRAIN,        // name of a terrain
    MAP_DATA,       // numbers of the map blocks
    UNIT_NAME,      // name of a soldier
    UNIT_STATS,     // struct MANDATA
    UNIT_ITEMS      // struct ITEMDATA
};

static const struct {
    const char *name;
    ValueType  values[10];
} packet_formats[] = {
    // At any time
    { "NOTE", { NO_VALUE } },
    { "QUIT", { NO_VALUE } },

    // In the mission planner
    { "EQLS", { WEAPON_SETS } },
    { "EQCH", { WEAPON_SET } },
    { "TCRC", { TERRAIN, CHECKSUM } },
    { "MDAT", { TERRAIN, MAP_SIZE, MAP_SIZE, LEVEL_COUNT, MAP_DATA } },
    { "SCEN", { SCENARIO, MAP_POINT, MAP_POINT, MAP_POINT, MAP_POINT } },
    { "RULE", { RULE, SETTING } },
    { "OPTN", { SCENARIO, OPTION, SETTING } },
    { "TLIM", { NUMBER } },
    { "P2ST", { FLAG } },
    { "ADUN", { UNIT, UNIT_NAME, NUMBER } },
    { "SEUN", { UNIT, LEVEL, CELL, CELL } },
    { "DEUN", { UNIT } },
    { "PDSZ", { UNIT_COUNT } },
    { "PDAT", { UNIT, LEVEL, CELL, CELL, UNIT_STATS, UNIT_ITEMS } },
    { "STRT", { FLAG } },

    // During the match, the first number usually is the one of a soldier
    { "IRND", { POSITIVE } },
    { "TURN", { NUMBER, TEXT } },
    { "MOVE", { NUMBER, LEVEL, CELL, CELL } },
    { "FACE", { NUMBER, CELL, CELL } },
    { "ELEV", { NUMBER, LEVEL_STEP } },
    { "POSE", { NUMBER } },
    { "DOOR", { NUMBER } },
    { "TACT", { NUMBER, FINE_LEVEL, FINE_CELL, FINE_CELL,
                        FINE_LEVEL, FINE_CELL, FINE_CELL, ACTION, HAND } },
    { "PRIM", { NUMBER, HAND, NUMBER, TIME_UNITS } },
    { "UNLO", { NUMBER } },
    { "LOAD", { NUMBER, HAND, PLACE } },
    { "TAKE", { NUMBER, PLACE, NUMBER, NUMBER } },
    { "DROP", { NUMBER, PLACE, NUMBER, NUMBER, TIME_UNITS } },
    { "RTIM", { NUMBER, RESERVE_MODE } },
    { "PANI", { NUMBER, NUMBER } },
    { "MORL", { MORALE } },
    { "DRAW", { FLAG } },

    // Only the server sends these two when a match is continued
    { "RSTP", { NO_VALUE } },
    { "VSRC", { NO_VALUE } }
};

bool read_packet_value(const std::string &packet, std::string::size_type &pos, int &value)
{
    value = 0;
    std::string::size_type end = packet.find('_', pos);
    if (end == std::string::npos) return false;

    std::string text = packet.substr(pos, end - pos);
    pos = end + 1;

    char *rest;
    long number = strtol(text.c_str(), &rest, 10);
    if (text.empty() || *rest != '\0' || number < INT_MIN || number > INT_MAX) return false;

    value = (int)number;
    return true;
}

bool read_packet_value(const std::string &packet, std::string::size_type &pos, unsigned int &value)
{
    value = 0;
    std::string::size_type end = packet.find('_', pos);
    if (end == std::string::npos) return false;

    std::string text = packet.substr(pos, end - pos);
    pos = end + 1;

    char *rest;
    unsigned long number = strtoul(text.c_str(), &rest, 16);
    if (text.empty() || *rest != '\0' || number > UINT_MAX) return false;

    value = (unsigned int)number;
    return true;
}

bool read_packet_value(const std::string &packet, std::string::size_type &pos, std::string &value)
{
    value = "";
    while (pos < packet.size()) {
        char c = packet[pos++];
        if (c == '_') return true;

        // Special characters: \\ \_ \n and \XX with a hexadecimal code
        if (c == '\\') {
            if (pos == packet.size()) break;
            c = packet[pos++];
            if (c == 'n') {
                c = '\n';
            }
            else if (c != '\\' && c != '_') {
                std::string code = packet.substr(pos - 1, 2);
                if (code.size() != 2 || !isxdigit((unsigned char)code[0]) ||
                        !isxdigit((unsigned char)code[1])) break;
                c = (char)strtol(code.c_str(), NULL, 16);
                pos++;
            }
        }
        value += c;
    }

    // The end of the text is missing, or there is something wrong with it
    pos = packet.size();
    value = "";
    return false;
}

/**
 * The limits are those of the constants and arrays in the game: SQUAD_LIMIT,
 * MAP_LEVEL_LIMIT, SCENARIO_NUMBER, NUMBER_OF_PLACES and so on. They are the
 * same for all versions, so they are only given as numbers here.
 */
static bool is_valid_number(ValueType type, int value)
{
    int min = 0, max = 0;

    switch (type) {
        case NUMBER:       min = INT_MIN; max = INT_MAX; break;
        case POSITIVE:     max = INT_MAX;                break;
        case FLAG:         max = 1;                      break;
        case UNIT:         max = 19;                     break;
        case UNIT_COUNT:   max = 20;                     break;
        case LEVEL:        max = 15;                     break;
        case CELL:         max = 59;                     break;
        case MAP_POINT:    max = 60;                     break;
        case FINE_LEVEL:   max = 16 * 12 - 1;            break;
        case FINE_CELL:    max = 60 * 16 - 1;            break;
        case LEVEL_STEP:   min = -15; max = 15;          break;
        case MAP_SIZE:     min = 2; max = 6;             break;
        case LEVEL_COUNT:  min = 1; max = 16;            break;
        case SCENARIO:     max = 8;                      break;
        case OPTION:       max = 2;                      break;
        case RULE:         max = 4;                      break;
        case SETTING:      max = 1000;                   break;
        case ACTION:       min = 1; max = 10;            break;
        case HAND:         min = 2; max = 3;             break;
        case PLACE:        max = 8;                      break;
        case TIME_UNITS:   max = 255;                    break;
        case RESERVE_MODE: max = 3;                      break;
        case MORALE:       min = -100; max = 100;        break;
        default:           return false;
    }
    return value >= min && value <= max;
}

/**
 * The list looks like 'name'=12345;'other name'=67890; with a backslash before
 * each quote that belongs to a name. Searching for the names in any other text
 * can take minutes.
 */
static bool is_valid_weapon_set_list(const std::string &text)
{
    std::string::size_type pos = 0;

    while (pos < text.size()) {
        if (text[pos] != '\'') return false;

        do {
            pos = text.find('\'', pos + 1);
            if (pos == std::string::npos) return false;
        } while (text[pos - 1] == '\\');

        std::string::size_type number = pos + 2;
        if (text.compare(pos, 2, "'=") != 0) return false;
        pos = text.find_first_not_of("0123456789", number);
        if (pos == std::string::npos || pos == number || text[pos] != ';') return false;
        pos++;
    }
    return true;
}

static bool is_valid_text(ValueType type, const std::string &text)
{
    switch (type) {
        case TEXT:
            return true;
        case WEAPON_SET:
            return text.size() < 200;
        case WEAPON_SETS:
            return is_valid_weapon_set_list(text);
        case TERRAIN:
            return text.size() < 128;
        case MAP_DATA:
            return text.size() <= 6 * 6;
        case UNIT_NAME:
            return text.size() < MAN_NAME_BUFSIZE;
        case UNIT_STATS: {
            MANDATA md;
            if (text.size() != sizeof(md)) return false;
            memcpy(&md, text.data(), sizeof(md));
            return memchr(md.Name, 0, sizeof(md.Name)) != NULL;
        }
        case UNIT_ITEMS: {
            ITEMDATA id;
            if (text.size() != sizeof(id)) return false;
            memcpy(&id, text.data(), sizeof(id));
            if (id.num > MAN_ITEMS_LIMIT) return false;
            for (int i = 0; i < id.num; i++) {
                // A clip has to follow the weapon it belongs to
                bool is_clip = (id.place[i] == 0xFF);
                if (is_clip && (i == 0 || id.place[i - 1] == 0xFF)) return false;
                if (!is_clip && !is_valid_number(PLACE, id.place[i])) return false;
            }
            return true;
        }
        default:
            return false;
    }
}

bool is_valid_game_packet(const std::string &packet, int sender)
{
    // Chat message
    if (packet.compare(0, 6, "_Xmes_") == 0) return true;

    // Version check before the match
    if (packet == "START" || packet == "QUIT") return true;
    if (packet.compare(0, strlen(VERSION_PREFIX), VERSION_PREFIX) == 0)
        return packet.find_first_not_of("0123456789", strlen(VERSION_PREFIX)) == std::string::npos;

    // All the other ones start with "_Xcom_1_00042_MOVE_" or similar
    if (packet.size() < HEADER_SIZE || packet.compare(0, 6, "_Xcom_") != 0 ||
            packet[NUMBER_POS - 1] != '_' || packet[NAME_POS - 1] != '_' ||
            packet[HEADER_SIZE - 1] != '_') return false;

    int position = packet[POSITION_POS] - '0';
    if (position != 1 && position != 2) return false;
    if (sender != 0 && position != sender) return false;

    std::string name = packet.substr(NAME_POS, NAME_SIZE);
    const ValueType *values = NULL;
    for (int i = 0; i < (int)(sizeof(packet_formats) / sizeof(packet_formats[0])); i++)
        if (name == packet_formats[i].name) values = packet_formats[i].values;
    if (values == NULL) return false;

    int number[10];
    std::string text;
    std::string::size_type pos = HEADER_SIZE;

    for (int i = 0; values[i] != NO_VALUE; i++) {
        if (values[i] == CHECKSUM) {
            unsigned int checksum;
            if (!read_packet_value(packet, pos, checksum)) return false;
        }
        else if (values[i] >= TEXT) {
            if (!read_packet_value(packet, pos, text) ||
                    !is_valid_text(values[i], text)) return false;
        }
        else {
            if (!read_packet_value(packet, pos, number[i]) ||
                    !is_valid_number(values[i], number[i])) return false;
        }
    }

    // Limits that depend on other values
    if (name == "MDAT") return (int)text.size() == number[1] * number[2];
    if (name == "TACT") return number[7] != 2;
    if (name == "RULE") {
        static const int max_value[5] = { 16, 1000, 1000, 2, 1 };
        return number[1] <= max_value[number[0]];
    }
    // Nobody can offer or accept a draw in the name of the other player
    if (name == "DRAW") return sender == 0 || number[0] == 2 - sender;
    if (name == "RSTP" || name == "VSRC") return sender == 0;

    return true;
}
