#include "engine/server/store.h"

#include "engine/build/structures.h"

#include <algorithm>

namespace engine {
namespace server {

namespace {
bool empty(const player::Carried& c) { return c.count <= 0; }
// One pile of the two: how worn each is would be lost.
bool together(const player::Carried& a, const player::Carried& b) { return a.item == b.item && a.wear <= 0.0f && b.wear <= 0.0f; }
// Those there are for them, nearest first.
void usable(const build::Structures& b, const float at[3], float r, int who, std::vector<uint32_t>& out) {
    b.stores_near(at, r, out);
    out.erase(std::remove_if(out.begin(), out.end(), [&](uint32_t id) { const int u = b.find(id)->used_by; return u != 0 && u != who; }), out.end());
}
}  // namespace

void stored(const Store& s, const player::ItemTable& items, std::vector<Stack>& out) {
    out.clear();
    for (const player::Carried& c : s) {
        const int item = empty(c) ? -1 : items.find(c.item);
        out.push_back(item < 0 ? Stack() : Stack{item, c.count, c.wear});
    }
}

bool store_put(Store& s, int slots, const player::ItemTable& items, int slot, const Stack& in, std::vector<Stack>& back) {
    if (slot >= slots || !items.valid(in.item) || in.count <= 0) return false;
    if (int(s.size()) < slots) s.resize(size_t(slots));
    const int most = items[in.item].stack;
    const player::Carried it = {items[in.item].id, in.count, in.wear};
    int left = in.count;
    auto add = [&](player::Carried& c) {
        const int n = (std::min)(left, most - (empty(c) ? 0 : c.count));
        if (n <= 0) return;
        const int had = empty(c) ? 0 : c.count;
        c = it;
        c.count = had + n;
        left -= n;
    };
    if (slot < 0) {
        for (player::Carried& c : s) if (!empty(c) && together(c, it)) add(c);
        for (player::Carried& c : s) if (empty(c)) add(c);
    } else {
        player::Carried& c = s[size_t(slot)];
        if (empty(c) || together(c, it)) add(c);
        else {
            if (in.count > most) return false;
            const int was = items.find(c.item);
            if (was >= 0) back.push_back({was, c.count, c.wear});
            c = it;
            return true;
        }
    }
    if (left == in.count) return false;
    if (left > 0) back.push_back({in.item, left, in.wear});
    return true;
}

bool store_take(Store& s, const player::ItemTable& items, int slot, const Stack& want) {
    if (slot < 0 || slot >= int(s.size()) || !items.valid(want.item) || want.count <= 0) return false;
    player::Carried& c = s[size_t(slot)];
    if (empty(c) || c.item != items[want.item].id || c.count < want.count || c.wear != want.wear) return false;
    if ((c.count -= want.count) <= 0) c = player::Carried();
    return true;
}

bool store_move(Store& s, int slots, const player::ItemTable& items, int from, int to, int count) {
    if (from < 0 || from >= int(s.size()) || to < 0 || to >= slots || from == to || empty(s[size_t(from)])) return false;
    if (int(s.size()) < slots) s.resize(size_t(slots));
    player::Carried &a = s[size_t(from)], &b = s[size_t(to)];
    const int item = items.find(a.item);
    if (item < 0) return false;
    const int want = count <= 0 || count > a.count ? a.count : count;
    if (empty(b) || together(a, b)) {
        const int had = empty(b) ? 0 : b.count, n = (std::min)(want, items[item].stack - had);
        if (n > 0) {
            b = {a.item, had + n, a.wear};
            if ((a.count -= n) <= 0) a = player::Carried();
            return true;
        }
    }
    if (want < a.count) return false;
    std::swap(a, b);
    return true;
}

void stores_hold(const build::Structures& b, const player::ItemTable& items, const float at[3], float r, int who, std::vector<int>& out) {
    out.assign(size_t(items.size()), 0);
    if (r <= 0.0f || !b.table()) return;
    std::vector<uint32_t> near_it;
    usable(b, at, r, who, near_it);
    for (const uint32_t id : near_it)
        for (const player::Carried& c : b.find(id)->store) {
            const int item = empty(c) || c.wear > 0.0f ? -1 : items.find(c.item);
            if (item >= 0) out[size_t(item)] += c.count;
        }
}

bool stores_draw(build::Structures& b, const player::ItemTable& items, const float at[3], float r, int who, const std::vector<Stack>& want, bool look) {
    std::vector<int> there, need(size_t(items.size()), 0);
    stores_hold(b, items, at, r, who, there);
    for (const Stack& w : want) {
        if (!items.valid(w.item) || w.count <= 0) return false;
        if ((need[size_t(w.item)] += w.count) > there[size_t(w.item)]) return false;
    }
    if (look) return true;
    std::vector<uint32_t> near_it;
    usable(b, at, r, who, near_it);
    for (const uint32_t id : near_it) {
        Store s = b.find(id)->store;
        bool any = false;
        for (player::Carried& c : s) {
            const int item = empty(c) || c.wear > 0.0f ? -1 : items.find(c.item);
            if (item < 0 || need[size_t(item)] <= 0) continue;
            const int n = (std::min)(c.count, need[size_t(item)]);
            need[size_t(item)] -= n;
            if ((c.count -= n) <= 0) c = player::Carried();
            any = true;
        }
        if (any) b.set_store(id, std::move(s));
    }
    return true;
}

}  // namespace server
}  // namespace engine
