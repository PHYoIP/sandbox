/*
author          Oliver Blaser
date            14.03.2026
copyright       GPL-3.0 - Copyright (c) 2026 Oliver Blaser
*/

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>

#include "common/ansi-esc.h"
#include "common/socket.h"
#include "common/windows.h"
#include "common/winsock.h"
#include "util/macros.h"
#include "util/time.h"

#include <phyoip/protocol/cmp.h>
#include <phyoip/protocol/phyoip.h>

#ifdef _WIN32

#include <io.h>
#include <sys/types.h>
#include <WinSock2.h>
#include <WS2tcpip.h>

#include <Windows.h>

#else // *nix

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#endif // Windows / *nix


#define LOG_MODULE_LEVEL LOG_LEVEL_DBG
#define LOG_MODULE_NAME  MAIN
#include "common/log.h"



using std::cout;
using std::endl;



enum ERRORCODE
{
    EC_OK = 0,
    EC_ERROR = 1,

    EC__begin_ = 79,

    // EC_ = EC__begin_,

    EC__end_,
    EC__max_ = 113,
};
static_assert(EC__end_ <= EC__max_, "too many error codes defined");



constexpr uint8_t phyoipHdrIdentifier[] = PHYOIP_HDR_IDENTIFIER_INITIALIZER_LIST;



static int terminateSignal;
static uint8_t rxBuffer[1024];
static uint8_t txBuffer[1024];
static size_t txCount;



static void printHelp();

static uint16_t atoct(const std::string& str);

static void task();
static void handleReceivedData(const uint8_t* data, size_t count);
static void handleCmp(const uint8_t* data, size_t count);
static void handleUart(const uint8_t* data, size_t count);



int main(int argc, char** argv)
{
    int err;

    ansi::initEscapeCodes(true);
#ifdef _WIN32
    windows::enableVTProcessing();
#endif



    //
    // arg parsing
    //

    if (argc != 4)
    {
        printHelp();
        return EC_ERROR;
    }

    const uint16_t clientType = atoct(argv[1]);
    const uint16_t port = std::atoi(argv[3]);
    struct sockaddr_in hostaddr;
    memset(&hostaddr, 0, sizeof(hostaddr));
    hostaddr.sin_family = AF_INET;
    hostaddr.sin_port = htons(port);

    if (((clientType & PHYOIP_CTMASK) == 0) ||                              // invalid client type
        (port == 0) ||                                                      // invalid port
        (1 != inet_pton(hostaddr.sin_family, argv[2], &hostaddr.sin_addr))) // invalid IP
    {
        printHelp();
        return EC_ERROR;
    }



    //
    // open socket and connect
    //

    const sockfd_t sockfd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sockfd < 0)
    {
        LOG_ERR_SOCKET("socket() failed");
        return EC_ERROR;
    }

    { // make non blocking
#ifdef _WIN32
        unsigned long ul = 1;
        err = ioctlsocket(sockfd, FIONBIO, &ul);
        if (err) { LOG_ERR_WSA("ioctlsocket(FIONBIO) failed", WSAGetLastError()); }
#else
        int flags = fcntl(sockfd, F_GETFL);
        err = fcntl(sockfd, F_SETFL, flags | O_NONBLOCK);
        if (err) { LOG_ERR_ERRNO("fcntl(O_NONBLOCK) failed", errno); }
#endif
    } // make non blocking
    if (err)
    {
        if (0 != sockclose(sockfd)) { LOG_ERR_SOCKET("close(sockfd) failed"); }
        return EC_ERROR;
    }

    do {
        err = connect(sockfd, (struct sockaddr*)(&hostaddr), sizeof(hostaddr));
        if (err) { UTIL_sleep_ms(100); }
#ifdef _WIN32
#error "TODO" // https://learn.microsoft.com/en-us/windows/win32/api/winsock2/nf-winsock2-connect
#endif
    }
    while (err && ((errno == EINPROGRESS) || (errno == EALREADY)));
    if (err)
    {
        LOG_ERR_SOCKET("connect() failed");
        if (0 != sockclose(sockfd)) { LOG_ERR_SOCKET("close(sockfd) failed"); }
        return EC_ERROR;
    }



    //
    // process
    //

    terminateSignal = 0;
    txCount = 0;

    while (!terminateSignal)
    {
        task();

        static ssize_t res = 0;
        static size_t txIdx = 0;

        // receive
        res = recv(sockfd, (char*)rxBuffer, sizeof(rxBuffer), 0);
        if (res == 0)
        {
#if 0 
            if (terminateSignal) // race condition between handling `PHYOIP_CMP_DELIST` and the server closing the connection
            {
                continue;
            }
            else
#endif
            {
                LOG_ERR("the server closed the connection unexpectedly");
                if (0 != sockclose(sockfd)) { LOG_ERR_SOCKET("close(sockfd) failed"); }
                return EC_ERROR;
            }
        }
        else if (res < 0)
        {
            if (
#ifdef _WIN32
                (WSAGetLastError() != WSAEWOULDBLOCK)
#else
                (errno != EAGAIN) && (errno != EWOULDBLOCK)
#endif
            )
            {
                LOG_ERR_SOCKET("recv() failed");
                if (0 != sockclose(sockfd)) { LOG_ERR_SOCKET("close(sockfd) failed"); }
                return EC_ERROR;
            }
        }
        else { handleReceivedData(rxBuffer, (size_t)res); }

        // transmit
        if (txCount)
        {
            res = send(sockfd, (char*)txBuffer + txIdx, txCount, 0); // on MSW `txCount` gets implicitly cast to `int`
            if (res < 0)
            {
                if (
#ifdef _WIN32
                    (WSAGetLastError() != WSAEWOULDBLOCK)
#else
                    (errno != EAGAIN) && (errno != EWOULDBLOCK)
#endif
                )
                {
                    LOG_ERR_SOCKET("send() failed");
                    if (0 != sockclose(sockfd)) { LOG_ERR_SOCKET("close(sockfd) failed"); }
                    return EC_ERROR;
                }
            }
            else
            {
                size_t n = (size_t)res;
                if (n > txCount)
                {
                    LOG_ERR("written %zu of %zu bytes", n, txCount);
                    n = txCount; // clamp for correct math below
                }

                txIdx += n;
                txCount -= n;
            }
        }
        else { txIdx = 0; }

        // thread sleep
        if (!txCount) { UTIL_sleep_us(100); }
    }



    //
    // exit
    //

    if (0 != sockclose(sockfd)) { LOG_ERR_SOCKET("close(sockfd) failed"); }

    return EC_OK;
}



