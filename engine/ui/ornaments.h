#pragma once
// ---------------------------------------------------------------------------
// The UI's painted ornaments (game/data/ornaments.json, made by
// tools/ui/build_ornaments.py): the image "icon:orn.<name>" of a document or a
// stylesheet. A row's `size` is what it measures in dp; it is painted at twice
// that, sharp at 4K and halved exactly at 1080 lines. All white, tinted by
// `image-color`. Read when RmlUi asks, so F12 shows an edit.
// ---------------------------------------------------------------------------
#include "engine/player/icons.h"
#include "worldgen/assign/json_lite.h"

#include <exception>
#include <string>
#include <vector>

namespace engine {
namespace ui {

const int kOrnamentScale = 2;   // painted pixels a dp

inline bool paint_ornament(const char* path, const std::string& name, std::vector<uint8_t>& rgba, int& w, int& h,
                           std::string& error) {
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        const jsonlite::Value& row = root.at(name.c_str());
        const jsonlite::Array& size = row.array("size");
        const jsonlite::Array& grid = row.array("grid");
        if (size.size() != 2 || grid.size() != 2) throw std::runtime_error("size and grid want two numbers");
        w = int(size[0].num) * kOrnamentScale;
        h = int(size[1].num) * kOrnamentScale;
        if (w <= 0 || h <= 0 || w > 2048 || h > 2048 || grid[0].num <= 0 || grid[1].num <= 0)
            throw std::runtime_error("size or grid out of range");
        std::vector<engine::player::IconShape> shapes;
        for (const jsonlite::Value& v : row.array("shapes")) shapes.push_back(engine::player::parse_icon_shape(v));
        engine::player::paint_shapes(shapes, w, h, float(grid[0].num), float(grid[1].num), rgba);
        return true;
    } catch (const std::exception& e) {
        error = std::string(path) + ", " + name + ": " + e.what();
        return false;
    }
}

}  // namespace ui
}  // namespace engine
