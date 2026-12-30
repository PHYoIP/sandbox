/*
author          Oliver Blaser
date            09.11.2026
copyright       GPL-3.0 - Copyright (c) 2026 Oliver Blaser
*/

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <string>
#include <vector>

#include "common/ansi-esc.h"
#include "common/packet.h"
#include "common/socket.h"
#include "common/string.h"
#include "common/windows.h"
#include "common/winsock.h"
#include "util/macros.h"
#include "util/time.h"

#include <phyoip/protocol/cmp.h>
#include <phyoip/protocol/phyoip.h>
#include <phyoip/protocol/uart.h>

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
#include <time.h>
#include <unistd.h>

#endif // Windows / *nix


#define LOG_MODULE_LEVEL LOG_LEVEL_DBG
#define LOG_MODULE_NAME  MAIN
#include "common/log.h"



using std::cout;
using std::endl;



enum class Direction
{
    ingress,
    egress,
};

enum CONNSTATE
{
    CONN_REGISTER = 0,
    CONN_OK,
    CONN_DELIST,
    CONN_ERROR,
};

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

constexpr uint8_t phyoiphdrIdentifier[] = PHYOIP_HDR_IDENTIFIER_INITIALIZER_LIST;



static uint16_t clientType;
static int connState;
static int terminateSignal;
static uint8_t rxBuffer[1024];
static uint8_t txBuffer[1024];
static size_t txCount, rxIdx;
static bool peerInfoRequested;



static void printHelp();

static uint16_t atoct(const std::string& str);