void printHelp()
{
    cout << "Usage:" << endl;
    cout << "  " << "random-client" << " TYPE IPv4 PORT" << endl;
    cout << endl;
    cout << "Types (see phyoip/protocol/cmp.h Client Type):" << endl;
    cout << "  RW" << endl;
    cout << "  GW" << endl;
    cout << "  SNIFF" << endl;
    cout << "  ROE" << endl;
    cout << "  ROI" << endl;
    cout << "  WOE" << endl;
    cout << "  WOI" << endl;
}

uint16_t atoct(const std::string& str)
{
    uint16_t ct = 0;

    if (str == "RW") { ct = PHYOIP_CT_RW; }
    else if (str == "GW") { ct = PHYOIP_CT_GW; }
    else if (str == "SNIFF") { ct = PHYOIP_CT_SNIFF; }
    else if (str == "ROE") { ct = PHYOIP_CT_ROE; }
    else if (str == "ROI") { ct = PHYOIP_CT_ROI; }
    else if (str == "WOE") { ct = PHYOIP_CT_WOE; }
    else if (str == "WOI") { ct = PHYOIP_CT_WOI; }
    else { ct = 0; }

    return ct;
}

void task()
{
    enum
    {
        S_init = 0,
        S_awaitAccept,
        S_idle,
    };

    static int state = 0;

    switch (state)
    {
    case S_init:

        // memccpy(txBuffer, phyoipHdrIdentifier, PHYOIP_HDR_IDENTIFIER_SIZE, 1);
        // txCount = PHYOIP_HDR_IDENTIFIER_SIZE;

        {
            const char tmp[] = "Hello World";
            strcpy((char*)txBuffer, tmp);
            txCount = strlen(tmp);
        }

        state = S_awaitAccept;
        break;

    case S_awaitAccept:
        break;

    case S_idle:
        break;

    default:
        LOG_ERR("%s invalid state: %i", UTIL__FUNCSIG__, state);
        state = 0;
        break;
    }
}

void handleReceivedData(const uint8_t* data, size_t count)
{
    LOG_DBG_HD(data, count, "TODO process received data:");

    handleCmp(data, count);
    handleUart(data, count);
}

void handleCmp(const uint8_t* data, size_t count)
{
    (void)data;
    (void)count;
}

void handleUart(const uint8_t* data, size_t count)
{
    (void)data;
    (void)count;
}



#define COMMON_LOG_DEFINE_FUNCTIONS
#include "common/log.h"
