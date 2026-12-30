#include "engine/server/transport.h"

#include <steam/isteamnetworkingutils.h>
#include <steam/steamnetworkingsockets.h>

#include <algorithm>
#include <cstdlib>
#include <map>
#include <mutex>

namespace engine {
namespace server {

namespace {

// The library is one for the program: up with the first of these, and down as it ends.
bool library(std::string& err) {
    static bool up = false, tried = false;
    static std::string why;
    static std::mutex m;
    std::lock_guard<std::mutex> l(m);
    if (!tried) {
        tried = true;
        SteamNetworkingErrMsg e = {};
        up = GameNetworkingSockets_Init(nullptr, e);
        if (!up) why = e;
        else {
            std::atexit([] { GameNetworkingSockets_Kill(); });
            ISteamNetworkingUtils* u = SteamNetworkingUtils();
            // Direct, by address, and nobody to vouch for either end: what is said is
            // encrypted, who says it is not proved.
            u->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_IP_AllowWithoutAuth, 1);
            // How fast somebody may be sent to is the feed's own to keep (feed.h); this
            // only must not be slower.
            u->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_SendRateMin, 256 * 1024);
            u->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_SendRateMax, 2 * 1024 * 1024);
            u->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_SendBufferSize, 1024 * 1024);
            u->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_TimeoutInitial, 8000);
            u->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_TimeoutConnected, 10000);
            // Each message is a frame's worth already: nothing gained by holding it back.
            u->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_NagleTime, 0);
        }
    }
    if (!up) err = "the sockets library did not start: " + why;
    return up;
}

// An address, a port, or both. False if it is neither.
bool parse(const std::string& at, bool need_address, SteamNetworkingIPAddr& out) {
    out.Clear();
    std::string s = at;
    if (s.rfind("localhost", 0) == 0) s = "127.0.0.1" + s.substr(9);
    const bool digits = !s.empty() && s.find_first_not_of("0123456789") == std::string::npos;
    if (s.empty() || digits) {
        if (need_address) return false;
        const long p = digits && s.size() <= 5 ? std::strtol(s.c_str(), nullptr, 10) : digits ? 0 : long(kPort);
        if (p <= 0 || p > 65535) return false;
        out.m_port = uint16(p);
        return true;
    }
    if (s.find_first_not_of("0123456789abcdefABCDEF.:[]") != std::string::npos || !out.ParseString(s.c_str())) return false;
    if (out.m_port == 0) out.m_port = kPort;
    return true;
}

}  // namespace

struct Transport::Impl {
    struct Peer { HSteamNetConnection line = k_HSteamNetConnection_Invalid; bool open = false; };
    HSteamListenSocket ear = k_HSteamListenSocket_Invalid;
    HSteamNetPollGroup group = k_HSteamNetPollGroup_Invalid;
    std::map<uint32_t, Peer> peers;
    uint32_t next = 1;
    uint16_t port = 0;
    ISteamNetworkingSockets* s = nullptr;

    struct Change { HSteamNetConnection line; ESteamNetworkingConnectionState now; int reason; std::string why; bool mine; };
    std::vector<Change> changes;

    // The library calls back with no word of which of these it is for: by the listening
    // socket or the line, which are only ever one's.
    static std::map<HSteamNetConnection, Impl*>& lines() { static std::map<HSteamNetConnection, Impl*> m; return m; }
    static std::map<HSteamListenSocket, Impl*>& ears() { static std::map<HSteamListenSocket, Impl*> m; return m; }

    static void changed(SteamNetConnectionStatusChangedCallback_t* c) {
        Impl* i = nullptr;
        const auto l = lines().find(c->m_hConn);
        if (l != lines().end()) i = l->second;
        else if (c->m_info.m_hListenSocket != k_HSteamListenSocket_Invalid) {
            const auto e = ears().find(c->m_info.m_hListenSocket);
            if (e != ears().end()) i = e->second;
        }
        if (!i) return;
        i->changes.push_back({c->m_hConn, c->m_info.m_eState, c->m_info.m_eEndReason, c->m_info.m_szEndDebug,
                              c->m_info.m_eState == k_ESteamNetworkingConnectionState_ProblemDetectedLocally});
    }

