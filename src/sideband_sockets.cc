//---------------------------------------------------------------------
//---------------------------------------------------------------------
#include <sstream>
#include <iostream>
#include <cassert>
#include <cstring>
#include <cerrno>
#include <cstdint>
#include <atomic>
#include <string>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <unistd.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/time.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#endif

#include "sideband_data.h"
#include "sideband_internal.h"
#include "sideband_semaphore.h"

//---------------------------------------------------------------------
//---------------------------------------------------------------------
#ifdef _WIN32
#pragma comment(lib, "Ws2_32.lib")
#endif

#ifndef _WIN32
#define SOCKET int
#define INVALID_SOCKET 0
#define SOCKET_ERROR -1
#endif

//---------------------------------------------------------------------
//---------------------------------------------------------------------
static std::string s_SidebandSocketsAddress;
static int s_SidebandSocketsPort;

//---------------------------------------------------------------------
//---------------------------------------------------------------------
Semaphore SocketSidebandData::_connectQueue;
bool SocketSidebandData::_nextConnectLowLatency;
int64_t SocketSidebandData::_nextConnectBufferSize;
std::string SocketSidebandData::_nextConnectionId;

//---------------------------------------------------------------------
//---------------------------------------------------------------------
SocketSidebandData::SocketSidebandData(const std::string& id, int64_t bufferSize, bool lowLatency) :
    SidebandData(bufferSize),
    _socket(INVALID_SOCKET),
    _id(id),
    _lowLatency(lowLatency)
{
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
SocketSidebandData::SocketSidebandData(uint64_t socket, int64_t bufferSize, bool lowLatency) :
    SidebandData(bufferSize),
    _socket(socket),
    _lowLatency(lowLatency)
{
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
SocketSidebandData::~SocketSidebandData()
{
#ifdef _WIN32
    closesocket(_socket);
#else
    close(_socket);
#endif
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
int GetSocketError()
{
#ifndef _WIN32
    return errno;
#else
    return WSAGetLastError();
#endif
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
void SocketSidebandData::ConnectToSocket(std::string address, std::string port, std::string usageId, bool lowLatency)
{
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    struct addrinfo* resultAddress = nullptr;
    auto result = getaddrinfo(address.c_str(), port.c_str(), &hints, &resultAddress);
    if (result != 0)
    {
        std::cout << "getaddrinfo failed with error: " << result << std::endl;
        return;
    }
    for (addrinfo* current = resultAddress; current != nullptr; current = current->ai_next)
    {
        _socket = socket(current->ai_family, SOCK_STREAM, IPPROTO_TCP);
        if (_socket == INVALID_SOCKET)
        {
            std::cout << "socket failed with error: " << GetSocketError() << std::endl;
            return;
        }
        result = connect(_socket, current->ai_addr, (int)current->ai_addrlen);
        if (result == SOCKET_ERROR)
        {
#ifdef _WIN32
            closesocket(_socket);
#else
            close(_socket);
#endif
            _socket = INVALID_SOCKET;
            continue;
        }
        break;
    }
    freeaddrinfo(resultAddress);
    if (_socket == INVALID_SOCKET)
    {
        std::cout << "Unable to connect to server!" << std::endl;
        return;
    }

    if (lowLatency)
    {
#ifdef _WIN32
        u_long iMode = 1;
        ioctlsocket(_socket, FIONBIO, &iMode);
#endif
        int yes = 1;
        int result = setsockopt(_socket, IPPROTO_TCP, TCP_NODELAY, (char*)&yes, sizeof(int));
    }

    // Tell the server what shared memory location we are for
    WriteToSocket(const_cast<char*>(usageId.c_str()), usageId.length());
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
bool SocketSidebandData::WriteToSocket(const void* buffer, int64_t numBytes)
{
    auto remainingBytes = numBytes;
    const char* start = (const char*)buffer;
    while (remainingBytes > 0)
    {
        int written = send(_socket, start, remainingBytes, 0);
        if (written < 0)
        {
            std::cout << "Error writing to buffer";
            return false;
        }
        start += written;
        remainingBytes -= written;
    }
    assert(remainingBytes == 0);
    return true;
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
bool SocketSidebandData::ReadFromSocket(void* buffer, int64_t numBytes)
{
    auto remainingBytes = numBytes;
    char* start = (char*)buffer;
    while (remainingBytes > 0)
    {
        int n;
        bool recvAgain = true;
        do
        {
#ifdef _WIN32
            n = recv(_socket, start, remainingBytes, 0);
            auto wsaError = WSAGetLastError();
            recvAgain = n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || wsaError == WSAEWOULDBLOCK);
#else
            n = recv(_socket, start, remainingBytes, 0); // MSG_NOWAIT
            recvAgain = n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
#endif
        } while (recvAgain);

        if (n == 0)
        {
            // The peer closed the connection; retrying would spin forever.
            return false;
        }
        if (n < 0)
        {
            std::cout << "Failed To read." << std::endl;
            return false;
        }
        start += n;
        remainingBytes -= n;
    }
    assert(remainingBytes == 0);
    return true;
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
const std::string& SocketSidebandData::UsageId()
{
    return _id;
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
std::vector<std::string> SplitUrlString(const std::string& s)
{
    char delimiter = ':';
    std::vector<std::string> tokens;
    std::string token;
    std::istringstream tokenStream(s);
    while (std::getline(tokenStream, token, delimiter))
    {
        tokens.push_back(token);
    }
    return tokens;
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
bool SocketSidebandData::ReadConnectionId()
{
    std::vector<char> buffer(ConnectIdLength());
    if (!ReadFromSocket(buffer.data(), ConnectIdLength()))
    {
        return false;
    }
    _id = std::string(buffer.data(), ConnectIdLength());
    return true;
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
void SocketSidebandData::QueueSidebandConnection(::SidebandStrategy strategy, const std::string& id, int64_t bufferSize)
{
    _connectQueue.wait();
#ifdef _WIN32
    _nextConnectLowLatency = false;
#else
    _nextConnectLowLatency = strategy == ::SidebandStrategy::SOCKETS_LOW_LATENCY;
#endif
    _nextConnectBufferSize = bufferSize;
    _nextConnectionId = id;
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
SocketSidebandData* SocketSidebandData::InitFromConnection(int socket)
{
    if (_nextConnectLowLatency)
    {
#ifdef _WIN32
        u_long iMode = 1;
        ioctlsocket(socket, FIONBIO, &iMode);
#endif
        int yes = 1;
        int result = setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, (char*)&yes, sizeof(int));
    }
    auto sidebandData = new SocketSidebandData(socket, _nextConnectBufferSize, _nextConnectLowLatency);
    if (!sidebandData->ReadConnectionId())
    {
        // Keep the queued connection pending for the real client.
        std::cout << "Sideband connection closed before sending its id." << std::endl;
        delete sidebandData;
        return nullptr;
    }
    RegisterSidebandData(sidebandData);
    _connectQueue.notify();
    return sidebandData;
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
SocketSidebandData* SocketSidebandData::ClientInit(const std::string& sidebandServiceUrl, const std::string& usageId, int64_t bufferSize, bool lowLatency)
{
    auto tokens = SplitUrlString(sidebandServiceUrl);
    auto sidebandData = new SocketSidebandData(usageId, bufferSize, lowLatency);
    sidebandData->ConnectToSocket(tokens[0], tokens[1], usageId, lowLatency);
    return sidebandData;
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
bool SocketSidebandData::Write(const uint8_t* bytes, int64_t byteCount)
{
    return WriteToSocket(bytes, byteCount);
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
bool SocketSidebandData::Read(uint8_t* bytes, int64_t bufferSize, int64_t* numBytesRead)
{
    if (ReadFromSocket(bytes, bufferSize))
    {
        *numBytesRead = bufferSize;
        return true;
    }
    return false;
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
bool SocketSidebandData::WriteLengthPrefixed(const uint8_t* bytes, int64_t byteCount)
{
    if (byteCount < 0 || byteCount > BufferSize())
    {
        std::cout << "Invalid sideband payload length: " << byteCount << std::endl;
        return false;
    }
    auto result = WriteToSocket(&byteCount, sizeof(int64_t));
    if (result)
    {
        result = WriteToSocket(bytes, byteCount);
    }
    return result;
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
bool SocketSidebandData::ReadFromLengthPrefixed(uint8_t* bytes, int64_t bufferSize, int64_t* numBytesRead)
{
    *numBytesRead = 0;
    if (bufferSize < 0 || bufferSize > BufferSize())
    {
        std::cout << "Invalid sideband payload length: " << bufferSize << std::endl;
        return false;
    }
    return Read(bytes, bufferSize, numBytesRead);
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
int64_t SocketSidebandData::ReadLengthPrefix()
{
    int64_t bufferSize = 0;
    if (!ReadFromSocket(&bufferSize, sizeof(int64_t)))
    {
        return -1;
    }
    return bufferSize;
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
std::string GetSocketsAddress()
{
    if (s_SidebandSocketsAddress.length() > 0)
    {
        return s_SidebandSocketsAddress;
    }
#ifdef ENABLE_RDMA_SIDEBAND
    auto rdmaAddress = GetRdmaAddress();
    if (rdmaAddress.length() > 0)
    {
        return rdmaAddress;
    }
#endif
    return "localhost";
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
std::string GetSocketsPort()
{
    if (s_SidebandSocketsPort > 0)
    {
        return std::to_string(s_SidebandSocketsPort);
    }
    return "50055";
}

//---------------------------------------------------------------------
// The listener is IPv4 only. An empty address listens on loopback; "[::]",
// "::" and "0.0.0.0" listen on all interfaces; "[::1]" and "::1" map to
// 127.0.0.1. Other IPv6 addresses are rejected rather than widened.
//---------------------------------------------------------------------
static bool ResolveSidebandListenAddress(const std::string& address, in_addr* listenAddress)
{
    std::string host = address;
    if (host.size() >= 2 && host.front() == '[' && host.back() == ']')
    {
        host = host.substr(1, host.size() - 2);
    }
    if (host.empty() || host == "::1" || host == "localhost")
    {
        listenAddress->s_addr = htonl(INADDR_LOOPBACK);
        return true;
    }
    if (host == "::" || host == "0.0.0.0")
    {
        listenAddress->s_addr = htonl(INADDR_ANY);
        return true;
    }
    if (inet_pton(AF_INET, host.c_str(), listenAddress) == 1)
    {
        return true;
    }
    if (host.find(':') != std::string::npos)
    {
        return false;
    }
    addrinfo hints {};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* resolved = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &resolved) != 0 || resolved == nullptr)
    {
        return false;
    }
    *listenAddress = reinterpret_cast<sockaddr_in*>(resolved->ai_addr)->sin_addr;
    freeaddrinfo(resolved);
    return true;
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
int32_t _SIDEBAND_FUNC RunSidebandSocketsAccept(const char* address, int port, std::atomic<bool>& stop_flag)
{
    int sockfd, newsockfd;
    socklen_t clilen;
    struct sockaddr_in serv_addr;

#ifdef _WIN32
    WSADATA wsaData {};
    WSAStartup(MAKEWORD(2,2), &wsaData);
#endif

    s_SidebandSocketsAddress = address;
    s_SidebandSocketsPort = port;

    in_addr listenAddress {};
    if (!ResolveSidebandListenAddress(s_SidebandSocketsAddress, &listenAddress))
    {
       std::cout << "Unable to resolve sideband address \"" << address << "\". Sideband streaming will be disabled." << std::endl;
       return -1;
    }

    // create a socket
    sockfd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sockfd < 0)
    {
       std::cout << "Unable to open socket. Sideband streaming will be disabled." << std::endl;
       return -1;
    }

    memset((char *) &serv_addr, 0, sizeof(serv_addr));

    serv_addr.sin_family = AF_INET;
    serv_addr.sin_addr = listenAddress;
    serv_addr.sin_port = htons(port);

    if (bind(sockfd, (struct sockaddr *) &serv_addr, sizeof(serv_addr)) < 0)
    {
       std::cout << "Unable to bind on " << address << ":" << port << ". Sideband streaming will be disabled."<< std::endl;
       return -1;
    }

    listen(sockfd, 5);

    std::cout << "Listening for sideband sockets at: " << address << ":" << port << std::endl;

    while (!stop_flag.load())
    {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(sockfd, &read_fds);

        struct timeval timeout;
        timeout.tv_sec = 0;
        timeout.tv_usec = 1000000; // 1000ms timeout

        int activity = select(sockfd + 1, &read_fds, nullptr, nullptr, &timeout);

        if (activity < 0)
        {
            std::cout << "ERROR on select" << std::endl;
            return -1;
        }

        if (activity == 0)
        {
            // Timed out, continue the loop.
            continue;
        }

        if (FD_ISSET(sockfd, &read_fds))
        {
            sockaddr_in cli_addr{};
            clilen = sizeof(cli_addr);
            newsockfd = accept(sockfd, (struct sockaddr *) &cli_addr, &clilen);
            if (newsockfd < 0)
            {
                std::cout << "ERROR on accept" << std::endl;
                return -1;
            }

            std::cout << "Connection!" << std::endl;
            SocketSidebandData::InitFromConnection(newsockfd);
        }
    }

    std::cout << "Closing socket..." << std::endl;

#ifdef _WIN32
    closesocket(sockfd);
#else
    close(sockfd);
#endif

    return 0;
}
