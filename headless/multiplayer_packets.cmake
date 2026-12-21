# SPDX-License-Identifier: GPL-3.0-or-later
# Keep Eden's wire format; validate lengths before trusting remote allocation requests.
# Also usable from the focused host check without configuring the emulator.
include("${CMAKE_CURRENT_LIST_DIR}/cmake/derive.cmake")

file(READ "${MULTIPLAYER_SOURCE}/src/network/packet.ixx" packet_header)
eden_patch(packet_header "#include <array>" "#include <array>\n#include <string>")
eden_patch(packet_header [=[    out_data.resize(size);

    // Then extract the data
    for (std::size_t i = 0; i < out_data.size(); ++i) {
        T character;
        Read(character);
        out_data[i] = character;
    }]=] [=[    out_data.clear();
    // Every supported element consumes at least one byte. Do not allocate from an
    // unchecked count, including for vectors of variable-length strings.
    if (!CheckSize(size)) {
        return *this;
    }
    for (u32 i = 0; i < size; ++i) {
        T value{};
        if (!Read(value)) {
            out_data.clear();
            return *this;
        }
        out_data.push_back(std::move(value));
    }]=])
eden_patch(packet_header "        T character;" "        T character{};")
eden_patch(packet_header "#include <vector>" "#include <vector>\n#include <utility>")

file(READ "${MULTIPLAYER_SOURCE}/src/network/packet.cpp" packet_source)
eden_patch(packet_source "if (out_data && CheckSize(size_in_bytes)) {"
    "if (out_data && CheckSize(size_in_bytes) && size_in_bytes != 0) {")
eden_patch(packet_source "    read_pos += length;\n}"
    "    if (CheckSize(length)) {\n        read_pos += length;\n    }\n}")
eden_patch(packet_source "read_pos + size <= data.size()"
    "read_pos <= data.size() && size <= data.size() - read_pos")

file(MAKE_DIRECTORY "${MULTIPLAYER_OUTPUT}/network")
write_derived("${MULTIPLAYER_OUTPUT}/network/packet.ixx" "${packet_header}")
write_derived("${MULTIPLAYER_OUTPUT}/packet.cpp" "${packet_source}")

file(READ "${MULTIPLAYER_SOURCE}/src/network/room_member.ixx" member_header)
eden_patch(member_header "    State GetState() const;"
    "    State GetState() const;\n    int GetPingMilliseconds() const;")
eden_patch(member_header "#include <functional>" "#include <functional>\n#include <stop_token>")
eden_patch(member_header "const std::string& password = \"\", const std::string& token = \"\");"
    "const std::string& password = \"\", const std::string& token = \"\",\n              std::stop_token stop = {});")
write_derived("${MULTIPLAYER_OUTPUT}/network/room_member.ixx" "${member_header}")
file(READ "${MULTIPLAYER_SOURCE}/src/network/room_member.cpp" member_source)
eden_patch(member_source "    ENetHost* client = nullptr;"
    "    std::atomic<int> ping_ms{-1};\n    ENetHost* client = nullptr;")
eden_patch(member_source "        if (state != new_state) {"
    "        if (new_state != State::Joined && new_state != State::Moderator) ping_ms = -1;\n        if (state != new_state) {")
eden_patch(member_source "    loop_thread.emplace([&](std::stop_token stoken) {"
    "    loop_thread.emplace([&](std::stop_token stoken) {\n        auto next_diagnostic = std::chrono::steady_clock::time_point{};")
eden_patch(member_source "            enet_host_flush(client);"
    [=[            // Read ENet's measurement only on the thread that owns the peer.
            if (server && (state == State::Joined || state == State::Moderator)) {
                ping_ms = static_cast<int>(std::min(server->roundTripTime, enet_uint32{9999}));
                if (Eden::Multiplayer::detailed_logging.load()) {
                    const auto now = std::chrono::steady_clock::now();
                    if (now >= next_diagnostic) {
                        char detail[192];
                        std::snprintf(detail, sizeof(detail),
                            "Transport: rtt_ms=%u sent_packets=%u received_packets=%u enet_waiting_bytes=%zu",
                            server->roundTripTime, client->totalSentPackets,
                            client->totalReceivedPackets, server->totalWaitingData);
                        Eden::Multiplayer::Debug(detail);
                        next_diagnostic = now + std::chrono::seconds{5};
                    }
                }
            }
            enet_host_flush(client);]=])
