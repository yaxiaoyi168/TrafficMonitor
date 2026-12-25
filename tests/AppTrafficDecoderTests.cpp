#include "AppTrafficEvent.h"
#include <array>
#include <algorithm>
#include <cstdlib>
#include <iostream>

static void Check(bool condition, const char* message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

int main()
{
    std::array<std::uint8_t, 80> payload{};
    const std::uint32_t pid = 123, bytes = 123456;
    std::memcpy(payload.data(), &pid, 4);
    std::memcpy(payload.data() + 4, &bytes, 4);
    // Non-loopback IPv4 and IPv6 addresses; no real network access is used.
    payload[8] = 32;
    payload[12] = 10;
    payload[24] = 32;
    AppTraffic::NetworkEvent event;
    const int ids[] = { 10, 11, 26, 27, 42, 43, 58, 59 };
    for (int index = 0; index < 8; ++index)
    {
        const auto id = static_cast<std::uint16_t>(ids[index]);
        Check(AppTraffic::DecodeNetworkEvent(id, 0, payload.data(), payload.size(), event) ==
            AppTraffic::DecodeResult::Traffic, "all eight byte events must be accepted");
        Check(event.pid == pid && event.bytes == bytes, "unaltered byte count and payload PID");
        Check(event.upload == (index % 2 == 0), "upload/download direction");
        Check(static_cast<int>(event.protocol) == index / 2, "protocol family");
        Check(AppTraffic::DecodeNetworkEvent(id, 1, payload.data(), payload.size(), event) ==
            AppTraffic::DecodeResult::Invalid, "unknown payload versions must not be guessed");
        Check(AppTraffic::DecodeNetworkEvent(id, 0, payload.data(), 7, event) ==
            AppTraffic::DecodeResult::Invalid, "short payload must not be read");
    }
    for (const auto id : { 12, 13, 14, 15, 16, 17, 28, 29, 44, 60 })
        Check(AppTraffic::DecodeNetworkEvent(static_cast<std::uint16_t>(id), 0,
            payload.data(), payload.size(), event) == AppTraffic::DecodeResult::Ignored,
            "connect/disconnect/retransmit/metadata must not inflate totals");
    Check(AppTraffic::DecodeNetworkEvent(10, 0, nullptr, 80, event) ==
        AppTraffic::DecodeResult::Invalid, "null payload");
    payload[8] = 127;
    Check(AppTraffic::DecodeNetworkEvent(11, 0, payload.data(), 20, event) ==
        AppTraffic::DecodeResult::Loopback, "127/8 is not Internet download traffic");
    payload[8] = 32;
    payload[12] = 127;
    Check(AppTraffic::DecodeNetworkEvent(42, 0, payload.data(), 20, event) ==
        AppTraffic::DecodeResult::Loopback, "source loopback must also be excluded");
    std::fill(payload.begin() + 8, payload.end(), 0);
    payload[23] = 1;
    Check(AppTraffic::DecodeNetworkEvent(27, 0, payload.data(), 44, event) ==
        AppTraffic::DecodeResult::Loopback, "IPv6 localhost");
    std::fill(payload.begin() + 8, payload.end(), 0);
    payload[18] = 255;
    payload[19] = 255;
    payload[20] = 127;
    Check(AppTraffic::DecodeNetworkEvent(59, 0, payload.data(), 44, event) ==
        AppTraffic::DecodeResult::Loopback, "IPv4-mapped IPv6 localhost");
    std::cout << "PASS: all protocols, directions, metadata rejection, versions and loopback filtering\n";
}
