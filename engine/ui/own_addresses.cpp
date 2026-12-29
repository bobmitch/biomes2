#include "engine/ui/own_addresses.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

namespace engine {
namespace ui {

std::vector<std::string> own_addresses() {
    std::vector<std::string> out, rest;
    ULONG size = 16 * 1024;
    std::vector<unsigned char> room;
    ULONG r = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 3 && r == ERROR_BUFFER_OVERFLOW; ++i) {
        room.resize(size);
        r = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr,
                                 reinterpret_cast<IP_ADAPTER_ADDRESSES*>(room.data()), &size);
    }
    if (r != NO_ERROR) return out;
    for (const IP_ADAPTER_ADDRESSES* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(room.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (const IP_ADAPTER_UNICAST_ADDRESS* u = a->FirstUnicastAddress; u; u = u->Next) {
            const unsigned char* b = reinterpret_cast<const unsigned char*>(&reinterpret_cast<const sockaddr_in*>(u->Address.lpSockaddr)->sin_addr);
            if (b[0] == 169 && b[1] == 254) continue;          // it was given none
            (a->FirstGatewayAddress ? out : rest).push_back(std::to_string(b[0]) + "." + std::to_string(b[1]) + "." + std::to_string(b[2]) + "." + std::to_string(b[3]));
        }
    }
    out.insert(out.end(), rest.begin(), rest.end());
    return out;
}

}  // namespace ui
}  // namespace engine