    uint32_t of(HSteamNetConnection line) const {
        for (const auto& p : peers) if (p.second.line == line) return p.first;
        return 0;
    }
    uint32_t add(HSteamNetConnection line) {
        const uint32_t id = next++;
        peers[id].line = line;
        lines()[line] = this;
        s->SetConnectionPollGroup(line, group);
        return id;
    }
    void close(HSteamNetConnection line, const std::string& why) {
        // What was sent and has to arrive still does (`linger`).
        lines().erase(line);
        s->CloseConnection(line, k_ESteamNetConnectionEnd_App_Generic, why.c_str(), true);
    }
    bool begin(std::string& err) {
        if (!library(err)) return false;
        s = SteamNetworkingSockets();
        group = s->CreatePollGroup();
        return true;
    }
};

Transport::Transport() : i_(new Impl) {}

Transport::~Transport() {
    if (!i_->s) return;
    for (const auto& p : i_->peers) i_->close(p.second.line, "gone");
    if (i_->ear != k_HSteamListenSocket_Invalid) {
        Impl::ears().erase(i_->ear);
        i_->s->CloseListenSocket(i_->ear);
    }
    i_->s->DestroyPollGroup(i_->group);
}

bool Transport::listen(const std::string& at, std::string& err) {
    SteamNetworkingIPAddr a;
    if (!parse(at, false, a)) { err = "\"" + at + "\" is not a port, nor an address of this machine's"; return false; }
    if (!i_->begin(err)) return false;
    SteamNetworkingConfigValue_t v;
    v.SetPtr(k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged, reinterpret_cast<void*>(&Impl::changed));
    i_->ear = i_->s->CreateListenSocketIP(a, 1, &v);
    if (i_->ear == k_HSteamListenSocket_Invalid) { err = "port " + std::to_string(a.m_port) + " cannot be listened on: is another game hosting?"; return false; }
    Impl::ears()[i_->ear] = i_.get();
    i_->port = a.m_port;
    return true;
}

bool Transport::call(const std::string& at, std::string& err) {
    SteamNetworkingIPAddr a;
    if (!parse(at, true, a)) { err = "\"" + at + "\" is not an address: it is numbers, like 192.168.1.5 or 192.168.1.5:7636"; return false; }
    if (!i_->begin(err)) return false;
    SteamNetworkingConfigValue_t v;
    v.SetPtr(k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged, reinterpret_cast<void*>(&Impl::changed));
    const HSteamNetConnection line = i_->s->ConnectByIPAddress(a, 1, &v);
    if (line == k_HSteamNetConnection_Invalid) { err = "cannot call " + at; return false; }
    i_->add(line);
    return true;
}

uint16_t Transport::port() const { return i_->port; }
size_t Transport::peers() const { return i_->peers.size(); }

void Transport::poll(int most) {
    Impl& I = *i_;
    if (!I.s) return;
    I.s->RunCallbacks();
    std::vector<Impl::Change> now;
    now.swap(I.changes);
    for (const Impl::Change& c : now) {
        uint32_t id = I.of(c.line);
        switch (c.now) {
        case k_ESteamNetworkingConnectionState_Connecting:
            // Somebody calls: taken, and it is for whoever listens to say what of it.
            if (id == 0 && I.ear != k_HSteamListenSocket_Invalid && I.s->AcceptConnection(c.line) == k_EResultOK) I.add(c.line);
            break;
        case k_ESteamNetworkingConnectionState_Connected:
            if (id == 0 || I.peers[id].open) break;
            I.peers[id].open = true;
            if (opened) opened(id);
            break;
        case k_ESteamNetworkingConnectionState_ClosedByPeer:
        case k_ESteamNetworkingConnectionState_ProblemDetectedLocally: {
            if (id == 0) { I.s->CloseConnection(c.line, 0, nullptr, false); break; }
            // What came before it hung up is still to be read.
            read(id, most);
            if (!I.peers.count(id)) break;
            const bool was = I.peers[id].open;
            const bool said = !c.mine && c.reason >= k_ESteamNetConnectionEnd_App_Min && c.reason <= k_ESteamNetConnectionEnd_App_Max;
            I.peers.erase(id);
            Impl::lines().erase(c.line);
            I.s->CloseConnection(c.line, 0, nullptr, false);
            if (closed) closed(id, said ? c.why : was ? "the line was lost" : "nobody answered", said);
            break;
        }
        default: break;
        }
    }
    std::vector<uint32_t> all;
    for (const auto& p : I.peers) all.push_back(p.first);
    for (uint32_t id : all) read(id, most);
}

