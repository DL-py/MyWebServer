#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <fcntl.h>
#include <stdlib.h>
#include <cassert>
#include <sys/epoll.h>
#include <signal.h>
#include <sys/types.h>
#include <chrono>

#include "locker.h"
#include "threadpool.h"
#include "db/db_pool.h"
#include <mysql.h>
#include "./global/global.hpp"
#include "./http_utils/gzip.hpp"
#include "./http_utils/http_conn.h"
#include "./handler/handler.h"
#include "./config/config.hpp"
#include "./logs/run_log.hpp"

#define MAX_FD 65536
#define MAX_EVENT_NUMBER 10000

static volatile sig_atomic_t g_stop = 0;

static long long nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

/* Release connections that are idle or stuck mid-request. Runs in the main
   thread only, so it never races a worker. */
static void sweepConnections(HttpConn* users, long long now,
                             long long idleTimeoutMs, long long requestTimeoutMs)
{
    for (int fd = 0; fd < MAX_FD; ++fd)
    {
        if (!users[fd].isOpen())
        {
            continue;
        }
        /* Never reclaim a connection whose response is still in flight. */
        if (users[fd].hasPendingResponse())
        {
            continue;
        }
        if (users[fd].timedOut(now, idleTimeoutMs, requestTimeoutMs))
        {
            LogRecord(logger, LogLevel::LOG_INFO,
                      "close socket: connection timed out.\n");
            users[fd].closeConn();
        }
    }
}

static void stopHandler( int )
{
    g_stop = 1;
}

extern int addfd( int epollfd, int fd, bool one_shot );
extern int removefd( int epollfd, int fd );

void addsig( int sig, void( handler )(int), bool restart = true )
{
    struct sigaction sa;
    memset( &sa, '\0', sizeof( sa ) );
    sa.sa_handler = handler;
    if( restart )
    {
        sa.sa_flags |= SA_RESTART;
    }
    sigfillset( &sa.sa_mask );
    assert( sigaction( sig, &sa, NULL ) != -1 );
}

void show_error( int connfd, const char* info )
{
    LogRecord(logger, LogLevel::LOG_ERR, "%s\n", info);
    send( connfd, info, strlen( info ), 0 );
    close( connfd );
}

static void print_usage( const char* prog )
{
    std::cerr << "usage: " << prog << " [--config <path>]" << std::endl;
    std::cerr << "  or set MYHTTP_CONFIG." << std::endl;
}

static bool resolve_config_path( int argc, char* argv[], std::string& path )
{
    const char* env_path = getenv( "MYHTTP_CONFIG" );
    path = ( env_path != NULL && env_path[0] != '\0' ) ? env_path : "common.cfg";

    for ( int i = 1; i < argc; ++i )
    {
        if ( strcmp( argv[i], "--config" ) == 0 )
        {
            if ( i + 1 >= argc )
            {
                std::cerr << "--config requires a path" << std::endl;
                return false;
            }
            path = argv[++i];
        }
        else if ( strncmp( argv[i], "--config=", 9 ) == 0 )
        {
            path = argv[i] + 9;
        }
        else
        {
            std::cerr << "unknown argument: " << argv[i] << std::endl;
            return false;
        }
    }
    return true;
}


