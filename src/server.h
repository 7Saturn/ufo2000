#ifndef __SERVER_H__
#define __SERVER_H__

#ifdef _MSC_VER
#pragma warning(disable:4786)
#endif

#include <string>
#include <map>
#include <set>

// Maximum number of authenticated users allowed on server
#define PLAYERS_COUNT_LIMIT g_srv_players_count_limit
// Maximum number of connections
#define CONNECTIONS_COUNT_LIMIT g_srv_connections_count_limit
//! Maximum number of authenticated users with the same IP address (0 = no limit)
#define CONNECTIONS_PER_IP_LIMIT g_srv_connections_per_ip_limit
//! Maximum number of failed logins per hour with the same IP address (0 = no limit)
#define FAILED_LOGINS_PER_IP_LIMIT g_srv_failed_logins_per_ip_limit
//! Maximum number of new users per day with the same IP address (0 = no limit)
#define NEW_USERS_PER_IP_LIMIT g_srv_new_users_per_ip_limit
// Number of miliseconds for users to login (after this time the socket 
// will be closed)
#define LOGIN_TIME_LIMIT g_srv_login_time_limit
// The maximum length of user name
#define USERNAME_SIZE_LIMIT g_srv_username_size_limit
// Maximum size of data packet
#ifdef ENABLE_UFO2K_SERVER
#define PACKET_SIZE_LIMIT g_srv_packet_size_limit
#else
#define PACKET_SIZE_LIMIT 65536
#endif

//! Encode std::map<std::string, std::string> into a single string
int encode_stringmap(const std::map<std::string, std::string> &info, std::string &buffer);
//! Decode std::map<std::string, std::string> from a string
bool decode_stringmap(std::map<std::string, std::string> &info, const std::string &buffer);

/**
 * Client side client-server connection
 *
 * @ingroup network
 */
class ClientServer
{
    std::string m_stream;
    std::string m_stream_out;
    int         m_socket;
    bool        m_connection_lost;

    bool open_http_tunnel(
        const std::string &host,
        const std::string &proxy_login,
        std::string &error_message);
    bool read_from_socket();
public:
    ClientServer() : m_socket(-1), m_connection_lost(false) { }
    virtual ~ClientServer();
    bool connect(
        const std::string &host,
        const std::string &proxy,
        const std::string &proxy_login,
        std::string &error_message);
    bool send_packet(unsigned int id, const std::string &packet);
    bool send_packet(unsigned int id, const std::map<std::string, std::string> &packet);
    bool send_delayed_packet();
    bool flush_sent_packets();
    int recv_packet(unsigned int &id, std::string &packet);
    int wait_packet(unsigned int &id, std::string &buffer);
    //! True as soon as recv_packet() has reported that the connection is lost
    bool connection_lost() const { return m_connection_lost; }
};

#ifdef ENABLE_UFO2K_SERVER

//! Difference between two results of get_time() in milliseconds
inline double get_time_diff(double x, double y)
{
    return y - x;
}

bool next_period(double &start, double length);

class ServerDispatch;

/**
 * Server side client-server connection
 *
 * @ingroup network
 */
class ServerClient
{
protected:
    friend class    ServerDispatch;
    friend class    Server_Game_UFO;
    std::string     m_name;
    std::string     m_stream;
    std::string     m_stream_out;
    int             m_socket;
    bool            m_error;
    ServerDispatch *m_server;

    unsigned long   m_traffic_in;
    unsigned long   m_traffic_out;
    unsigned long   m_max_ave_traffic;
    unsigned long   m_ave_traffic_bytes;
    double          m_ave_traffic_time;
    double          m_connection_time;
    double          m_last_receive_time;
    double          m_check_time;

    std::string     m_ip;
    bool            m_http;

    void Run();
    void count_received_bytes(int bytes);
    bool send_waiting_data();
    int check_connection();

//  This function is called in every round. It can be used for sending a large amount
//  of data in portions
    virtual void send_more_data() { }

public:
    ServerClient(ServerDispatch *server, int socket);
    virtual ~ServerClient();
//  This function sends a data packet to the specified recipient
    bool send_packet_back(unsigned int id, const std::string &packet);
//  This function sends a packet to all users
    bool send_packet_all(unsigned int id, const std::string &packet);
//  This function sends a packet to the opponent of this user
    bool send_packet_opponent(unsigned int id, const std::string &packet);

//  Function that handles packets received from this client. If it returns false,
//  the packet has to wait for the next round (or there was an error)
    virtual bool recv_packet(unsigned int id, const std::string &packet) = 0;
};

/**
 * Dispatcher of the packets
 *
 * @ingroup network
 */
class ServerDispatch
{
public:
    friend class ServerClient;
    std::map<int, ServerClient *>         m_clients_by_socket;
    std::map<std::string, ServerClient *> m_clients_by_name;
    int                                   m_socket;

    double                                m_connection_time;
    unsigned long                         m_traffic_in;
    unsigned long                         m_traffic_out;
    unsigned long                         m_http_traffic_in;
    unsigned long                         m_http_traffic_out;

    unsigned long                         m_rejected_connections;
    double                                m_last_rejection_time;
    std::map<std::string, unsigned long>  m_new_connections_by_ip;
    double                                m_new_connections_time;

//  Start of the current round, see PASSWORD_TIME_LIMIT
    double                                m_round_time;

    unsigned long CountConnections(const std::string &address, bool only_users);
    bool CheckAddressLimits(const std::string &address);
    bool CloseOldestConnection();
    void RejectConnection(int socket, const std::string &address, const char *reason);
    void HandleNewConnections();
    void HandleClient(ServerClient *client);
    bool HandleSocket(int socket);
public:
    void Run(int sock);
    virtual ~ServerDispatch() {}
//  A function that is called when a new client wants to connect
    virtual ServerClient *CreateServerClient(int socket);
    virtual void MakeHtmlReport(std::string &html_body);
//  Save everything permanently, see commit_changes()
    virtual void SaveChanges(int busy_timeout);
};

#endif

#endif
