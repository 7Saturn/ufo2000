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

#ifdef _MSC_VER
#pragma warning(disable:4786)
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include <time.h>
#include <stdarg.h>
#include <string>
#include <vector>
#include <map>

#ifdef WIN32
#include <windows.h>
#define usleep(t) Sleep((t + 999) / 1000)
#else
#include <unistd.h>
#endif

#include "server.h"
#include "server_config.h"

#ifndef SERVER_LOG_FILENAME
#define SERVER_LOG_FILENAME "ufo2000-srv.log"
#endif

//! Not open until prepare_db(), because daemonize() closes all files
sqlite3::connection db_conn;

static std::map<std::string, unsigned long *> config_variables;

static unsigned long init_server_variable(const std::string name, unsigned long *val, unsigned long defval)
{
    config_variables[name] = val;
    return defval;
}

#define SERVER_CONFIG_VARIABLE(a, d) \
    unsigned long g_srv_##a = init_server_variable(#a, &g_srv_##a, d)

SERVER_CONFIG_VARIABLE(tcp_port,                2000);
// Maximum number of authenticated users allowed on server
SERVER_CONFIG_VARIABLE(players_count_limit,     200);
// Maximum number of connections (including non authenticated and
// http requests)
SERVER_CONFIG_VARIABLE(connections_count_limit, 256);
// Maximum number of authenticated users with the same IP address
// (0 = no limit). It also limits the number of all connections from
// this address, see ServerDispatch::CheckAddressLimits()
SERVER_CONFIG_VARIABLE(connections_per_ip_limit, 4);
// Maximum number of failed logins per hour with the same IP address
// (0 = no limit)
SERVER_CONFIG_VARIABLE(failed_logins_per_ip_limit, 10);
// Maximum number of new users per day with the same IP address
// (0 = no limit)
SERVER_CONFIG_VARIABLE(new_users_per_ip_limit,  10);
// Number of miliseconds for users to login (after this time the socket
// will be closed)
SERVER_CONFIG_VARIABLE(login_time_limit,        10000);
// The maximum length of user name
SERVER_CONFIG_VARIABLE(username_size_limit,     25);
// Maximum size of data packet
SERVER_CONFIG_VARIABLE(packet_size_limit,       65536);
// Maximum size of the log file in bytes (0 = no limit), see limit_log_size()
SERVER_CONFIG_VARIABLE(log_size_limit,          10000000);
// Maximum size of all stored matches in bytes (0 = no limit), see
// Server_Game_UFO::DeleteOldGames()
SERVER_CONFIG_VARIABLE(matches_size_limit,      1000000000);
// Daemonize or not (on unixen)
SERVER_CONFIG_VARIABLE(daemonize,           1);

struct ip_info
{
    unsigned int ip;
    unsigned int mask;
    ip_info(): ip(0), mask(0xFFFFFFFF) { }
    ip_info(unsigned int _ip, unsigned int _mask): ip(_ip), mask(_mask) { }
};

static std::vector<ip_info>  accept_ip;
static std::vector<ip_info>  reject_ip;

static std::string config_file_pathname;
static std::string server_log_pathname;

/**
 * Decode string into IP-address and mask
 */
static bool decode_ip(const char *buffer, unsigned int &ip, unsigned int &mask)
{
    unsigned int p1, p2, p3, p4, x;
    if (sscanf(buffer, "%u.%u.%u.%u /%u", &p1, &p2, &p3, &p4, &x) == 5) {
        if (p1 > 255 || p2 > 255 || p3 > 255 || p4 > 255) return false;
        ip   = (p1 << 24) | (p2 << 16) | (p3 << 8) | p4;
        mask = 0;
        for (int i = 31; i >= 0 && x > 0; i--, x--) mask |= 1 << i;
        return true;
    } else if (sscanf(buffer, "%u.%u.%u.%u", &p1, &p2, &p3, &p4) == 4) {
        if (p1 > 255 || p2 > 255 || p3 > 255 || p4 > 255) return false;
        ip   = (p1 << 24) | (p2 << 16) | (p3 << 8) | p4;
        mask = 0xFFFFFFFF;
        return true;
    }
    return false;
}

static bool check_ip_match(unsigned int ip, const ip_info &info)
{
    return (ip & info.mask) == (info.ip & info.mask);
}

/**
 * Parses text line and extracts variable name + value from it
 */
