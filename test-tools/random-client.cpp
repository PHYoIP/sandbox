/*
author          Oliver Blaser
date            12.03.2026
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
#include "util/time.h"

#include <phyoip/protocol/cmp.h>

#ifdef _WIN32

#include <io.h>
#include <sys/types.h>
#include <WinSock2.h>
#include <WS2tcpip.h>

#include <Windows.h>

#else // *nix

#include <arpa/inet.h>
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



static void printHelp();

static uint16_t atoct(const std::string& str);



int main(int argc, char** argv)
{
    int err;

    ansi::initEscapeCodes(true);
#ifdef _WIN32
    windows::enableVTProcessing();
#endif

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
    if ((clientType == 0) || (port == 0) || (1 != inet_pton(hostaddr.sin_family, argv[2], &hostaddr.sin_addr)))
    {
        printHelp();
        return EC_ERROR;
    }



    const sockfd_t sockfd = socket(AF_INET, (SOCK_STREAM | SOCK_NONBLOCK), IPPROTO_TCP);
    if (sockfd < 0)
    {
        LOG_ERR_SOCKET("socket() failed");
        return EC_ERROR;
    }

    // TODO win check non-blocking
    do {
        err = connect(sockfd, (struct sockaddr*)(&hostaddr), sizeof(hostaddr));
        if (err) { UTIL_sleep_ms(100); }
    }
    while (err && ((errno == EINPROGRESS) || (errno == EALREADY)));
    if (err)
    {
        LOG_ERR_SOCKET("connect() failed");
        if (0 != sockclose(sockfd)) { LOG_ERR_SOCKET("close(sockfd) failed"); }
        return EC_ERROR;
    }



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



#define COMMON_LOG_DEFINE_FUNCTIONS
#include "common/log.h"