void Transport::read(uint32_t peer, int most) {
    for (int n = 0; n < most;) {
        const auto it = i_->peers.find(peer);
        if (it == i_->peers.end()) return;
        SteamNetworkingMessage_t* m[32];
        const int got = i_->s->ReceiveMessagesOnConnection(it->second.line, m, (std::min)(32, most - n));
        if (got <= 0) return;
        for (int k = 0; k < got; ++k) {
            // It may have been hung up on by what the last one said.
            if (came && i_->peers.count(peer) && m[k]->m_cbSize > 0 && size_t(m[k]->m_cbSize) <= kMost)
                came(peer, static_cast<const uint8_t*>(m[k]->m_pData), size_t(m[k]->m_cbSize));
            m[k]->Release();
        }
        n += got;
    }
}

bool Transport::send(uint32_t peer, const uint8_t* bytes, size_t n, bool sure) {
    const auto it = i_->peers.find(peer);
    if (it == i_->peers.end() || n == 0 || n > kMost) return false;
    return i_->s->SendMessageToConnection(it->second.line, bytes, uint32(n), sure ? k_nSteamNetworkingSend_ReliableNoNagle : k_nSteamNetworkingSend_UnreliableNoNagle,
                                          nullptr) == k_EResultOK;
}

void Transport::hang_up(uint32_t peer, const std::string& why) {
    const auto it = i_->peers.find(peer);
    if (it == i_->peers.end()) return;
    i_->close(it->second.line, why);
    i_->peers.erase(it);
}

Transport::Quality Transport::quality(uint32_t peer) const {
    Quality q;
    const auto it = i_->peers.find(peer);
    SteamNetConnectionRealTimeStatus_t s;
    if (it == i_->peers.end() || i_->s->GetConnectionRealTimeStatus(it->second.line, &s, 0, nullptr) != k_EResultOK) return q;
    if (s.m_nPing >= 0) q.ping_s = float(s.m_nPing) * 0.001f;
    if (s.m_flConnectionQualityLocal >= 0.0f) q.lost = 1.0f - s.m_flConnectionQualityLocal;
    q.out = s.m_flOutBytesPerSec;
    q.in = s.m_flInBytesPerSec;
    return q;
}

std::string Transport::whose(uint32_t peer) const {
    const auto it = i_->peers.find(peer);
    SteamNetConnectionInfo_t c;
    if (it == i_->peers.end() || !i_->s->GetConnectionInfo(it->second.line, &c)) return "?";
    char b[SteamNetworkingIPAddr::k_cchMaxString] = {};
    c.m_addrRemote.ToString(b, sizeof b, true);
    return b;
}

std::string Transport::address(uint32_t peer) const {
    const auto it = i_->peers.find(peer);
    SteamNetConnectionInfo_t c;
    if (it == i_->peers.end() || !i_->s->GetConnectionInfo(it->second.line, &c)) return "?";
    SteamNetworkingIPAddr a = c.m_addrRemote;
    a.m_port = 0;
    const bool old = a.IsIPv4() || a.IsLocalHost();
    if (!old) for (int k = 8; k < 16; ++k) a.m_ipv6[k] = 0;
    char b[SteamNetworkingIPAddr::k_cchMaxString] = {};
    a.ToString(b, sizeof b, false);
    return old ? std::string(b) : std::string(b) + "/64";
}

void Transport::rough(float ping_s, float loss) {
    std::string err;
    if (!library(err)) return;
    ISteamNetworkingUtils* u = SteamNetworkingUtils();
    const int32 lag = int32(500.0f * (std::max)(0.0f, ping_s));
    const float lost = 100.0f * (std::max)(0.0f, (std::min)(0.9f, loss));
    u->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_FakePacketLag_Send, lag);
    u->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_FakePacketLag_Recv, lag);
    u->SetGlobalConfigValueFloat(k_ESteamNetworkingConfig_FakePacketLoss_Send, lost);
    u->SetGlobalConfigValueFloat(k_ESteamNetworkingConfig_FakePacketLoss_Recv, lost);
}

}  // namespace server
}  // namespace engine