static bool get_variable(
    const std::string & str,
    std::string       & var,
    std::string       & val,
    char                comment_char,
    std::string       & comment_string)
{
    std::string::size_type comment_pos = str.find(comment_char);
    if (comment_pos == std::string::npos) {
        comment_pos = str.size();
        if (&comment_string != NULL) comment_string = "";
    } else {
        if (&comment_string != NULL) {
            comment_string = str.substr(
                comment_pos, str.find_last_not_of(" \t\n\r") - comment_pos + 1);
        }
    }

    if (comment_pos == 0) return false;

    std::string tmp = str.substr(0, str.find_last_not_of(" \t\n\r", comment_pos - 1) + 1);

    std::string::size_type eq = tmp.find('=');
    if (eq == std::string::npos) return false;
    std::string::size_type start = tmp.find_first_not_of(" \t\n\r");
    if (start == eq) return false;
    std::string::size_type end = tmp.find_last_not_of(" \t\n\r", eq - 1);

    var = tmp.substr(start, end - start + 1);

    std::string::size_type val_start = tmp.find_first_not_of(" \t\n\r", eq + 1);
    if (val_start == std::string::npos) val_start = eq + 1;

    val = tmp.substr(val_start);

    return true;
}

/** stub to reload config once we have its pathname */
void load_config()
{
    load_config(config_file_pathname);
}

void load_config(const std::string &pathname)
{
    char buffer[512];
    FILE *f = fopen(pathname.c_str(), "rt");
    if (f == NULL) {
        server_log("Error: can't open config file '%s': %s\n", pathname.c_str(), strerror(errno));
        printf("Error: can't open config file '%s'\n", pathname.c_str());
        return;
    }
    config_file_pathname.assign(pathname);

    /* make up default log file name - in current directory */
    server_log_pathname.assign("./");
    server_log_pathname.append(SERVER_LOG_FILENAME);


    reject_ip.clear();
    accept_ip.clear();

    while (fgets(buffer, 511, f)) {
        std::string var, val, comment;
        if (!get_variable(buffer, var, val, '#', comment)) continue;

        if (var == "reject_ip") {
            unsigned int ip, mask;
            if (!decode_ip(val.c_str(), ip, mask)) {
                server_log("invalid ip address format in config: %s\n", val.c_str());
            } else {
                server_log("config reject_ip = '%s' (0x%08X 0x%08X)\n", val.c_str(), (int)ip, (int)mask);
                reject_ip.push_back(ip_info(ip, mask));
            }
        } else if (var == "accept_ip") {
            unsigned int ip, mask;
            if (!decode_ip(val.c_str(), ip, mask)) {
                server_log("invalid ip address format in config: %s\n", val.c_str());
            } else {
                server_log("config accept_ip = '%s' (0x%08X 0x%08X)\n", val.c_str(), (int)ip, (int)mask);
                accept_ip.push_back(ip_info(ip, mask));
            }
        } else if (var == "server_log") {
            server_log_pathname.assign(val);
        } else if (config_variables.find(var) != config_variables.end()) {
            unsigned long old = *config_variables[var];
            *config_variables[var] = strtoul(val.c_str(), NULL, 10);
            if (old != *config_variables[var])
                server_log("config variable '%s' changed to %lu\n", var.c_str(), *config_variables[var]);
        } else {
            server_log("unrecognized variable in config: %s\n", var.c_str());
        }
    }
    fclose(f);
    server_log("config file '%s' loaded\n", pathname.c_str());
}

bool validate_ip(const std::string &ip_string)
{
    unsigned int ip = 0;
    unsigned int p1, p2, p3, p4;
    if (sscanf(ip_string.c_str(), "%u.%u.%u.%u", &p1, &p2, &p3, &p4) != 4)
        return false;
    ip = (p1 << 24) | (p2 << 16) | (p3 << 8) | p4;

    unsigned int i;
    for (i = 0; i < accept_ip.size(); i++)
        if (check_ip_match(ip, accept_ip[i])) return true;
    for (i = 0; i < reject_ip.size(); i++)
        if (check_ip_match(ip, reject_ip[i])) return false;
    return true;
}



/**
 * Check for line breaks and the like. They should not be in a text from a client, because
 * this could look like several messages.
 */
bool is_control_character(char c)
{
    return (unsigned char)c < ' ' || c == 127;
}

/**
 * Add a message to log file
 */
void server_log(const char *fmt, ...)
{
    time_t now = time(NULL);
    struct tm * t = localtime(&now);
    char timebuf[1000];
    strftime(timebuf, 1000, "%d/%m/%Y %H:%M:%S", t);
#ifndef WIN32
    snprintf(timebuf + strlen(timebuf), sizeof(timebuf) - strlen(timebuf), " [%d]", getpid());
#endif
    // Some messages contain text from the clients, so the length has to be limited
    char message[1000];
    va_list arglist;
    va_start(arglist, fmt);
    vsnprintf(message, sizeof(message), fmt, arglist);
    va_end(arglist);
    message[sizeof(message) - 1] = '\0';

    std::string::size_type length = strlen(message);
    if (length > 0 && message[length - 1] == '\n') message[length - 1] = '\0';
    for (char *c = message; *c != '\0'; c++)
        if (is_control_character(*c)) *c = ' ';

    FILE *flog = fopen(server_log_pathname.c_str(), "at");
    if (flog != NULL) {
        fprintf(flog, "%s %s\n", timebuf, message);
        fclose(flog);
    }
}

