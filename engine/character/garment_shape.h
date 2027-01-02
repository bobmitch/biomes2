// A garment's numbers (items.json, a wear item's `garment`), read by the item
// table and built by garment.cpp. Metres, in the body's bind pose: Y up, the
// arms straight out along X, facing +Z.
#ifndef ENGINE_CHARACTER_GARMENT_SHAPE_H
#define ENGINE_CHARACTER_GARMENT_SHAPE_H

namespace engine {

// Boots have a sole, wraps none. NOTHING FOR THE HANDS, on purpose: they hold things.
enum class GarmentCut { Tunic, Trousers, Cap, Hood, Boots, Wraps };

struct GarmentShape {
    bool  has = false;
    GarmentCut cut = GarmentCut::Tunic;
    bool  wool = false;         // else leather
    float bind_m = 0.0f;        // trousers: cords crossed round the calf to this height, 0 none
    float hem_m = 0.74f;        // height of the hem; a cap's, over the brow; a boot's, its top
    float sole_m = 0.0f;        // boots: what they stand on, under the foot
    float sleeve_m = 0.35f;     // how far out along the arm it ends
    float ease_m = 0.012f;      // how far it stands off the smoothed body
    float smooth_m = 0.022f;    // how much of the body's modelling it hides
    float flare_m = 0.045f;     // the skirt, wider at the hem than at the hip; trousers, at the ankle
    float slit_m = 0.17f;       // the side slits, up from the hem
    float neck_m = 0.0f;        // the neckline, wider and lower by this: loose cloth needs it, or it stands clear of the hole
    float open_m = 0.13f;       // the laced opening, down from the neck
    float fold_m = 0.006f;      // creases
    float thick_m = 0.005f;
    float quilt_m = 0.0f;       // PADDED: stitched in channels this far apart, stuffed between (wraps: how fat the strips are), 0 none
    float belt_y = 1.065f;      // 0 for none
    float belt_h = 0.042f;
    float colour[3] = {0.45f, 0.29f, 0.17f};        // sRGB
    float cord[3] = {0.72f, 0.60f, 0.42f};
    float belt[3] = {0.27f, 0.17f, 0.10f};
};

}  // namespace engine

#endif
