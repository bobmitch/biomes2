// ---------------------------------------------------------------------------
// A segment on the screen and how much of a pixel it covers: ONE copy, for the
// raster that writes the layers and the resolve that reads them back, which has
// only the segment's name and must find the same coverage and place along it.
//
// Pixels are the RASTER's: the groom's rectangle, h_screen.z screen pixels each.
// ---------------------------------------------------------------------------
#ifndef HAIR_COVER_HLSLI
#define HAIR_COVER_HLSLI

struct HairSeg {
    float2 a, b;        // ends, raster pixels from the rectangle's corner
    float  wa, wb;      // view depths
    float  ra, rb;      // half widths, pixels
    float  reach;       // the furthest it can touch from its line
    float  slope, inv_len;
    bool   steep;       // y is the major axis
};

bool hair_project(float3 rel_cam, out float2 px, out float w) {
    const float4 c = mul(float4(rel_cam, 1.0f), h_vp);
    w = c.w;
    const float2 ndc = c.xy / max(c.w, 1e-4f);
    px = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f) * h_screen.xy / h_screen.z - float2(h_rect.xy);
    return c.w > h_depth.z;
}

// From two points (xyz from the origin, w the width's share).
bool hair_seg(float4 a, float4 b, out HairSeg q) {
    q = (HairSeg)0;
    if (!hair_project(a.xyz + h_org_cam.xyz, q.a, q.wa)) return false;
    if (!hair_project(b.xyz + h_org_cam.xyz, q.b, q.wb)) return false;
    const float k = 0.5f * h_org_cam.w * h_screen.w / h_screen.z;
    q.ra = k * a.w / q.wa;
    q.rb = k * b.w / q.wb;
    const float2 d = q.b - q.a;
    q.steep = abs(d.y) > abs(d.x);
    const float major = q.steep ? d.y : d.x;
    q.slope = abs(major) > 1e-5f ? (q.steep ? d.x : d.y) / major : 0.0f;
    q.inv_len = abs(major) > 1e-5f ? 1.0f / major : 0.0f;
    q.reach = max(q.ra, q.rb) * 1.4143f + 1.0f;
    return true;
}

// Along the minor axis at major pixel m: the strand's middle and its half reach.
void hair_line(HairSeg q, float m0, float m1, out float mid, out float t, out float along) {
    const float a = q.steep ? q.a.y : q.a.x, b = q.steep ? q.b.y : q.b.x;
    const float lo = max(min(a, b), m0), hi = min(max(a, b), m1);
    along = max(hi - lo, 0.0f);
    const float c = 0.5f * (lo + hi);
    t = saturate((c - a) * q.inv_len);
    mid = (q.steep ? q.a.x : q.a.y) + (c - a) * q.slope;
}

float hair_half(HairSeg q, float t) {
    // Across the MINOR axis a strand of half width r reaches r sqrt(1 + slope^2).
    return lerp(q.ra, q.rb, t) * sqrt(1.0f + q.slope * q.slope);
}

// The minor pixels to visit at major pixel m.
void hair_span(HairSeg q, int m, out int n0, out int n1, out float along) {
    float mid, t;
    hair_line(q, float(m), float(m) + 1.0f, mid, t, along);
    const float r = max(hair_half(q, t) + 0.5f * abs(q.slope) * along, 0.5f);
    n0 = int(floor(mid - r));
    n1 = along > 0.0f ? int(floor(mid + r)) : n0 - 1;
}

// How much of the pixel it covers, and where along the segment that is.
float hair_cover(HairSeg q, int2 px, out float t) {
    float mid, along;
    const float m = float(q.steep ? px.y : px.x), n = float(q.steep ? px.x : px.y);
    hair_line(q, m, m + 1.0f, mid, t, along);
    if (along <= 0.0f) return 0.0f;
    const float h = hair_half(q, t);
    // A box as wide as the strand, or a pixel if it is thinner, holding the
    // strand's own area.
    const float r = max(h + 0.5f * abs(q.slope) * along, 0.5f);
    const float over = min(mid + r, n + 1.0f) - max(mid - r, n);
    return saturate(over) * along * (h / r);
}

float hair_depth(HairSeg q, float t) {
    // Straight in 1 / w on the screen.
    return 1.0f / lerp(1.0f / q.wa, 1.0f / q.wb, t);
}

float hair_ndc_z(float w) {
    const float n = h_depth.z, f = h_depth.w;
    return saturate(f / (f - n) - n * f / ((f - n) * w));
}

#endif
