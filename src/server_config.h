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

#include "sqlite/sqlite3_plus.h"

#ifndef SERVER_CONFIG_H
#define SERVER_CONFIG_H

#ifdef ENABLE_UFO2K_SERVER

#define DB_FILENAME "ufo2000.db"
//! Time in milliseconds to wait if another program is using the database when the
//! server starts or stops. As long as it is running, it does not wait that long
#define DB_BUSY_TIMEOUT (60 * 1000)

extern int g_server_reload_config_flag;
//! Number of the signal that has told the server to stop, otherwise 0
extern volatile int g_server_shutdown_flag;

extern unsigned long g_srv_tcp_port;
extern unsigned long g_srv_players_count_limit;
extern unsigned long g_srv_connections_count_limit;
extern unsigned long g_srv_connections_per_ip_limit;
extern unsigned long g_srv_failed_logins_per_ip_limit;
extern unsigned long g_srv_new_users_per_ip_limit;
extern unsigned long g_srv_login_time_limit;
extern unsigned long g_srv_username_size_limit;
extern unsigned long g_srv_packet_size_limit;
extern unsigned long g_srv_log_size_limit;
extern unsigned long g_srv_matches_size_limit;
extern unsigned long g_srv_daemonize;
extern sqlite3::connection db_conn;

//! Result of commit_changes()
enum CommitResult {
    CHANGES_SAVED,
    CHANGES_PENDING,    //!< another program is using the database, they will be saved later
    CHANGES_LOST        //!< there was an error, so everything since the last time is gone
};

void begin_changes();
CommitResult commit_changes(int busy_timeout);
void log_exception(const char *file, int line, const char *text);
void limit_log_size();

#endif

void load_config();
void load_config(const std::string &pathname);
bool split_with_colon(const std::string &str, std::string &login, std::string &pass);
bool validate_ip(const std::string &ip);
bool is_control_character(char c);
void server_log(const char *fmt, ...);
void check_file_access();

#define LOG_EXCEPTION(x) log_exception(__FILE__, __LINE__, x)

#endif
