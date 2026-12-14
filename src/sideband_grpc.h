//---------------------------------------------------------------------
//---------------------------------------------------------------------
#pragma once
// TODO: Evaluate the warning for data loss between int64_t to int and size_t to int
#pragma warning(disable : 4244)
#pragma warning(disable : 4267)

#include <cstdint>
#include <limits>
#include <data_moniker.pb.h>
#include "sideband_data.h"
#include "sideband_internal.h"

//---------------------------------------------------------------------
//---------------------------------------------------------------------
inline int64_t InitMonikerSidebandData(const ni::data_monikers::BeginMonikerSidebandStreamResponse& initResponse)
{
    int64_t token;
    InitClientSidebandData(initResponse.connection_url().c_str(), (::SidebandStrategy)initResponse.strategy(), initResponse.sideband_identifier().c_str(), initResponse.buffer_size(), &token);
    return token;
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
inline int64_t InitClientSidebandData(const ni::data_monikers::BeginMonikerSidebandStreamResponse& response)
{
    int64_t token;
    InitClientSidebandData(response.connection_url().c_str(), (::SidebandStrategy)response.strategy(), response.sideband_identifier().c_str(), response.buffer_size(), &token);
    return token;
}

//---------------------------------------------------------------------
//---------------------------------------------------------------------
inline bool IsValidSidebandMessageLength(int64_t dataToken, int64_t length)
{
    return length >= 0 &&
        length <= SidebandData_BufferSize(dataToken) &&
        length <= (std::numeric_limits<int>::max)();
}

//---------------------------------------------------------------------
// Returns false for invalid frames, failed or short reads, and parse failures.
// The caller should close the stream after a failure; framing is not recoverable.
//---------------------------------------------------------------------
inline bool ReadSidebandMessage(int64_t dataToken, google::protobuf::MessageLite* message)
{
    bool success = false;
    if (SidebandData_SupportsDirectReadWrite(dataToken) == 1)
    {
        int64_t bufferSize = 0;
        const uint8_t* buffer = nullptr;
        if (SidebandData_BeginDirectReadLengthPrefixed(dataToken, &bufferSize, &buffer) != 0)
        {
            return false;
        }
        if (IsValidSidebandMessageLength(dataToken, bufferSize))
        {
            success = message->ParseFromArray(buffer, static_cast<int>(bufferSize));
        }
        success = SidebandData_FinishDirectRead(dataToken) == 0 && success;
    }
    else
    {
        int64_t bufferSize = 0;
        if (SidebandData_ReadLengthPrefix(dataToken, &bufferSize) != 0 ||
            !IsValidSidebandMessageLength(dataToken, bufferSize))
        {
            return false;
        }
        int64_t bytesRead = 0;
        uint8_t* buffer = nullptr;
        if (SidebandData_SerializeBuffer(dataToken, &buffer) != 0 ||
            SidebandData_ReadFromLengthPrefixed(dataToken, buffer, bufferSize, &bytesRead) != 0 ||
            bytesRead != bufferSize)
        {
            return false;
        }
        success = message->ParseFromArray(buffer, static_cast<int>(bufferSize));
    }
    return success;
}

//---------------------------------------------------------------------
// Returns the serialized byte count, or 0 if the message exceeds BufferSize()
// or serialization or the transport fails. An empty message also returns 0.
//---------------------------------------------------------------------
inline int64_t WriteSidebandMessage(int64_t dataToken, const google::protobuf::MessageLite& message)
{
    auto byteSize = message.ByteSizeLong();
    const auto capacity = SidebandData_BufferSize(dataToken);
    if (capacity < 0 ||
        byteSize > static_cast<uint64_t>(capacity) ||
        byteSize > static_cast<size_t>((std::numeric_limits<int>::max)()))
    {
        return 0;
    }
    if (SidebandData_SupportsDirectReadWrite(dataToken) == 1)
    {
        uint8_t* buffer = nullptr;
        if (SidebandData_BeginDirectWrite(dataToken, &buffer) != 0 ||
            !message.SerializeToArray(buffer, static_cast<int>(byteSize)) ||
            SidebandData_FinishDirectWrite(dataToken, static_cast<int64_t>(byteSize)) != 0)
        {
            return 0;
        }
    }
    else
    {
        uint8_t* buffer = nullptr;
        if (SidebandData_SerializeBuffer(dataToken, &buffer) != 0 ||
            !message.SerializeToArray(buffer, static_cast<int>(byteSize)) ||
            SidebandData_WriteLengthPrefixed(dataToken, buffer, static_cast<int64_t>(byteSize)) != 0)
        {
            return 0;
        }
    }
    return static_cast<int64_t>(byteSize);
}
