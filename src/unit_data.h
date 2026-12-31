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
 * @file unit_data.h
 * @brief Data of a soldier. It is sent to the other player in exactly this
 * form, so the structures must not be changed.
 */

#ifndef UNIT_DATA_H
#define UNIT_DATA_H

// Name length limit in characters
#define MAN_NAME_LEN 22
// Name buffer size (each character can take up to 6 bytes in UTF-8)
#define MAN_NAME_BUFSIZE (MAN_NAME_LEN * 6 + 1)
// Maximum number of items that a soldier can have
#define MAN_ITEMS_LIMIT 100

#pragma pack(1)
struct MANDATA
{
    char          Name[MAN_NAME_BUFSIZE];
    unsigned char TimeUnits;    //!< TU each turn for actions
    unsigned char Health;       //!< Hitpoints: when down to 0, soldier dies
    unsigned char Stamina;      //!< Actions like walking consume TU as well as energy
    unsigned char Reactions;    //!< Gives chances for reaction-fire
    unsigned char Strength;     //!< How much the soldier can carry without strain
    unsigned char Firing;       //!< Accuracy at firing weapons
    unsigned char Throwing;     //!< Accuracy at throwing (Grenades etc.)
    unsigned char Bravery;      //!< Bravery
    unsigned char SkinType;
    unsigned char fFemale;
    unsigned char Appearance;
}
#ifdef __GNUC__
__attribute__((packed))
#endif
;
#pragma pack()

#pragma pack(1)
struct ITEMDATA
{
    unsigned char num;
    unsigned int  item_type[MAN_ITEMS_LIMIT];
    unsigned char place[MAN_ITEMS_LIMIT];   //!< 0xFF - this is the clip of the previous item
    unsigned char x[MAN_ITEMS_LIMIT];
    unsigned char y[MAN_ITEMS_LIMIT];
}
#ifdef __GNUC__
__attribute__((packed))
#endif
;
#pragma pack()

#endif