/**
 * The log file and the database contain information about the users, so nobody else should be
 * able to read them. The server creates them in this way, but this does not change the ones
 * that are already there.
 */
void check_file_access()
{
#ifndef WIN32
    const char *pathnames[] = { server_log_pathname.c_str(), DB_FILENAME };
    for (int i = 0; i < 2; i++) {
        struct stat info;
        if (stat(pathnames[i], &info) == 0 && S_ISREG(info.st_mode) && (info.st_mode & S_IROTH) != 0)
            server_log("warning: every user of this computer can read '%s'\n", pathnames[i]);
    }
#endif
}

/**
 * Start a new log file if the current one has become too large. The last two are kept (with
 * .1 and .2 at the end of the name), so there are never more than three of them.
 */
void limit_log_size()
{
    struct stat info;
    if (g_srv_log_size_limit == 0 || stat(server_log_pathname.c_str(), &info) != 0) return;
    if (!S_ISREG(info.st_mode) || (unsigned long)info.st_size <= g_srv_log_size_limit) return;

    std::string previous_log_pathname = server_log_pathname + ".1";
    std::string oldest_log_pathname = server_log_pathname + ".2";
    remove(oldest_log_pathname.c_str());
    rename(previous_log_pathname.c_str(), oldest_log_pathname.c_str());
    rename(server_log_pathname.c_str(), previous_log_pathname.c_str());
    // Start with an empty file even if it was not possible to rename the old one
    FILE *flog = fopen(server_log_pathname.c_str(), "wb");
    if (flog != NULL) fclose(flog);
}

int g_server_reload_config_flag = 0;
volatile int g_server_shutdown_flag = 0;

/**
 * Write an error to the log file. If the database does not work, almost every packet causes
 * the same error again, so it is only logged once per minute (others once per second).
 */
void log_exception(const char *file, int line, const char *text)
{
    static double last_time = 0;
    static std::string last_text;
    static int skipped = 0;

    if (!next_period(last_time, last_text == text ? 60000 : 1000)) {
        skipped++;
        return;
    }
    last_text = text;

    if (skipped > 0) server_log("%d errors have not been logged\n", skipped);
    skipped = 0;
    server_log("Exception Occured at %s:%d - %s\n", file, line, text);
}

/**
 * SQLite calls this function if another program is using the database. Most of the time,
 * it is available again a moment later. But everybody has to wait together with the
 * server, so it does not wait longer than one second within ten seconds.
 *
 * @return  0 if SQLite should not try it again, but report an error
 */
static int wait_for_database(void *, int)
{
    static double period_start = 0;
    static int waiting_time = 0;

    if (next_period(period_start, 10000)) waiting_time = 0;
    if (waiting_time >= 1000) return 0;

    waiting_time += 10;
    usleep(10000);
    return 1;
}

/**
 * From now on, collect all changes in the database until the next call of commit_changes()
 */
void begin_changes()
{
    db_conn.setbusyhandler(wait_for_database);
    try {
        db_conn.executenonquery("begin transaction;");
    }
    catch(std::exception &ex) {
        LOG_EXCEPTION(ex.what());
    }
}

/**
 * Save all changes in the database. This takes some time, so the server does not do it
 * after every single change. If it crashes, everything since the last call is lost.
 *
 * @param busy_timeout  time in milliseconds to wait if another program is using the
 *                      database. If this is not enough, the next call tries it again
 */
CommitResult commit_changes(int busy_timeout)
{
    static bool failed = false;
    static int saved_changes = 0;
    CommitResult result = CHANGES_SAVED;

    // SQLite has already cancelled the transaction because of an error. The reason is in
    // the log file
    if (!db_conn.intransaction()) {
        begin_changes();
        return CHANGES_LOST;
    }

    db_conn.setbusytimeout(busy_timeout);
    try {
        db_conn.executenonquery("commit;");
        // This does not mean anything if there was nothing to save
        if (failed && db_conn.totalchanges() != saved_changes) {
            server_log("The changes in the database can be saved again\n");
            failed = false;
        }
        saved_changes = db_conn.totalchanges();
    }
    catch(std::exception &ex) {
        if (!failed) server_log("Can not save the changes in the database: %s\n", ex.what());
        failed = true;
        result = db_conn.intransaction() ? CHANGES_PENDING : CHANGES_LOST;
    }

    if (result == CHANGES_PENDING) {
        db_conn.setbusyhandler(wait_for_database);
    }
    else {
        begin_changes();
    }
    return result;
}
