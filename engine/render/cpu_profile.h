// ---------------------------------------------------------------------------
// Where the CPU's frame goes, for the F2 readout (game/scripts/profile.lua).
//
// LAPS, not scopes: the window loop and Renderer::render call lap("name")
// at the end of each stretch of work, and the time since the previous lap
// goes to that name. Nothing has to be nested or closed, so a section is one
// line wherever the loop already has a seam, and every microsecond of the
// frame lands in some section -- the readout's sections add up to the frame.
//
// Off by default and one branch when off. The numbers are published as a
// WINDOW of about half a second (the mean and the worst single frame of each
// section over it), which is what a readout a person reads wants: a per-frame
// number flickers too fast to read, and an exponential average hides the
// spikes that are usually the thing being looked for.
// ---------------------------------------------------------------------------
#ifndef ENGINE_RENDER_CPU_PROFILE_H
#define ENGINE_RENDER_CPU_PROFILE_H

#include <windows.h>

#include <string>
#include <vector>

namespace engine {

class CpuProfile {
public:
    struct Row {
        std::string name;
        double ms = 0.0;       // mean a frame over the window
        double max_ms = 0.0;   // the worst single frame's
    };

    void set_enabled(bool on) {
        if (on == on_) return;
        on_ = on;
        acc_.clear();
        frames_ = 0;
        window_ms_ = 0.0;
        frame_max_ = 0.0;
        have_start_ = false;
        published_ = false;
    }
    bool enabled() const { return on_; }

    // The top of a frame. Closes the last one: its wall time and its laps.
    void frame_start() {
        if (!on_) return;
        const LONGLONG now = ticks();
        if (have_start_) {
            // Whatever the last frame did after its last lap is still its own.
            add(tail_name_, double(now - last_) * ms_per_tick());
            const double f = double(now - start_) * ms_per_tick();
            last_rows_.clear();
            last_frame_ms_ = f;
            for (size_t i = 0; i < acc_.size(); ++i) {
                Acc& a = acc_[i];
                if (a.frame > 0.0) last_rows_.push_back(Row{a.name, a.frame, a.frame});
                a.max = a.frame > a.max ? a.frame : a.max;
                a.sum += a.frame;
                a.frame = 0.0;
            }
            ++frames_;
            window_ms_ += f;
            if (f > frame_max_) frame_max_ = f;
            if (window_ms_ >= 500.0) publish();
        }
        start_ = last_ = now;
        have_start_ = true;
    }

    // The time since the previous lap (or the frame's start) is `name`'s.
    void lap(const char* name) {
        if (!on_ || !have_start_) return;
        const LONGLONG now = ticks();
        add(name, double(now - last_) * ms_per_tick());
        last_ = now;
    }

    // The last window. `published()` is false until one has closed.
    bool published() const { return published_; }
    const std::vector<Row>& rows() const { return rows_; }
    double frame_ms() const { return pub_frame_ms_; }
    double frame_max_ms() const { return pub_frame_max_; }
    double fps() const { return pub_frame_ms_ > 0.0 ? 1000.0 / pub_frame_ms_ : 0.0; }
    // The frame frame_start() just closed, section by section: what a spike
    // was spent on, which a window's mean and max cannot say.
    const std::vector<Row>& last_frame() const { return last_rows_; }
    double last_frame_ms() const { return last_frame_ms_; }

private:
    struct Acc {
        std::string name;
        double frame = 0.0, sum = 0.0, max = 0.0;
    };

    static LONGLONG ticks() {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return t.QuadPart;
    }
    static double ms_per_tick() {
        static const double k = [] {
            LARGE_INTEGER f;
            QueryPerformanceFrequency(&f);
            return 1000.0 / double(f.QuadPart);
        }();
        return k;
    }
    void add(const char* name, double ms) {
        for (size_t i = 0; i < acc_.size(); ++i)
            if (acc_[i].name == name) { acc_[i].frame += ms; return; }
        Acc a;
        a.name = name;
        a.frame = ms;
        acc_.push_back(a);
    }
    void publish() {
        rows_.clear();
        const double n = frames_ ? double(frames_) : 1.0;
        for (size_t i = 0; i < acc_.size(); ++i) {
            Row r;
            r.name = acc_[i].name;
            r.ms = acc_[i].sum / n;
            r.max_ms = acc_[i].max;
            rows_.push_back(r);
            acc_[i].sum = acc_[i].max = 0.0;
        }
        pub_frame_ms_ = window_ms_ / n;
        pub_frame_max_ = frame_max_;
        frames_ = 0;
        window_ms_ = 0.0;
        frame_max_ = 0.0;
        published_ = true;
    }

    bool on_ = false, have_start_ = false, published_ = false;
    LONGLONG start_ = 0, last_ = 0;
    const char* tail_name_ = "other (window loop)";
    std::vector<Acc> acc_;
    unsigned frames_ = 0;
    double window_ms_ = 0.0, frame_max_ = 0.0;
    std::vector<Row> rows_;
    double pub_frame_ms_ = 0.0, pub_frame_max_ = 0.0;
    std::vector<Row> last_rows_;
    double last_frame_ms_ = 0.0;
};

// One for the process: the window loop and the renderer both lap it.
inline CpuProfile& cpu_profile() {
    static CpuProfile p;
    return p;
}

}  // namespace engine

#endif  // ENGINE_RENDER_CPU_PROFILE_H
