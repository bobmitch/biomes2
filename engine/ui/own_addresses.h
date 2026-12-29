// The addresses this machine goes by on its own network, for a host to read out to a friend.
// What the internet knows it by is the router's to say, and is not here.
#ifndef ENGINE_UI_OWN_ADDRESSES_H
#define ENGINE_UI_OWN_ADDRESSES_H

#include <string>
#include <vector>

namespace engine {
namespace ui {

// IPv4, those on a network with a way out of it first. Takes a millisecond or so.
std::vector<std::string> own_addresses();

}  // namespace ui
}  // namespace engine

#endif
