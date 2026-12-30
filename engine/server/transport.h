// ---------------------------------------------------------------------------
// BYTES BETWEEN TWO MACHINES (docs/adr-036-multiplayer.md decision 7, phase 4): our own
// small face on a sockets library, which is Valve's GameNetworkingSockets behind it (UDP,
// encrypted, over IPv4 or v6). Nothing outside transport.cpp knows that, so the Steam version of the
// same can take its place.
//
// One of these either listens or has called somebody. A PEER is one connection, by a
// number that is never given out again. `sure` messages arrive, in order; the rest may be
// lost, come twice or late, which is what the game's own go by (link.h makes good what
// has to arrive). No message is over kMost.
//
// WHAT COMES OFF IT IS A STRANGER'S. This says only that it is bytes, and how many.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_TRANSPORT_H
#define ENGINE_SERVER_TRANSPORT_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace engine {
namespace server {

const uint16_t kPort = 7636;             // where a host listens if not told

class Transport {
public:
    Transport();
    ~Transport();                        // hangs up on everybody
    Transport(const Transport&) = delete;
    Transport& operator=(const Transport&) = delete;

    // "", "7700", "127.0.0.1" or "192.168.1.5:7700": with no address, every one this machine has.
    bool listen(const std::string& at, std::string& err);
    // "192.168.1.5" or "192.168.1.5:7700" (localhost will do). Whether anybody answers is heard in `poll`.
    bool call(const std::string& at, std::string& err);
    uint16_t port() const;               // the one listened on

    // What has happened since last time, in order. Bytes at most `most` messages a peer:
    // the rest wait. Any of them may be told to hang up in it.
    std::function<void(uint32_t peer)> opened;                              // a line is there, both ends
    std::function<void(uint32_t peer, const uint8_t* bytes, size_t n)> came;
    std::function<void(uint32_t peer, const std::string& why, bool said)> closed;    // `said`: by the other end, in those words
    void poll(int most = 512);

    // False if it is not there to be sent to.
    bool send(uint32_t peer, const uint8_t* bytes, size_t n, bool sure);
    void hang_up(uint32_t peer, const std::string& why);

    struct Quality { float ping_s = 0.1f; float lost = 0.0f; float out = 0.0f, in = 0.0f; };   // bytes a second, all of it counted
    Quality quality(uint32_t peer) const;
    std::string whose(uint32_t peer) const;
    // Who they are to be counted as: the address alone, and of the new long ones the half that is
    // a household's (a /64), since anybody has as many of the rest as they like.
    std::string address(uint32_t peer) const;                                 // their address
    size_t peers() const;

    // THE DEBUG SWITCH, for every one in this program from now on: half the ping each way,
    // and that share of messages lost each way.
    static void rough(float ping_s, float loss);

    static const size_t kMost = 1400;

private:
    void read(uint32_t peer, int most);
    struct Impl;
    std::unique_ptr<Impl> i_;
};

}  // namespace server
}  // namespace engine

#endif
