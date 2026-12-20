#include "lan_identity.hpp"

#include "oe/core/text.hpp"
#include "oe/net/protocol.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif
#include <mdns.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <thread>

namespace oe::net {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr std::string_view kService = "_openemery._tcp.local.";
using Packet = std::array<std::uint32_t, 512>;

struct Socket {
    int fd = -1;
#ifdef _WIN32
    WSADATA data{};
    bool initialized = WSAStartup(MAKEWORD(2, 2), &data) == 0;
#endif
    explicit Socket(std::uint16_t port) {
#ifdef _WIN32
        if (!initialized) {
            return;
        }
#endif
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = htons(port);
        fd = mdns_socket_open_ipv4(&local);
    }
    ~Socket() {
        if (fd >= 0) {
            mdns_socket_close(fd);
        }
#ifdef _WIN32
        if (initialized) {
            WSACleanup();
        }
#endif
    }
};

mdns_string_t field(std::string_view s) {
    return {s.data(), s.size()};
}

struct Beacon final : lan::Advertisement {
    Socket socket{MDNS_PORT};
    std::string instance, protocol = std::to_string(kProtocolVersion), map;
    std::uint16_t port;
    std::jthread worker;

    Beacon(std::uint16_t p, std::string name)
        : instance("oe-" + std::to_string(p) + "." + std::string(kService)), map(std::move(name)), port(p) {}

    static int answer(int fd, const sockaddr* from, std::size_t length, mdns_entry_type_t entry,
                      std::uint16_t query, std::uint16_t type, std::uint16_t, std::uint32_t, const void* data,
                      std::size_t size, std::size_t offset, std::size_t, std::size_t, std::size_t,
                      void* context) {
        if (entry != MDNS_ENTRYTYPE_QUESTION || type != MDNS_RECORDTYPE_PTR) {
            return 0;
        }
        char name[256];
        auto key = mdns_string_extract(data, size, &offset, name, sizeof(name));
        if (std::string_view(name, key.length) != kService) {
            return 0;
        }
        auto& self = *static_cast<Beacon*>(context);
        mdns_record_t ptr{};
        ptr.name = field(kService);
        ptr.type = MDNS_RECORDTYPE_PTR;
        ptr.data.ptr.name = field(self.instance);
        mdns_record_t extra[3]{};
        for (auto& item : extra) {
            item.name = field(self.instance);
        }
        extra[0].type = MDNS_RECORDTYPE_SRV;
        extra[0].data.srv = {0, 0, self.port, field("openemery.local.")};
        extra[1].type = extra[2].type = MDNS_RECORDTYPE_TXT;
        extra[1].data.txt = {field("map"), field(self.map)};
        extra[2].data.txt = {field("protocol"), field(self.protocol)};
        Packet reply{};
        mdns_query_answer_unicast(fd, from, length, reply.data(), sizeof(reply), query, MDNS_RECORDTYPE_PTR,
                                  kService.data(), kService.size(), ptr, nullptr, 0, extra, 3);
        return 1;
    }

    void serve(std::stop_token stop) {
        Packet packet{};
        while (!stop.stop_requested()) {
            mdns_socket_listen(socket.fd, packet.data(), sizeof(packet), answer, this);
            std::this_thread::sleep_for(10ms);
        }
    }
};

struct Response {
    std::string instance;
    LanListing listing;
};

int collect(int, const sockaddr* from, std::size_t, mdns_entry_type_t, std::uint16_t, std::uint16_t type,
            std::uint16_t, std::uint32_t ttl, const void* data, std::size_t size, std::size_t offset,
            std::size_t, std::size_t record, std::size_t length, void* context) {
    auto& response = *static_cast<Response*>(context);
    char name[256];
    const auto key = mdns_string_extract(data, size, &offset, name, sizeof(name));
    const std::string_view owner(name, key.length);
    if (!ttl || from->sa_family != AF_INET || !owner.ends_with(kService) || owner == kService ||
        (!response.instance.empty() && owner != response.instance)) {
        return 0;
    }
    response.instance = owner;
    if (type == MDNS_RECORDTYPE_SRV) {
        const auto service = mdns_record_parse_srv(data, size, record, length, name, sizeof(name));
        const auto* ip = reinterpret_cast<const sockaddr_in*>(from);
        char address[INET_ADDRSTRLEN];
        if (service.port && inet_ntop(AF_INET, &ip->sin_addr, address, sizeof(address))) {
            response.listing.endpoint = std::string(address) + ":" + std::to_string(service.port);
        }
    } else if (type == MDNS_RECORDTYPE_TXT) {
        mdns_record_txt_t pairs[8]{};
        const auto count = mdns_record_parse_txt(data, size, record, length, pairs, 8);
        for (std::size_t i = 0; i < count; ++i) {
            if (!pairs[i].value.length) {
                continue;
            }
            const std::string_view label(pairs[i].key.str, pairs[i].key.length);
            const std::string_view value(pairs[i].value.str, pairs[i].value.length);
            if (label == "map" && text::is_valid_utf8(value) &&
                std::none_of(value.begin(), value.end(),
                             [](unsigned char ch) { return ch < 32 || ch == 127; })) {
                response.listing.map = value;
            } else if (label == "protocol") {
                std::from_chars(value.data(), value.data() + value.size(), response.listing.protocol);
            }
        }
    }
    return 0;
}
} // namespace

Result<std::unique_ptr<lan::Advertisement>> lan::advertise(std::uint16_t port, std::string map) {
    if (map.size() > 240) {
        return make_error("map name too long for LAN discovery");
    }
    auto beacon = std::make_unique<Beacon>(port, std::move(map));
    if (beacon->socket.fd < 0) {
        return make_error("cannot listen for mDNS on UDP 5353");
    }
    beacon->worker = std::jthread([b = beacon.get()](std::stop_token stop) { b->serve(stop); });
    return std::unique_ptr<Advertisement>(std::move(beacon));
}

Result<std::vector<LanListing>> discover_lan(std::chrono::milliseconds duration) {
    Socket socket(0);
    if (socket.fd < 0) {
        return make_error("cannot open mDNS socket");
    }
    std::vector<LanListing> listings;
    Packet packet{};
    auto next = Clock::now();
    const auto deadline = next + duration;
    while (Clock::now() < deadline && listings.size() < 128) {
        if (Clock::now() >= next) {
            if (mdns_query_send(socket.fd, MDNS_RECORDTYPE_PTR, kService.data(), kService.size(),
                                packet.data(), sizeof(packet), 0) < 0) {
                return make_error("cannot send mDNS query");
            }
            next += 500ms;
        }
        Response reply;
        if (!mdns_query_recv(socket.fd, packet.data(), sizeof(packet), collect, &reply, 0)) {
            std::this_thread::sleep_for(10ms);
        }
        auto& item = reply.listing;
        if (!item.endpoint.empty() && !item.map.empty() && item.protocol &&
            std::none_of(listings.begin(), listings.end(),
                         [&](const auto& other) { return other.endpoint == item.endpoint; })) {
            listings.push_back(std::move(item));
        }
    }
    return listings;
}
} // namespace oe::net