int main( int argc, char* argv[] )
{
    /* initialize configuration. */
    std::string configPath;
    if ( !resolve_config_path( argc, argv, configPath ) )
    {
        print_usage( argv[0] );
        return -1;
    }

    if ( globalCFG.initConfig( configPath ) != 0 )
    {
        std::cerr << "failed to load config: " << configPath << std::endl;
        return -1;
    }
    const Config& cfg = globalCFG.getConfig();

    /* create and initialize logger. */
    if (!logger.initLogger())
    {
        std::cerr << "logger init error." << std::endl;
        return -1;
    }
    /* print logger information. */
    logger.printLogger();

    /* create and initialize asset. */
    if (!globalAsset.initAsset())
    {
        std::cerr << "asset init error." << std::endl;
        return -1;
    }
    globalAsset.PrintAsset();
    GzipCache::instance().setBudget(globalAsset.gzip_cache_size);

    bool dbEnabled = false;
    if (cfg.exists("db.enabled"))
    {
        dbEnabled = (bool)cfg.lookup("db.enabled");
    }
    if (!dbEnabled)
    {
        LogRecord(logger, LogLevel::LOG_WARNING, "database disabled, skip pool init.\n");
    }
    else
    {
    /* initialize mysql client library and connection pool. */
    if (mysql_library_init(0, NULL, NULL) != 0)
    {
        std::cerr << "mysql library init error." << std::endl;
        return -1;
    }
    DbConfig dbConfig;
    try
    {
        dbConfig.host = (const char*)cfg.lookup("db.host");
        dbConfig.port = cfg.lookup("db.port");
        dbConfig.user = (const char*)cfg.lookup("db.user");
        dbConfig.password = (const char*)cfg.lookup("db.password");
        dbConfig.name = (const char*)cfg.lookup("db.name");
        dbConfig.poolSize = cfg.lookup("db.pool_size");
    }
    catch (const SettingNotFoundException& nfex)
    {
        LogRecord(logger, LogLevel::LOG_ERR, "%s is not found in configuration. \n", nfex.getPath());
        mysql_library_end();
        return -1;
    }
    try
    {
        globalDbPool = makeMysqlPool(dbConfig);
    }
    catch (const std::exception& e)
    {
        LogRecord(logger, LogLevel::LOG_ERR, "database pool init failed: %s\n", e.what());
        mysql_library_end();
        return -1;
    }

    /* startup self-check: the user table must exist. */
    {
        MYSQL* conn = globalDbPool->acquire();
        MYSQL_STMT* stmt = mysql_stmt_init(conn);
        bool ok = false;
        const char* checkSql = "SELECT 1 FROM user_basic_info LIMIT 1";
        if (stmt && mysql_stmt_prepare(stmt, checkSql, strlen(checkSql)) == 0 &&
            mysql_stmt_execute(stmt) == 0)
        {
            ok = true;
        }
        std::string err = stmt ? mysql_stmt_error(stmt) : "mysql_stmt_init failed";
        if (stmt) mysql_stmt_close(stmt);
        globalDbPool->release(conn);
        if (!ok)
        {
            LogRecord(logger, LogLevel::LOG_ERR, "database table check failed: %s\n", err.c_str());
            delete globalDbPool;
            globalDbPool = nullptr;
            mysql_library_end();
            return -1;
        }
    }
    LogRecord(logger, LogLevel::LOG_INFO, "database pool ready: %s/%s\n",
              dbConfig.host.c_str(), dbConfig.name.c_str());
    }

    pthread_t tid = pthread_self();
    if (pthread_setname_np(tid, "leader") != 0)
    {
        std::cerr << "set thread name: " << "leader" <<" failed." << std::endl;
    }

    const char* ip = nullptr;
    int port;
    try
    {
        ip = cfg.lookup("conn.ip");
        port = cfg.lookup("conn.port");
    } 
    catch (const SettingNotFoundException& nfex)
    {
        LogRecord(logger, LogLevel::LOG_ERR, "%s is not found in configuration. \n", nfex.getPath());
        return -1;
    }

    addsig( SIGPIPE, SIG_IGN );
    addsig( SIGTERM, stopHandler, false );
    addsig( SIGINT, stopHandler, false );

    threadpool<HttpConn>* pool = NULL;
    try
    {
        pool  = new threadpool<HttpConn>;
    }
    catch( ... )
    {
        return -1;
    }

    HttpConn* users = new HttpConn[ MAX_FD ];

    assert( users );
    int user_count = 0;

    /* Request size and connection lifecycle limits (defaults if absent). */
    std::size_t maxHeaderSize = 16 * 1024;
    std::size_t maxBodySize = 10 * 1024 * 1024;
    long long idleTimeoutMs = 15000;
    long long requestTimeoutMs = 30000;
    long long sweepIntervalMs = 1000;

    int limitValue = 0;
    if (globalCFG.getQuantityValue("http.max_header_size", limitValue) && limitValue > 0)
    {
        maxHeaderSize = static_cast<std::size_t>(limitValue);
    }
    if (globalCFG.getQuantityValue("http.max_body_size", limitValue) && limitValue > 0)
    {
        maxBodySize = static_cast<std::size_t>(limitValue);
    }
    if (globalCFG.getTimeValue("http.idle_timeout", limitValue) && limitValue > 0)
    {
        idleTimeoutMs = static_cast<long long>(limitValue) * 1000;
    }
    if (globalCFG.getTimeValue("http.request_timeout", limitValue) && limitValue > 0)
    {
        requestTimeoutMs = static_cast<long long>(limitValue) * 1000;
    }
    if (globalCFG.getTimeValue("http.sweep_interval", limitValue) && limitValue > 0)
    {
        sweepIntervalMs = static_cast<long long>(limitValue) * 1000;
    }

    int listenfd = socket( PF_INET, SOCK_STREAM, 0 );
    assert( listenfd >= 0 );

    /* Edge-triggered listenfd must be drained with accept() until EAGAIN. */
    int listenFlags = fcntl( listenfd, F_GETFL, 0 );
    if ( listenFlags >= 0 )
    {
        fcntl( listenfd, F_SETFL, listenFlags | O_NONBLOCK );
    }

    /* allow restart while old connections are in TIME_WAIT. */
    int reuse = 1;
    setsockopt( listenfd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof( reuse ) );

    /* bind the socket fd to socket address {IP, port}. */
    int ret = 0;
    struct sockaddr_in address;
    bzero( &address, sizeof( address ) );
    address.sin_family = AF_INET;
    inet_pton( AF_INET, ip, &address.sin_addr );
    address.sin_port = htons( port );

    ret = bind( listenfd, ( struct sockaddr* )&address, sizeof( address ) );
    if (ret < 0)
    {
        LogRecord(logger, LogLevel::LOG_ERR, "bind %s:%d failed: %s (errno=%d)\n",
                  ip, port, strerror(errno), errno);
        std::cerr << "bind " << ip << ":" << port << " failed: " << strerror(errno)
                  << " (errno=" << errno << "). Is another instance already running?" << std::endl;
        close( listenfd );
        return -1;
    }

    ret = listen( listenfd, SOMAXCONN );
    if (ret < 0)
    {
        LogRecord(logger, LogLevel::LOG_ERR, "listen on %s:%d failed: %s (errno=%d)\n",
                  ip, port, strerror(errno), errno);
        std::cerr << "listen on " << ip << ":" << port << " failed: " << strerror(errno)
                  << " (errno=" << errno << ")." << std::endl;
        close( listenfd );
        return -1;
    }

    epoll_event events[ MAX_EVENT_NUMBER ];
    int epollfd = epoll_create( 5 );
    assert( epollfd != -1 );
    addfd( epollfd, listenfd, false );

    HttpConn::epollfd = epollfd;

    long long lastSweepMs = nowMs();

    while( ! g_stop )
    {
        int number = epoll_wait(epollfd, events, MAX_EVENT_NUMBER,
                                static_cast<int>(sweepIntervalMs));
        if (number < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            LogRecord(logger, LogLevel::LOG_EMERG, "epoll failed.\n");
            break;
        }

        /* Sweep on the epoll timeout and also under steady traffic; otherwise
           a busy server would never reclaim a silent connection. */
        const long long now = nowMs();
        if (number == 0 || now - lastSweepMs >= sweepIntervalMs)
        {
            sweepConnections(users, now, idleTimeoutMs, requestTimeoutMs);
            lastSweepMs = now;
        }

        if (number == 0)
        {
            continue;
        }

        for (int i = 0; i < number; i++)
        {
            int sockfd = events[i].data.fd;
            if(sockfd == listenfd)
            {
                /* Drain the accept queue; a single accept() would strand
                   simultaneous connections on an edge-triggered listenfd. */
                while (true)
                {
                    struct sockaddr_in client_address;
                    socklen_t client_addrlength = sizeof(client_address);
                    int connfd = accept(listenfd, (struct sockaddr*)&client_address, &client_addrlength);
                    if (connfd < 0)
                    {
                        if (errno == EAGAIN || errno == EWOULDBLOCK)
                        {
                            break;
                        }
                        if (errno == EINTR)
                        {
                            continue;
                        }
                        LogRecord(logger, LogLevel::LOG_ERR, "New connection error, errno is: %d \n", errno);
                        break;
                    }
                    LogRecord(logger, LogLevel::LOG_INFO, "New connection....  ip: %s , port: %d\n",
                              inet_ntoa(client_address.sin_addr), ntohs(client_address.sin_port));
                    if(HttpConn::userCount >= MAX_FD){
                        show_error(connfd, "Internal server busy");
                        continue;
                    }
                    users[connfd].initConn(connfd, client_address);
                }
            }
            else if(events[i].events & ( EPOLLRDHUP | EPOLLHUP | EPOLLERR ))
            {
                LogRecord(logger, LogLevel::LOG_INFO, "close socket: client close socket active(epoll).\n");
                users[sockfd].closeConn();
            }
            else if(events[i].events & EPOLLIN)
            {
                if (!users[sockfd].bufferRead())
                {
                    users[sockfd].closeConn();
                    continue;
                }

                int rejectStatus = 0;
                const HttpConn::RequestCheck check =
                    users[sockfd].checkRequest(maxHeaderSize, maxBodySize, rejectStatus);

                if (check == HttpConn::RequestCheck::NeedMore)
                {
                    /* Wait for the rest of the request; edge-triggered fd must
                       be re-armed explicitly. */
                    users[sockfd].rearmRead();
                    continue;
                }

                if (check == HttpConn::RequestCheck::Reject)
                {
                    users[sockfd].setRejectStatus(rejectStatus);
                }
                users[sockfd].markDispatched();
                users[sockfd].markResponsePending();
                if (!pool->append(users + sockfd))
                {
                    users[sockfd].closeConn();
                }
            }
            else if(events[i].events & EPOLLOUT)
            {
                if (! users[sockfd].bufferWrite()) 
                {
                    users[sockfd].closeConn();
                }
            }
            else
            {}
        }
    }

    close(listenfd);

    /* Stop accepting, then keep the event loop alive briefly so in-flight
       responses are actually flushed instead of dying with the process.
       Idle keep-alive sockets produce no events; three quiet 100ms polls
       with an empty work queue end the drain early. */
    const std::chrono::steady_clock::time_point drainDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    int idlePolls = 0;
    while (HttpConn::userCount > 0 || pool->pendingCount() > 0 ||
           HttpConn::pendingWrites.load() > 0)
    {
        if (std::chrono::steady_clock::now() >= drainDeadline)
        {
            break;
        }
        if (pool->pendingCount() == 0 && HttpConn::pendingWrites.load() == 0 &&
            idlePolls >= 3)
        {
            break;
        }

        int number = epoll_wait(epollfd, events, MAX_EVENT_NUMBER, 100);
        if (number < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            LogRecord(logger, LogLevel::LOG_ERR, "epoll failed while draining.\n");
            break;
        }
        if (number == 0)
        {
            ++idlePolls;
            continue;
        }
        idlePolls = 0;

        for (int i = 0; i < number; i++)
        {
            const int fd = events[i].data.fd;
            if (fd == listenfd || fd < 0 || fd >= MAX_FD || !users[fd].isOpen())
            {
                continue;
            }
            if (events[i].events & (EPOLLRDHUP | EPOLLHUP | EPOLLERR))
            {
                users[fd].closeConn();
            }
            else if (events[i].events & EPOLLOUT)
            {
                if (!users[fd].bufferWrite())
                {
                    users[fd].closeConn();
                }
            }
            /* EPOLLIN is ignored: no new requests are accepted during drain. */
        }
    }

    /* Joining workers also guarantees no thread still points at users[]. */
    pool->stop();
    for (int fd = 0; fd < MAX_FD; ++fd)
    {
        if (users[fd].isOpen())
        {
            users[fd].closeConn();
        }
    }
    LogRecord(logger, LogLevel::LOG_INFO, "server stopped, remaining connections: %d\n",
              HttpConn::userCount);
    logger.flush();
    close(epollfd);
    delete [] users;
    delete pool;
    delete globalDbPool;
    globalDbPool = nullptr;
    mysql_library_end();
    return 0;
}
