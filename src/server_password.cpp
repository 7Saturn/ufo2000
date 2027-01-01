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
#include <string.h>
#include <map>
#include <stdexcept>

#include "server_config.h"
#include "server_password.h"

//! Number of rounds for new entries. A usual computer needs less than 0.1 seconds for this, and
//! somebody who tries out passwords has to do the same work for each of them
#define PASSWORD_ROUNDS 100000

//! Older versions have stored an MD5 hash with this number of characters
#define MD5_HASH_SIZE 32
//! This is the one for an empty password
#define MD5_HASH_EMPTY "9e0b603162441125b3cb5a3ae1fdab00"

static inline unsigned int rotate_right(unsigned int x, int bits)
{
    return (x >> bits) | (x << (32 - bits));
}

/**
 * Calculation of SHA-256 (see FIPS 180-4) for one block of a message
 *
 * @param hash   hash value of the previous blocks, it is replaced by the new one
 * @param block  64 bytes of the message as numbers with 32 bits (big endian)
 */
static void sha256_process(unsigned int hash[8], const unsigned int block[16])
{
    static const unsigned int constants[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
    };

    unsigned int w[64];
    for (int i = 0; i < 16; i++) w[i] = block[i];
    for (int i = 16; i < 64; i++) {
        unsigned int s0 = rotate_right(w[i - 15], 7) ^ rotate_right(w[i - 15], 18) ^ (w[i - 15] >> 3);
        unsigned int s1 = rotate_right(w[i - 2], 17) ^ rotate_right(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    unsigned int a = hash[0], b = hash[1], c = hash[2], d = hash[3];
    unsigned int e = hash[4], f = hash[5], g = hash[6], h = hash[7];
    for (int i = 0; i < 64; i++) {
        unsigned int s1 = rotate_right(e, 6) ^ rotate_right(e, 11) ^ rotate_right(e, 25);
        unsigned int t1 = h + s1 + ((e & f) ^ (~e & g)) + constants[i] + w[i];
        unsigned int s0 = rotate_right(a, 2) ^ rotate_right(a, 13) ^ rotate_right(a, 22);
        unsigned int t2 = s0 + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    hash[0] += a; hash[1] += b; hash[2] += c; hash[3] += d;
    hash[4] += e; hash[5] += f; hash[6] += g; hash[7] += h;
}

/**
 * HMAC (see RFC 2104) consists of two hash values, and the key is in the first block of both
 *
 * @param hash     hash value of this block
 * @param key      not more than 64 bytes
 * @param padding  0x36 for the first hash value, 0x5C for the second one
 */
static void start_hmac(unsigned int hash[8], const std::string &key, unsigned int padding)
{
    static const unsigned int initial_hash[8] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
    };
    unsigned int block[16];
    for (int i = 0; i < 16; i++) block[i] = padding * 0x01010101;
    for (int i = 0; i < (int)key.size(); i++)
        block[i / 4] ^= (unsigned int)(unsigned char)key[i] << (24 - i % 4 * 8);

    memcpy(hash, initial_hash, sizeof(initial_hash));
    sha256_process(hash, block);
}

/**
 * Prepare the second block, which is always the last one: the message for HMAC, an end mark and
 * the number of bits
 *
 * @param message  not more than 55 bytes
 */
static void set_last_block(unsigned int block[16], const std::string &message)
{
    std::string data = message + '\x80';
    memset(block, 0, 16 * sizeof(block[0]));
    for (int i = 0; i < (int)data.size(); i++)
        block[i / 4] |= (unsigned int)(unsigned char)data[i] << (24 - i % 4 * 8);
    block[15] = (64 + message.size()) * 8;
}

/**
 * The same if the message is a hash value
 */
static void set_last_block(unsigned int block[16], const unsigned int hash[8])
{
    memset(block, 0, 16 * sizeof(block[0]));
    memcpy(block, hash, 8 * sizeof(block[0]));
    block[8] = 0x80000000;
    block[15] = (64 + 32) * 8;
}

/**
 * Calculation of PBKDF2 with HMAC-SHA-256 (see RFC 8018)
 *
 * @param password  not more than 64 bytes
 * @param salt      not more than 51 bytes
 * @return          hash value with 64 hexadecimal digits
 */
static std::string pbkdf2_sha256(const std::string &password, const std::string &salt, int rounds)
{
    unsigned int first_start[8], second_start[8];
    start_hmac(first_start, password, 0x36);
    start_hmac(second_start, password, 0x5C);

    unsigned int block[16];
    set_last_block(block, salt + std::string("\0\0\0\1", 4));

    unsigned int result[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    for (int round = 0; round < rounds; round++) {
        unsigned int hash[8];
        memcpy(hash, first_start, sizeof(hash));
        sha256_process(hash, block);
        set_last_block(block, hash);
        memcpy(hash, second_start, sizeof(hash));
        sha256_process(hash, block);
        set_last_block(block, hash);
        for (int i = 0; i < 8; i++) result[i] ^= hash[i];
    }

    char text[8 * 8 + 1];
    for (int i = 0; i < 8; i++) sprintf(text + i * 8, "%08x", result[i]);
    return text;
}

static std::string encode_password(const std::string &md5_hash, const std::string &salt, int rounds)
{
    char prefix[40];
    sprintf(prefix, "pbkdf2-sha256$%d$", rounds);
    return prefix + salt + "$" + pbkdf2_sha256(md5_hash, salt, rounds);
}

/**
 * Prepare a password for the database
 *
 * @param md5_hash  hash value that older versions have stored
 */
std::string encode_password(const std::string &md5_hash)
{
    // It only has to be different for each user, so the random numbers of SQLite are good enough
    std::string salt = db_conn.executestring("select lower(hex(randomblob(16)));");
    return encode_password(md5_hash, salt, PASSWORD_ROUNDS);
}

/**
 * Compare a password with the one in the database
 *
 * @param md5_hash         hash value that older versions have stored
 * @param stored_password  content of the database
 */
bool check_password(const std::string &md5_hash, const std::string &stored_password)
{
    // This is only possible if convert_passwords() was not successful, or if somebody has
    // changed the database in the meantime
    if (stored_password.size() == MD5_HASH_SIZE) return stored_password == md5_hash;

    int rounds;
    char salt[33];
    if (sscanf(stored_password.c_str(), "pbkdf2-sha256$%d$%32[0123456789abcdef]", &rounds, salt) != 2 ||
            rounds < 1) return false;
    return encode_password(md5_hash, salt, rounds) == stored_password;
}

/**
 * Replace the hash values that older versions have stored. This does not need the passwords,
 * because the new values are calculated from the old ones.
 */
void convert_passwords()
{
    try {
        std::map<std::string, std::string> users;
        sqlite3::reader reader = db_conn.executereader(
            "select name, password from ufo2000_users where length(password)=%d;", MD5_HASH_SIZE);
        while (reader.read()) users[reader.getstring(0)] = reader.getstring(1);
        reader.close();
        if (users.empty()) return;

        server_log("Replacing the password hashes of %d users with safer ones, this takes some time\n",
            (int)users.size());

        std::map<std::string, std::string>::iterator it = users.begin();
        while (it != users.end()) {
            // The rest is done when the server starts again
            if (g_server_shutdown_flag) return;

            if (it->second == MD5_HASH_EMPTY)
                server_log("warning: the password of user '%s' is empty\n", it->first.c_str());
            db_conn.executenonquery("update ufo2000_users set password='%q' where name='%q';",
                encode_password(it->second).c_str(), it->first.c_str());
            it++;
        }
        server_log("All password hashes are replaced\n");
    }
    catch(std::exception &ex) {
        server_log("Can not replace all password hashes: %s\n", ex.what());
        return;
    }

    // SQLite does not overwrite everything that is not needed anymore, so many of the old hashes
    // could still be found in the file
    try {
        db_conn.executenonquery("vacuum;");
    }
    catch(std::exception &ex) {
        server_log("Unused parts of %s may still contain old password hashes, because 'vacuum' has failed: %s\n",
            DB_FILENAME, ex.what());
    }
}