static void task();
static int taskReceive(const sockfd_t sockfd);
static int taskSend(const sockfd_t sockfd);
static void handleReceivedChunk(const uint8_t* data, size_t count);
static void handleReceivedPacket(const uint8_t* data, size_t count);
static void handleCmp(const uint8_t* data, size_t count);
static void handleCmpPeerInfo(const uint8_t* data, size_t count);
static void handleCmpAck(const uint8_t* data, size_t count);
static void handleUart(const uint8_t* data, size_t count);
static int sendPhyoip(uint8_t proto, const uint8_t* data, size_t count);
static int sendCmp(uint8_t type, const uint8_t* data, size_t count);
static int sendCmpRegister(uint16_t clientType);
static int sendCmpPeerInfo();
static int sendUart(const uint8_t* data, size_t count, const Direction& dir);
static int sendUartRandAscii(const Direction& dir);
static int sendConcatRandUart(uint16_t clientType);
static void printUartPacket(bool received, const uint8_t* data);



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

    if (argc < 4)
    {
        printHelp();
        return EC_ERROR;
    }

    clientType = atoct(argv[1]);
    uint16_t port = std::atoi(argv[3]);
    if (!port) { port = PHYOIP_DEFAULT_PORT; }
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

    if ((std::string(argv[argc - 1]) == "WSL") && (errno == 106)) { err = 0; } // see https://github.com/microsoft/WSL/issues/2949

    if (err)
    {
        LOG_ERR_SOCKET("connect() failed");
        if (0 != sockclose(sockfd)) { LOG_ERR_SOCKET("close(sockfd) failed"); }
        return EC_ERROR;
    }



    //
    // process
    //

    connState = CONN_REGISTER;
    terminateSignal = 0;
    rxIdx = 0;
    txCount = 0;
    peerInfoRequested = false;

    while (!terminateSignal)
    {
        task();

        if (0 != taskReceive(sockfd)) { return EC_ERROR; }
        if (0 != taskSend(sockfd)) { return EC_ERROR; }

        if (!txCount) { UTIL_sleep_us(100); }

#if 0 // testing send PHYOIP_CMP_DELIST on exit
        if (connState == CONN_OK) { break; }
#endif
    }



    //
    // exit
    //

    // send PHYOIP_CMP_DELIST if needed
    if (connState == CONN_OK)
    {
        int delistState = 0;
        while (delistState < 2)
        {
            switch (delistState)
            {
            case 0:
                if (0 == sendCmp(PHYOIP_CMP_DELIST, NULL, 0)) { ++delistState; }
                break;

            case 1:
                if (txCount == 0) { ++delistState; }
                break;

            default:
                LOG_ERR("invalid delistState: %i", delistState);
                UTIL_sleep_ms(1000);
                break;
            }

            if (0 != taskSend(sockfd)) { return EC_ERROR; }
        }
    }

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
        S_send,
    };

    static int state = 0;
    static time_t sendDelay = 1;
    static time_t tAction = 0;
    static time_t tRegistered = 0;

    int err;
    const time_t tNow = time(NULL);

    switch (state)
    {
    case S_init:
        srand(tNow);

        err = sendCmpRegister(clientType);
        if (!err)
        {
            tAction = tNow;
            state = S_awaitAccept;
        }
        break;

    case S_awaitAccept:
        if (connState == CONN_OK)
        {
            err = sendConcatRandUart(clientType);
            if (!err)
            {
                tAction = tNow;
                tRegistered = tNow;
                state = S_idle;
            }
        }
        else if (connState == CONN_ERROR) { terminateSignal = 1; }
        else if ((tNow - tAction) >= 10)
        {
            LOG_WRN("server timeout (PHYOIP_CMP_ACK)");
            terminateSignal = 1;
        }
        break;

    case S_idle:

        if ((tNow - tAction) >= sendDelay)
        {
            tAction = tNow;
            sendDelay = 1 + (rand() % 4);
            state = S_send;
        }

        if (tRegistered && ((tNow - tRegistered) >= 10) && !txCount)
        {
            err = sendCmp(PHYOIP_CMP_REQPEERINFO, NULL, 0);
            if (!err) { tRegistered = 0; }
        }

        if (connState == CONN_DELIST)
        {
            LOG_INF("server sent PHYOIP_CMP_DELIST");
            terminateSignal = 1;
        }

        if (peerInfoRequested)
        {
            err = sendCmpPeerInfo();
            if (!err) { peerInfoRequested = false; }
        }

        break;

    case S_send:

        if (clientType & PHYOIP_CTPERM_WE) { err = sendUartRandAscii(Direction::egress); }
        else if (clientType & PHYOIP_CTPERM_WI) { err = sendUartRandAscii(Direction::ingress); }
        else { err = 0; }

        if (!err) { state = S_idle; }

        break;

    default:
        LOG_ERR("%s invalid state: %i", UTIL__FUNCSIG__, state);
        state = 0;
        break;
    }
}

int taskReceive(const sockfd_t sockfd)
{
    uint8_t buffer[512];

    const ssize_t res = recv(sockfd, (char*)buffer,
#if 0 // testing chunk parser
                             (size_t)(5 + (rand() % 10)),
#else
                             sizeof(buffer),
#endif
                             0);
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
            return -(__LINE__);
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
            return -(__LINE__);
        }
    }
    else { handleReceivedChunk(buffer, (size_t)res); }

    return 0;
}

