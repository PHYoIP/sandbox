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
#include "common/windows.h"
#include "common/winsock.h"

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



static void printHelp();

static uint16_t atoct(const std::string& str);



int main(int argc, char** argv)
{
    ansi::initEscapeCodes(true);
#ifdef _WIN32
    windows::enableVTProcessing();
#endif

    if (argc != 4)
    {
        printHelp();
        return 1;
    }



    const uint16_t clientType = atoct(argv[1]);
    const uint16_t port = std::atoi(argv[3]);
    struct in_addr addr;
    if ((clientType == 0) || (port == 0) || (1 != inet_pton(AF_INET, argv[2], &addr)))
    {
        printHelp();
        return 1;
    }



    LOG_WRN("0x%04x 0x%08x %i", (int)clientType, ntohl(addr.s_addr), (int)port);



    return 0;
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