eden_patch(member_source "        Disconnect();"
    "        ping_ms = -1;\n        Disconnect();")
string(APPEND member_source [=[
namespace Network {
int RoomMember::GetPingMilliseconds() const {
    const auto state = GetState();
    return state == State::Joined || state == State::Moderator ?
        room_member_impl->ping_ms.load() : -1;
}
}
]=])
eden_patch(member_source "#include <atomic>"
    "#include <atomic>\n#include <algorithm>\n#include <chrono>\n#include <cerrno>\n#include <cstdio>\n#include \"multiplayer_logging.h\"\n#include \"multiplayer_validation.h\"\n#include \"multiplayer_send.h\"\n#include \"multiplayer_nonblocking.h\"")
eden_patch(member_source [=[                case ENET_EVENT_TYPE_RECEIVE:
                    switch (event.packet->data[0]) {]=] [=[                case ENET_EVENT_TYPE_RECEIVE:
                    if (!Eden::Multiplayer::ValidRoomPacket(
                            {event.packet->data, event.packet->dataLength})) {
                        Eden::Multiplayer::Debug("Rejected malformed room packet");
                        enet_packet_destroy(event.packet);
                        SetState(State::Idle);
                        SetError(Error::UnknownError);
                        break;
                    }
                    switch (event.packet->data[0]) {]=])
eden_patch(member_source [=[        ASSERT_MSG(room_member_impl->client != nullptr, "Could not create client");]=]
    [=[        if (!room_member_impl->client) {
            char detail[96];
            std::snprintf(detail, sizeof(detail), "ENet client creation failed: errno=%d", errno);
            Eden::Multiplayer::Debug(detail);
            room_member_impl->SetState(State::Idle);
            room_member_impl->SetError(Error::CouldNotConnect);
            return;
        }
        room_member_impl->client->maximumPacketSize = Eden::Multiplayer::MaxRoomPacketBytes;
        room_member_impl->client->maximumWaitingData = Eden::Multiplayer::MaxRoomPacketBytes;
        // ENet ignores a failed fcntl(O_NONBLOCK); a blocking socket stalls the member loop.
        if (!Eden::Multiplayer::MakeSocketNonBlocking(room_member_impl->client->socket)) {
            char detail[96];
            std::snprintf(detail, sizeof(detail),
                "Room socket could not be made non-blocking: errno=%d", errno);
            Eden::Multiplayer::Debug(detail);
            enet_host_destroy(room_member_impl->client);
            room_member_impl->client = nullptr;
            room_member_impl->SetState(State::Idle);
            room_member_impl->SetError(Error::CouldNotConnect);
            return;
        }
        Eden::Multiplayer::Debug("Room socket is non-blocking");]=])
eden_patch(member_source "const std::string& password, const std::string& token) {"
    "const std::string& password, const std::string& token, std::stop_token stop) {")
eden_patch(member_source "    enet_address_set_host(&address, server_addr);"
    [=[    if (stop.stop_requested()) {
        room_member_impl->SetState(State::Idle);
        return;
    }
    // The controller already resolves IPv4; avoid a second platform DNS lookup.
    if (enet_address_set_host_ip(&address, server_addr) != 0 &&
        enet_address_set_host(&address, server_addr) != 0) {
        Eden::Multiplayer::Debug("ENet address conversion failed");
        room_member_impl->SetState(State::Idle);
        room_member_impl->SetError(Error::CouldNotConnect);
        return;
    }]=])
eden_patch(member_source
    "    int net = enet_host_service(room_member_impl->client, &event, ConnectionTimeoutMs);"
    [=[    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds{ConnectionTimeoutMs};
    int net = 0;
    while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline) {
        net = enet_host_service(room_member_impl->client, &event, 20);
        if (net != 0) break;
    }
    if (net <= 0 && !stop.stop_requested()) {
        const int error = net < 0 ? errno : 0;
        char detail[192];
        std::snprintf(detail, sizeof(detail),
            "ENet handshake: result=%d errno=%d sent_packets=%u received_packets=%u",
            net, error, room_member_impl->client->totalSentPackets,
            room_member_impl->client->totalReceivedPackets);
        Eden::Multiplayer::Debug(detail);
    }
    if (stop.stop_requested()) {
        if (net > 0 && event.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(event.packet);
        enet_peer_reset(room_member_impl->server);
        room_member_impl->server = nullptr;
        room_member_impl->SetState(State::Idle);
        return;
    }]=])
eden_patch(member_source [=[        enet_peer_disconnect(room_member_impl->server, 0);
        room_member_impl->SetState(State::Idle);]=] [=[        if (net > 0 && event.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(event.packet);
        enet_peer_reset(room_member_impl->server);
        room_member_impl->server = nullptr;
        room_member_impl->SetState(State::Idle);]=])
eden_patch(member_source [=[    while (enet_host_service(client, &event, ConnectionTimeoutMs) > 0) {]=]
    [=[    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{500};
    while (std::chrono::steady_clock::now() < deadline) {
        if (enet_host_service(client, &event, 20) <= 0) continue;]=])
eden_patch(member_source [=[                        ASSERT_MSG(member_information.size() > 0,
                                "We have not yet received member information.");]=]
    [=[                        if (state != State::Joining || member_information.empty()) {
                            SetState(State::Idle);
                            SetError(Error::UnknownError);
                            break;
                        }]=])
eden_patch(member_source [=[                    if (state == State::Joined || state == State::Moderator) {]=]
    [=[                    if (IsConnected()) {]=])
eden_patch(member_source [=[    room_member_impl->client = nullptr;
}]=] [=[    room_member_impl->client = nullptr;
    room_member_impl->server = nullptr;
    std::lock_guard lock(room_member_impl->send_list_mutex);
    room_member_impl->send_list.clear();
    room_member_impl->send_list_budget.Reset();
    room_member_impl->send_failed = false;
}]=])
eden_patch(member_source "    std::vector<Packet> send_list;"
    "    Eden::Multiplayer::RoomSendBudget send_list_budget, enet_send_budget;\n    std::atomic<bool> send_failed{false};\n    std::vector<Packet> send_list;")
eden_patch(member_source "    send_list.push_back(std::move(packet));"
    [=[    if (!IsConnected() || send_failed) return;
    if (!send_list_budget.Add(packet.GetDataSize())) {
        Eden::Multiplayer::Debug("Outgoing room queue limit exceeded");
        send_failed = true;
        return;
    }
    send_list.push_back(std::move(packet));]=])
eden_patch(member_source "            std::vector<Packet> packets;"
    [=[            if (send_failed.exchange(false)) {
                SetState(State::Idle);
                SetError(Error::LostConnection);
            }
            if (!IsConnected()) break;
            std::vector<Packet> packets;]=])
eden_patch(member_source "                packets.swap(send_list);"
    "                packets.swap(send_list);\n                send_list_budget.Reset();")
eden_patch(member_source [=[                ENetPacket* enetPacket = enet_packet_create(packet.GetData(), packet.GetDataSize(),
                                                            ENET_PACKET_FLAG_RELIABLE);
                enet_peer_send(server, 0, enetPacket);]=]
    [=[                const auto size = packet.GetDataSize();
                if (!enet_send_budget.Add(size)) {
                    Eden::Multiplayer::Debug("Outstanding ENet send budget exceeded");
                    SetState(State::Idle);
                    SetError(Error::LostConnection);
                    break;
                }
                ENetPacket* enetPacket = enet_packet_create(packet.GetData(), size, ENET_PACKET_FLAG_RELIABLE);
                if (!enetPacket) {
                    Eden::Multiplayer::Debug("Room packet allocation failed");
                    enet_send_budget.Release(size);
                    SetState(State::Idle);
                    SetError(Error::LostConnection);
                    break;
                }
                enetPacket->userData = &enet_send_budget;
                enetPacket->freeCallback = [](ENetPacket* sent) {
                    static_cast<Eden::Multiplayer::RoomSendBudget*>(sent->userData)->Release(sent->dataLength);
                };
                if (enet_peer_send(server, 0, enetPacket) != 0) {
                    Eden::Multiplayer::Debug("ENet send failed");
                    enet_packet_destroy(enetPacket);
                    SetState(State::Idle);
                    SetError(Error::LostConnection);
                    break;
                }]=])
write_derived("${MULTIPLAYER_OUTPUT}/room_member.cpp" "${member_source}")

file(READ "${MULTIPLAYER_SOURCE}/src/core/hle/service/ldn/lan_discovery.cpp" ldn_source)
eden_patch(ldn_source "#include \"core/hle/service/ldn/lan_discovery.h\""
    "#include \"core/hle/service/ldn/lan_discovery.h\"\n#include \"multiplayer_ldn.h\"")
eden_patch(ldn_source "void LANDiscovery::ReceivePacket(const Network::LDNPacket& packet) {"
    "void LANDiscovery::ReceivePacket(const Network::LDNPacket& packet) {\n    if (!Eden::Multiplayer::ValidLdnPacket(packet)) return;")
eden_patch(ldn_source "        connected_clients.push_back(packet.local_ip);"
    [=[        if (state != State::AccessPointCreated ||
            connected_clients.size() >= StationCountMax ||
            std::find(connected_clients.begin(), connected_clients.end(), packet.local_ip) !=
                connected_clients.end()) return;
        connected_clients.push_back(packet.local_ip);]=])
write_derived("${MULTIPLAYER_OUTPUT}/lan_discovery.cpp" "${ldn_source}")

set(MULTIPLAYER_SOCKET_HEADERS "${MULTIPLAYER_OUTPUT}/socket-headers")
# Remove the prior generated location: quoted includes search beside the derived .cpp first.
file(REMOVE "${MULTIPLAYER_OUTPUT}/core/internal_network/sockets.h"
    "${MULTIPLAYER_OUTPUT}/core/internal_network/socket_proxy.h"
    "${MULTIPLAYER_OUTPUT}/core/hle/service/sockets/bsd.h")
file(MAKE_DIRECTORY "${MULTIPLAYER_SOCKET_HEADERS}/core/internal_network")
file(READ "${MULTIPLAYER_SOURCE}/src/core/internal_network/sockets.h" sockets_header)
eden_patch(sockets_header "    virtual bool IsOpened() const = 0;"
    [=[    virtual bool IsOpened() const = 0;
    virtual std::optional<PollEvents> PollProxy(PollEvents events) { return std::nullopt; }]=])
write_derived("${MULTIPLAYER_SOCKET_HEADERS}/core/internal_network/sockets.h" "${sockets_header}")
file(READ "${MULTIPLAYER_SOURCE}/src/core/internal_network/network.cpp" socket_network)
eden_patch(socket_network "#include <algorithm>" "#include <algorithm>\n#include <chrono>")
eden_patch(socket_network "std::pair<s32, Errno> Poll(std::vector<PollFD>& pollfds, s32 timeout) {"
    "static std::pair<s32, Errno> PollNative(std::vector<PollFD>& pollfds, s32 timeout) {")
eden_patch(socket_network "Socket::~Socket() {" "#include \"multiplayer_poll.inc\"\n\nSocket::~Socket() {")
write_derived("${MULTIPLAYER_OUTPUT}/socket_network.cpp" "${socket_network}")

file(READ "${MULTIPLAYER_SOURCE}/src/core/internal_network/network_interface.cpp" interface_source)
eden_patch(interface_source "#include <algorithm>"
    "#include <algorithm>\n#include <cstring>")
eden_patch(interface_source "std::optional<Network::NetworkInterface> GetSelectedNetworkInterface() {"
    [=[std::optional<Network::NetworkInterface> GetSelectedNetworkInterface() {
    // Room addresses belong to the virtual /16, independent of host adapter discovery.
    if (auto member = GetRoomMember().lock(); member && member->IsConnected()) {
        NetworkInterface iface{};
        iface.name = "Eden room";
        iface.kind = HostAdapterKind::Wifi;
        const auto ip = member->GetFakeIpAddress();
        const IPv4Address mask{255, 255, 0, 0};
        std::memcpy(&iface.ip_address, ip.data(), ip.size());
        std::memcpy(&iface.subnet_mask, mask.data(), mask.size());
        return iface;
    }]=])
write_derived("${MULTIPLAYER_OUTPUT}/network_interface.cpp" "${interface_source}")

file(READ "${MULTIPLAYER_SOURCE}/src/core/internal_network/socket_proxy.h" proxy_header)
eden_patch(proxy_header "    bool IsOpened() const override;"
    "    bool IsOpened() const override;\n    std::optional<PollEvents> PollProxy(PollEvents events) override;")
eden_patch(proxy_header "#include <mutex>" "#include <mutex>\n#include <atomic>")
foreach(flag broadcast closed blocking)
    eden_patch(proxy_header "    bool ${flag} =" "    std::atomic<bool> ${flag} =")
endforeach()
eden_patch(proxy_header "    std::atomic<bool> closed = false;" "    std::atomic<bool> closed = true;")
eden_patch(proxy_header "    u32 receive_timeout = 0;" "    std::atomic<u32> receive_timeout{0};")
eden_patch(proxy_header "    Protocol protocol;"
    "    Protocol protocol{};\n    std::weak_ptr<RoomMember> receiving_member;\n    RoomMember::CallbackHandle<ProxyPacket> packet_callback;")
eden_patch(proxy_header "    std::queue<ProxyPacket> received_packets;"
    "    std::queue<ProxyPacket> received_packets;\n    std::size_t received_bytes = 0;")
write_derived("${MULTIPLAYER_SOCKET_HEADERS}/core/internal_network/socket_proxy.h" "${proxy_header}")
file(READ "${MULTIPLAYER_SOURCE}/src/core/internal_network/socket_proxy.cpp" proxy_source)
eden_patch(proxy_source "#include <chrono>"
    "#include <chrono>\n#include \"multiplayer_proxy.h\"")
eden_patch(proxy_source "ProxySocket::~ProxySocket() {"
    [=[ProxySocket::~ProxySocket() {
    // Unbind waits for any current callback before socket storage is destroyed.
    if (auto member = receiving_member.lock()) member->Unbind(packet_callback);]=])
eden_patch(proxy_source "void ProxySocket::HandleProxyPacket(const ProxyPacket& packet) {"
    [=[void ProxySocket::HandleProxyPacket(const ProxyPacket& packet) {
    std::lock_guard guard(packets_mutex);]=])
eden_patch(proxy_source "    protocol = socket_protocol;"
    [=[    {
        std::lock_guard guard(packets_mutex);
        protocol = socket_protocol;
        closed = false;
    }
    if (auto member = Network::GetRoomMember().lock()) {
        receiving_member = member;
        packet_callback = member->BindOnProxyPacketReceived(
            [this](const ProxyPacket& packet) { ProxySocket::HandleProxyPacket(packet); });
    }]=])
eden_patch(proxy_source "Errno ProxySocket::Bind(SockAddrIn addr) {"
    "Errno ProxySocket::Bind(SockAddrIn addr) {\n    std::lock_guard guard(packets_mutex);")
eden_patch(proxy_source "    const auto timeout = receive_timeout == 0 ? 5000 : receive_timeout;"
    "    const auto configured_timeout = receive_timeout.load();\n    const auto timeout = configured_timeout == 0 ? 5000 : configured_timeout;")
eden_patch(proxy_source "            if (received_packets.size() > 0) {"
    "            if (closed) return {-1, Errno::BADF};\n            if (received_packets.size() > 0) {")
eden_patch(proxy_source [=[                                          const SockAddrIn* addr) {
    ASSERT(flags == 0);]=]
    [=[                                          const SockAddrIn* addr) {
    ASSERT(flags == 0);
    if (message.size() > Eden::Multiplayer::MaxProxyPayloadBytes) return {-1, Errno::MSGSIZE};
    std::lock_guard guard(packets_mutex);
    if (closed) return {-1, Errno::BADF};
    if (!addr) return {-1, Errno::INVAL};]=])
eden_patch(proxy_source [=[    decompressed.data = Common::Compression::DecompressDataZSTD(packet.data);

    std::lock_guard guard(packets_mutex);
    received_packets.push(decompressed);]=] [=[    if (!Eden::Multiplayer::DecodeProxyPayload(packet.data, decompressed.data)) return;

    // A stalled guest must not accumulate unbounded data from a room peer.
    if (received_packets.size() >= Eden::Multiplayer::MaxProxyQueuePackets ||
        decompressed.data.size() > Eden::Multiplayer::MaxProxyQueueBytes - received_bytes) return;
    received_bytes += decompressed.data.size();
    received_packets.push(std::move(decompressed));]=])
eden_patch(proxy_source "received_packets.pop();"
    "received_bytes -= packet.data.size();\n                received_packets.pop();")
eden_patch(proxy_source [=[            std::vector<u8> numArray(packet.data.size() - max_length);
            std::copy(packet.data.begin() + max_length, packet.data.end(),
                      std::back_inserter(numArray));
            packet.data = numArray;]=] [=[            if (!peek) {
                packet.data.erase(packet.data.begin(), packet.data.begin() + max_length);
                received_bytes -= max_length;
            }]=])
eden_patch(proxy_source "Errno ProxySocket::Close() {"
    [=[Errno ProxySocket::Close() {
    std::lock_guard guard(packets_mutex);
    received_packets = {};
    received_bytes = 0;]=])
eden_patch(proxy_source "    fd = INVALID_SOCKET;\n    closed = true;" "    closed = true;")
eden_patch(proxy_source "    return fd != INVALID_SOCKET;" "    return !closed;")
eden_patch(proxy_source "bool ProxySocket::IsOpened() const {"
    [=[std::optional<PollEvents> ProxySocket::PollProxy(PollEvents events) {
    std::lock_guard guard(packets_mutex);
    if (closed) return PollEvents::Nval;
    auto ready = events & PollEvents::Out;
    if (!received_packets.empty()) ready |= events & (PollEvents::In | PollEvents::RdNorm);
    return ready;
}

bool ProxySocket::IsOpened() const {]=])
write_derived("${MULTIPLAYER_OUTPUT}/socket_proxy.cpp" "${proxy_source}")

file(READ "${MULTIPLAYER_SOURCE}/src/core/hle/service/sockets/bsd.h" bsd_header)
eden_patch(bsd_header "#include <memory>" "#include <memory>\n#include <atomic>\n#include \"multiplayer_descriptors.h\"")
eden_patch(bsd_header "    static constexpr size_t MAX_FD = 128;"
    "    static constexpr size_t MAX_FD = Eden::Multiplayer::SocketDescriptors::Capacity;")
eden_patch(bsd_header [=[    struct FileDescriptor {
        std::shared_ptr<Network::SocketBase> socket;
        s32 flags = 0;
        bool is_connection_based = false;
    };]=] "    using FileDescriptor = Eden::Multiplayer::SocketDescriptor;")
eden_patch(bsd_header "    s32 FindFreeFileDescriptorHandle() noexcept;" "")
eden_patch(bsd_header "    bool IsFileDescriptorValid(s32 fd) const noexcept;" "")
eden_patch(bsd_header "    static inline std::array<std::optional<FileDescriptor>, MAX_FD> file_descriptors{};"
    "    static inline std::atomic<unsigned> live_instances{};\n    static inline Eden::Multiplayer::SocketDescriptors file_descriptors;")
eden_patch(bsd_header [=[    /// Callback to parse and handle a received wifi packet.
    void OnProxyPacketReceived(const Network::ProxyPacket& packet);]=] "")
eden_patch(bsd_header [=[    // Callback identifier for the OnProxyPacketReceived event.
    Network::RoomMember::CallbackHandle<Network::ProxyPacket> proxy_packet_received;]=] "")
file(MAKE_DIRECTORY "${MULTIPLAYER_SOCKET_HEADERS}/core/hle/service/sockets")
write_derived("${MULTIPLAYER_SOCKET_HEADERS}/core/hle/service/sockets/bsd.h" "${bsd_header}")
file(READ "${MULTIPLAYER_SOURCE}/src/core/hle/service/sockets/bsd.cpp" bsd_source)
eden_patch(bsd_source [=[void BSD_USA::OnProxyPacketReceived(const Network::ProxyPacket& packet) {
    for (auto& optional_descriptor : file_descriptors) {
        if (!optional_descriptor.has_value()) {
            continue;
        }
        FileDescriptor& descriptor = *optional_descriptor;
        descriptor.socket.get()->HandleProxyPacket(packet);
    }
}]=] "")
eden_patch(bsd_source [=[BSD_USA::~BSD_USA() {
    if (auto room_member = Network::GetRoomMember().lock()) {
        room_member->Unbind(proxy_packet_received);
    }
}]=] [=[BSD_USA::~BSD_USA() {
    const auto previous = live_instances.fetch_sub(1);
    ASSERT(previous > 0);
    if (previous != 1) return;
    // All BSD services are gone; no descriptor may survive into the next game.
    file_descriptors.Clear();
}]=])
eden_patch(bsd_source [=[    if (auto room_member = Network::GetRoomMember().lock()) {
        proxy_packet_received = room_member->BindOnProxyPacketReceived(
            [this](const Network::ProxyPacket& packet) { OnProxyPacketReceived(packet); });
    } else {
        LOG_ERROR(Service, "Network isn't initialized");
    }]=] "    ++live_instances; // Proxy sockets own their receive subscriptions.")
eden_patch(bsd_source "import network;"
    "import network;\n#include \"multiplayer_session.h\"")
eden_replace_block(bsd_source "std::pair<s32, Errno> BSD_USA::SocketImpl("
    "Errno BSD_USA::BindImpl(" "")
eden_replace_block(bsd_source "Errno BSD_USA::CloseImpl("
    "std::optional<std::shared_ptr<Network::SocketBase>> BSD_USA::GetSocket(" "")
eden_replace_block(bsd_source "s32 BSD_USA::FindFreeFileDescriptorHandle()"
    "void BSD_USA::BuildErrnoResponse(" "")
eden_patch(bsd_source "    if (!IsFileDescriptorValid(fd)) {"
    "    const auto descriptor_entry = file_descriptors.Get(fd);\n    if (!descriptor_entry) {")
eden_patch(bsd_source "file_descriptors[fd]" "descriptor_entry")
string(APPEND bsd_source "\nnamespace Service::Sockets {\n#include \"multiplayer_bsd.inc\"\n}\n")
write_derived("${MULTIPLAYER_OUTPUT}/bsd.cpp" "${bsd_source}")

if(TARGET network)
    get_target_property(packet_sources network SOURCES)
    list(REMOVE_ITEM packet_sources packet.cpp room_member.cpp)
    set_property(TARGET network PROPERTY SOURCES "${packet_sources}")
    target_sources(network PRIVATE "${MULTIPLAYER_OUTPUT}/packet.cpp"
        "${MULTIPLAYER_OUTPUT}/room_member.cpp")
    target_include_directories(network BEFORE PUBLIC "${MULTIPLAYER_OUTPUT}")
    target_include_directories(network PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
    eden_module_override(network network_modules "(^|/)packet\\.ixx$" "${MULTIPLAYER_OUTPUT}/network/packet.ixx")
    eden_module_override(network network_modules "(^|/)room_member\\.ixx$" "${MULTIPLAYER_OUTPUT}/network/room_member.ixx")
    # Direct-mode ccache can miss a new header shadowing one in the upstream tree.
    if(CMAKE_CXX_COMPILER_LAUNCHER)
        set_property(TARGET network PROPERTY CXX_COMPILER_LAUNCHER
            "${CMAKE_COMMAND};-E;env;CCACHE_EXTRAFILES=${MULTIPLAYER_OUTPUT}/network/room_member.ixx:${MULTIPLAYER_OUTPUT}/network/packet.ixx;${CMAKE_CXX_COMPILER_LAUNCHER}")
    endif()
endif()
if(TARGET core)
    get_target_property(ldn_sources core SOURCES)
    list(REMOVE_ITEM ldn_sources hle/service/ldn/lan_discovery.cpp internal_network/socket_proxy.cpp internal_network/network.cpp internal_network/network_interface.cpp hle/service/sockets/bsd.cpp)
    set_property(TARGET core PROPERTY SOURCES "${ldn_sources}")
    target_sources(core PRIVATE "${MULTIPLAYER_OUTPUT}/lan_discovery.cpp"
        "${MULTIPLAYER_OUTPUT}/socket_proxy.cpp" "${MULTIPLAYER_OUTPUT}/socket_network.cpp"
        "${MULTIPLAYER_OUTPUT}/network_interface.cpp" "${MULTIPLAYER_OUTPUT}/bsd.cpp")
    target_include_directories(core BEFORE PRIVATE "${MULTIPLAYER_SOCKET_HEADERS}" "${MULTIPLAYER_OUTPUT}")
    target_include_directories(core PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
    target_link_libraries(core PRIVATE zstd::zstd)
endif()