int taskSend(const sockfd_t sockfd)
{
    static size_t txIdx = 0;

    if (txCount)
    {
        const ssize_t res = send(sockfd, (char*)txBuffer + txIdx, txCount, 0); // on MSW `txCount` gets implicitly cast to `int`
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
                return -(__LINE__);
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

    if (!txCount) { txIdx = 0; }

    return 0;
}

void handleReceivedChunk(const uint8_t* data, size_t count)
{
    // LOG_DBG_HD(data, count, "received chunk:");

    const uint8_t* p = data;

    while (p < (data + count))
    {
        if (rxIdx >= SIZEOF_ARRAY(rxBuffer))
        {
            LOG_ERR("receive buffer overflow");
            return;
        }

        rxBuffer[rxIdx++] = *(p++);



        if (rxIdx == sizeof(struct phyoiphdr))
        {
            const struct phyoiphdr* const hdr = (const struct phyoiphdr*)(rxBuffer);
            if (!packet::isCompatible(hdr))
            {
                LOG_ERR("received incompatible packet (v%i.%i)", (int)(hdr->vermaj), (int)(hdr->vermin));
                LOG_DBG_HD(rxBuffer, rxIdx, "rx buffer:");
                exit(1);
            }
        }

        if ((rxIdx >= sizeof(struct phyoiphdr)) && (rxIdx == packet::size(rxBuffer, rxIdx)))
        {
            handleReceivedPacket(rxBuffer, rxIdx);
            rxIdx = 0;
        }
    }
}

void handleReceivedPacket(const uint8_t* data, size_t count)
{
    if (count < sizeof(struct phyoiphdr))
    {
        LOG_WRN_HD(data, count, "dropping non PHYoIP packet");
        return;
    }

    const struct phyoiphdr* const hdr = (const struct phyoiphdr*)(data);

    for (size_t i = 0; i < PHYOIP_HDR_IDENTIFIER_SIZE; ++i)
    {
        if ((uint8_t)(hdr->identifier[i]) != phyoiphdrIdentifier[i])
        {
            LOG_WRN_HD(data, count, "dropping non PHYoIP packet");
            return;
        }
    }

    if (hdr->vermaj == 0) // development phase
    {
        // maj and min changes can't be differentiated
        if (hdr->vermin != PHYOIP_PROTOCOL_VERSION_MIN)
        {
            LOG_ERR("incompatible protocol version %i.%i, expected %i.%i", (int)(hdr->vermaj), (int)(hdr->vermin), (int)(PHYOIP_PROTOCOL_VERSION_MAJ),
                    (int)(PHYOIP_PROTOCOL_VERSION_MIN));
            terminateSignal = 1;
            return;
        }
    }
    else // as soon as the development phase is over, only this is needed
    {
        if (hdr->vermaj != PHYOIP_PROTOCOL_VERSION_MAJ)
        {
            LOG_ERR("incompatible protocol version %i.%i, expected %i.%i", (int)(hdr->vermaj), (int)(hdr->vermin), (int)(PHYOIP_PROTOCOL_VERSION_MAJ),
                    (int)(PHYOIP_PROTOCOL_VERSION_MIN));
            terminateSignal = 1;
            return;
        }
    }

    const size_t hsize = hdr->hsize;
    const uint8_t proto = hdr->proto;

    if (proto == PHYOIP_PROTO_CMP) { handleCmp(data + hsize, count - hsize); }
    else if (proto == PHYOIP_PROTO_UART) { handleUart(data + hsize, count - hsize); }
    else
    {
        LOG_ERR("can't handle protocol 0x%02i", (int)proto);
        terminateSignal = 1;
    }
}

void handleCmp(const uint8_t* data, size_t count)
{
    if (count < sizeof(struct phyoip_cmphdr))
    {
        LOG_ERR_HD(data, count, "invalid PHYoIP CMP packet");
        terminateSignal = 1;
        return;
    }

    const struct phyoip_cmphdr* const hdr = (const struct phyoip_cmphdr*)(data);
    const size_t hsize = hdr->hsize;
    const size_t dsize = ntohs(hdr->dsize);
    const uint8_t type = hdr->type;

    if (count < (hsize + dsize))
    {
        LOG_ERR("less data than expected in CMP packet, size (%zu) < hsize (%zu) + dsize (%zu)", count, hsize, dsize);
        LOG_ERR_HD(data, count, "data:");
        return;
    }

    if (type == PHYOIP_CMP_REQPEERINFO) { peerInfoRequested = true; }
    else if (type == PHYOIP_CMP_PEERINFO) { handleCmpPeerInfo(data + hsize, count - hsize); }
    else if (type == PHYOIP_CMP_REGISTER) { LOG_WRN("client can't handle PHYOIP_CMP_REGISTER"); }
    else if (type == PHYOIP_CMP_ACK) { handleCmpAck(data + hsize, count - hsize); }
    else if (type == PHYOIP_CMP_DELIST) { connState = CONN_DELIST; }
    else if (type == PHYOIP_CMP_XENV) { (void)0; /* NOP */ }
    else { LOG_WRN("dropping unknown CMP type 0x%02x", (int)type); }
}

void handleCmpPeerInfo(const uint8_t* data, size_t count)
{
    if (count < sizeof(struct phyoip_cmppi))
    {
        LOG_ERR_HD(data, count, "invalid PHYoIP CMP peer info packet");
        terminateSignal = 1;
        return;
    }

    const struct phyoip_cmppi* const info = (const struct phyoip_cmppi*)(data);
    const uint8_t proto = info->proto;
    const uint16_t supplier = ntohs(info->supplier);
    const size_t nameoffs = ntohs(info->nameoffs);
    const uint8_t vMaj = info->version.v.maj;
    const uint8_t vMin = info->version.v.min;
    const size_t veroffs = ntohs(info->veroffs);
    const size_t descoffs = ntohs(info->descoffs);

    LOG_INF("peer info, proto: 0x%02x, supplier: 0x%04x", (int)proto, (int)supplier);
    LOG_INF("name:     %s", (data + nameoffs));
    LOG_INF("version:  %i.%i \"%s\"", (int)vMaj, (int)vMin, (veroffs ? (char*)(data + veroffs) : ""));
    if (descoffs) { LOG_INF("descr:    %s", (data + descoffs)); }
}

void handleCmpAck(const uint8_t* data, size_t count)
{
    if (count < sizeof(struct phyoip_cmpack))
    {
        LOG_ERR_HD(data, count, "invalid PHYoIP CMP acknowledge packet");
        terminateSignal = 1;
        return;
    }

    const struct phyoip_cmpack* const ack = (const struct phyoip_cmpack*)(data);
    const uint8_t status = ack->status;

    if (status == PHYOIP_ACK_OK) { connState = CONN_OK; }
    else
    {
        LOG_ERR("server NAK (0x%02x)", (int)status);
        connState = CONN_ERROR;
    }
}

void handleUart(const uint8_t* data, size_t count)
{
    if (count < sizeof(struct phyoip_uarthdr))
    {
        LOG_ERR_HD(data, count, "invalid PHYoIP UART packet");
        terminateSignal = 1;
        return;
    }

    const struct phyoip_uarthdr* const uart = (const struct phyoip_uarthdr*)(data);
    const size_t hsize = uart->hsize;
    const size_t dsize = ntohs(uart->dsize);
    const bool isIngress = (uart->ingress != 0);

    if (!(clientType & PHYOIP_CTPERM_RE) && !isIngress)
    {
        LOG_ERR("server error: client 0x%04x can't receive egress packet", (int)clientType);
        connState = CONN_ERROR; // to omit sending delist, so server logs an error
        terminateSignal = 1;
    }

    if (!(clientType & PHYOIP_CTPERM_RI) && isIngress)
    {
        LOG_ERR("server error: client 0x%04x can't receive ingress packet", (int)clientType);
        connState = CONN_ERROR; // to omit sending delist, so server logs an error
        terminateSignal = 1;
    }

    if (count < (hsize + dsize))
    {
        LOG_ERR("less data than expected in UART packet, size (%zu) < hsize (%zu) + dsize (%zu)", count, hsize, dsize);
        LOG_ERR_HD(data, count, "data:");
        return;
    }

    printUartPacket(true, data);
}

int sendPhyoip(uint8_t proto, const uint8_t* data, size_t count)
{
    if (txCount)
    {
        LOG_ERR("last send not completed");
        return -(__LINE__);
    }

    constexpr uint8_t dataoffs = sizeof(struct phyoiphdr);

    struct phyoiphdr* const hdr = (struct phyoiphdr*)(txBuffer);
    for (size_t i = 0; i < PHYOIP_HDR_IDENTIFIER_SIZE; ++i) { hdr->identifier[i] = (char)phyoiphdrIdentifier[i]; }
    hdr->vermaj = PHYOIP_PROTOCOL_VERSION_MAJ;
    hdr->vermin = PHYOIP_PROTOCOL_VERSION_MIN;
    hdr->hsize = dataoffs;
    hdr->proto = proto;



    if (count > (SIZEOF_ARRAY(txBuffer) - dataoffs))
    {
        LOG_ERR("%s can't send %zu bytes of data", UTIL__FUNCSIG__, count);
        return -(__LINE__);
    }

    if (!data) { count = 0; }
    for (size_t i = 0; i < count; ++i) { txBuffer[dataoffs + i] = *(data + i); }

    txCount = dataoffs + count;

    if (proto != PHYOIP_PROTO_UART) { LOG_DBG_HD(txBuffer, txCount, "sendPhyoip():"); }

    if (proto == PHYOIP_PROTO_UART) { printUartPacket(false, data); }

    return 0;
}

int sendCmp(uint8_t type, const uint8_t* data, size_t count)
{
    if (count > UINT16_MAX)
    {
        LOG_ERR("%s can't send %zu bytes of data", UTIL__FUNCSIG__, count);
        return -(__LINE__);
    }

    constexpr uint8_t dataoffs = sizeof(struct phyoip_cmphdr);
    std::vector<uint8_t> buffer(dataoffs + count, 0);

    struct phyoip_cmphdr* const hdr = (struct phyoip_cmphdr*)buffer.data();
    hdr->hsize = dataoffs;
    hdr->dsize = htons((uint16_t)count);
    hdr->type = type;

    if (!data) { count = 0; }
    for (size_t i = 0; i < count; ++i) { buffer[dataoffs + i] = *(data + i); }

    return sendPhyoip(PHYOIP_PROTO_CMP, buffer.data(), buffer.size());
}

int sendCmpRegister(uint16_t clientType)
{
    constexpr char dbgString[] = "CMP register";
    constexpr size_t dbgOffs = sizeof(struct phyoip_cmpreg) + 10;

    uint8_t buffer[dbgOffs + sizeof(dbgString)];
    memset(buffer, 0, sizeof(buffer));

    struct phyoip_cmpreg* const reg = (struct phyoip_cmpreg*)buffer;
    reg->proto = PHYOIP_PROTO_UART;
    reg->clitype = htons(clientType);

    static_assert(sizeof(struct phyoip_cmpreg) <= dbgOffs);
    strcpy((char*)buffer + dbgOffs, dbgString);

    return sendCmp(PHYOIP_CMP_REGISTER, buffer, SIZEOF_ARRAY(buffer));
}

int sendCmpPeerInfo()
{
    uint16_t supplier = (uint16_t)(rand() % 4);
    if (supplier != PHYOIP_SUPPLIER_PHYOIP) { supplier += PHYOIP_SUPPLIER_UNREGMIN; }

    constexpr char name[] = "PHYoIP Test - Random Client";
    constexpr char description[] = "PHYoIP client sending random data messages for testing";

    constexpr uint16_t nameoffs = sizeof(struct phyoip_cmppi);
    constexpr uint16_t descoffs = sizeof(struct phyoip_cmppi) + sizeof(name);

    uint8_t buffer[sizeof(struct phyoip_cmppi) + sizeof(name) + sizeof(description)];
    memset(buffer, 0, sizeof(buffer));

    struct phyoip_cmppi* const info = (struct phyoip_cmppi*)buffer;
    info->proto = PHYOIP_PROTO_UART;
    info->supplier = htons(supplier);
    info->nameoffs = htons(nameoffs);
    info->version.v.maj = 1;
    info->version.v.min = 0;
    info->veroffs = 0;
    info->descoffs = htons(descoffs);

    strcpy((char*)buffer + nameoffs, name);
    strcpy((char*)buffer + descoffs, description);

    return sendCmp(PHYOIP_CMP_PEERINFO, buffer, SIZEOF_ARRAY(buffer));
}

#ifdef _WIN32
// needs at least C++17
void clock_gettime_CLOCK_REALTIME(struct timespec* tspec)
{
    // number of 100ns intervals since 1601-01-01T00:00:00Z
    FILETIME filetime;
    GetSystemTimeAsFileTime(filetime);

    int64_t t = filetime.dwHighDateTime;
    t <<= 32;
    t |= filetime.dwLowDateTime;

    t -= 116444736000000000ll; // shift to UNIX epoch

    tspec->tv_sec = (time_t)(t / 10000000ll);
    tspec->tv_nsec = (int32_t)((t % 10000000ll) * 100ll);
}
#endif

int sendUart(const uint8_t* data, size_t count, const Direction& dir)
{
    if (count > UINT16_MAX)
    {
        LOG_ERR("%s can't send %zu bytes of data", UTIL__FUNCSIG__, count);
        return -(__LINE__);
    }

    if (!data)
    {
        LOG_ERR("%s data is NULL", UTIL__FUNCSIG__);
        return -(__LINE__);
    }

    constexpr uint8_t dataoffs = sizeof(struct phyoip_uarthdr);
    std::vector<uint8_t> buffer(dataoffs + count, 0);

    struct timespec tspec;
#ifdef _WIN32
    clock_gettime_CLOCK_REALTIME(&tspec);
#else
    clock_gettime(CLOCK_REALTIME, &tspec);
#endif

    struct phyoip_uarthdr* const hdr = (struct phyoip_uarthdr*)buffer.data();
    hdr->hsize = dataoffs;
    hdr->dsize = htons((uint16_t)count);
    hdr->timestamp = htonll((int64_t)tspec.tv_sec);
    hdr->nsec = htonl(tspec.tv_nsec);
    hdr->ingress = (dir == Direction::ingress ? 1 : 0);

    for (size_t i = 0; i < count; ++i) { buffer[dataoffs + i] = *(data + i); }

    return sendPhyoip(PHYOIP_PROTO_UART, buffer.data(), buffer.size());
}

static void appendRandString(std::vector<uint8_t>& buffer, size_t minLength, size_t maxLength)
{
    constexpr uint8_t alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                   "abcdefghijklmnopqrstuvwxyz"
                                   "0123456789"
                                   ";;;;;;;;;;"
                                   ",.:-_=+-*/";

    size_t n;
    if ((int)(maxLength - minLength) > 0) { n = minLength + (rand() % (int)(maxLength - minLength)); }
    else { n = minLength; }

#if 0
    static size_t dbg = 0;
    n = dbg++;
    if (dbg > 25) { dbg = 5; }
#endif

    for (size_t i = 0; i < n; ++i)
    {
        const int idx = (rand() % (sizeof(alphabet) - 1)); // don't include the null terminator of the alphabet
        buffer.push_back(alphabet[idx]);
    }
}

int sendUartRandAscii(const Direction& dir)
{
    static uint64_t msgid = 0;
    if (msgid == 0) { msgid = 10 * (100 + (rand() % 900)); }
    const std::string base = '$' + std::to_string(msgid++) + ';';
    if (msgid >= 10000) { msgid = 1000; }

    std::vector<uint8_t> buffer(base.begin(), base.end());
    appendRandString(buffer, 5, 25);
    buffer.push_back('\n');

    return sendUart(buffer.data(), buffer.size(), dir);
}

int sendConcatRandUart(uint16_t clientType)
{
    if (txCount)
    {
        LOG_ERR("last send not completed");
        return -(__LINE__);
    }

    packet::Direction dir;

    if (clientType & PHYOIP_CTPERM_WE) { dir = packet::Direction::egress; }
    else if (clientType & PHYOIP_CTPERM_WI) { dir = packet::Direction::ingress; }
    else
    {
        LOG_WRN("can't complete %s, invalid client type: 0x%04x", UTIL__FUNCNAME__, clientType);
        return 0;
    }

    ssize_t offs = 0;

    const size_t n = 3;
    for (size_t i = 0; i < n; ++i)
    {
        const std::string base = "$concatenated;" + std::to_string(i + 1) + '/' + std::to_string(n) + ';';
        std::vector<uint8_t> buffer(base.begin(), base.end());
        appendRandString(buffer, 3, 10);
        buffer.push_back('\n');

        const ssize_t res = packet::serialise::uart(txBuffer + offs, (SIZEOF_ARRAY(txBuffer) - offs), packet::Uart(buffer, dir));
        if (res < 0)
        {
            LOG_ERR("%s packet %zu does not fit into txBuffer[%zu]", UTIL__FUNCNAME__, i, SIZEOF_ARRAY(txBuffer));
            exit(1);
        }

        offs += res;
    }

    txCount = (size_t)offs;
    // LOG_DBG_HD(txBuffer, txCount, "txBuffer:");
    return 0;
}

void printUartPacket(bool received, const uint8_t* data)
{
    const struct phyoip_uarthdr* const uart = (const struct phyoip_uarthdr*)(data);
    const size_t hsize = uart->hsize;
    const size_t dsize = ntohs(uart->dsize);
    const time_t tUnix = ntohll(uart->timestamp);
    const int32_t tUsec = ((int32_t)ntohl(uart->nsec) / 1000);
    const bool isIngress = (uart->ingress != 0);

    const char* tcol; // timestamp colour
    const char* dcol; // data colour
    const char* resetCol;
    if (ansi::escEnabled())
    {
        if (isIngress)
        {
            if (received)
            {
                tcol = "\033[39;48;5;120m";
                dcol = "\033[38;5;120;49m";
            }
            else
            {
                // tcol = "\033[30;48;5;28m";
                dcol = "\033[38;5;28;49m";
                tcol = dcol;
            }
        }
        else
        {
            if (received)
            {
                tcol = "\033[39;48;5;210m";
                dcol = "\033[38;5;210;49m";
            }
            else
            {
                // tcol = "\033[90;48;5;88m";
                dcol = "\033[38;5;88;49m";
                tcol = dcol;
            }
        }

        resetCol = "\033[39m";
    }
    else
    {
        tcol = "";
        dcol = "";
        resetCol = "";
    }

    char tStr[30] = "HH:MM:SS.mmm.uuu";
    const struct tm* tmp_tm = localtime(&tUnix);
    if (tmp_tm)
    {
        volatile const struct tm tm = *tmp_tm;
        const int ms = tUsec / 1000;
        const int us = tUsec - (ms * 1000);

        sprintf(tStr, "%02i:%02i:%02i.%03i.%03i", tm.tm_hour, tm.tm_min, tm.tm_sec, ms, us);
    }

    const std::string dataStr((const char*)data + hsize, (const char*)data + hsize + dsize);
    std::string printStr;
    printStr.reserve(dataStr.size() + 30);
    for (const char& c : dataStr)
    {
        if (comm::isPrint(c)) { printStr.push_back(c); }
        else { printStr += '[' + comm::toUpper_ascii(comm::toHexStr((uint8_t)c)) + "h]"; }
    }

    printf("%s %s %c %s %s%s\n", tcol, tStr, (isIngress ? 'i' : 'e'), dcol, printStr.c_str(), resetCol);
}



static_assert((PHYOIP_PROTOCOL_VERSION_MAJ == 0) && (PHYOIP_PROTOCOL_VERSION_MIN == 1));



#define COMMON_LOG_DEFINE_FUNCTIONS
#include "common/log.h"
