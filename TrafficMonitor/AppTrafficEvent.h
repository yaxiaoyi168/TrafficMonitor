#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace AppTraffic
{
    enum class DecodeResult { Ignored, Invalid, Traffic, Loopback };
    enum class Protocol { Tcp4, Tcp6, Udp4, Udp6 };

    struct NetworkEvent
    {
        std::uint32_t pid{};
        std::uint32_t bytes{};
        bool upload{};
        Protocol protocol{};
    };

    inline bool IsLoopback4(const std::uint8_t* address)
    {
        return address[0] == 127;
    }

    inline bool IsLoopback6(const std::uint8_t* address)
    {
        const std::uint8_t localhost[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
        const std::uint8_t mapped[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 255 };
        return std::memcmp(address, localhost, 16) == 0 ||
            (std::memcmp(address, mapped, 12) == 0 && IsLoopback4(address + 12));
    }

    // Version 0 of Microsoft-Windows-Kernel-Network. The common payload prefix
    // is PID, size, destination, source, destination port, source port.
    inline DecodeResult DecodeNetworkEvent(std::uint16_t id, std::uint8_t version,
        const void* payload, std::size_t length, NetworkEvent& result)
    {
        bool ipv6 = false;
        switch (id)
        {
        case 10: result.protocol = Protocol::Tcp4; result.upload = true; break;
        case 11: result.protocol = Protocol::Tcp4; result.upload = false; break;
        case 26: result.protocol = Protocol::Tcp6; result.upload = true; ipv6 = true; break;
        case 27: result.protocol = Protocol::Tcp6; result.upload = false; ipv6 = true; break;
        case 42: result.protocol = Protocol::Udp4; result.upload = true; break;
        case 43: result.protocol = Protocol::Udp4; result.upload = false; break;
        case 58: result.protocol = Protocol::Udp6; result.upload = true; ipv6 = true; break;
        case 59: result.protocol = Protocol::Udp6; result.upload = false; ipv6 = true; break;
        default: return DecodeResult::Ignored;
        }
        if (version != 0 || payload == nullptr || length < (ipv6 ? 44u : 20u))
            return DecodeResult::Invalid;
        const auto* data = static_cast<const std::uint8_t*>(payload);
        std::memcpy(&result.pid, data, 4);
        std::memcpy(&result.bytes, data + 4, 4);
        if (result.bytes > 256u * 1024u * 1024u)
            return DecodeResult::Invalid;
        if (result.bytes == 0)
            return DecodeResult::Ignored;
        const bool loopback = ipv6 ? (IsLoopback6(data + 8) || IsLoopback6(data + 24)) :
            (IsLoopback4(data + 8) || IsLoopback4(data + 12));
        return loopback ? DecodeResult::Loopback : DecodeResult::Traffic;
    }
}
