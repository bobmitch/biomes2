#include "engine/ui/ui.h"
#include "engine/ui/ui_render_d3d12.h"

#include <RmlUi/Core.h>
#include <RmlUi/Lua.h>
#include <RmlUi/Lua/IncludeLua.h>
#include <RmlUi_Platform_Win32.h>

#include <cstdio>

namespace engine {
namespace ui {

namespace {

const char* kLogPath = "build/ui_log.txt";
const char* kMainScript = "game/scripts/main.lua";

// The Win32 system interface (time, cursors, clipboard), logging to a file:
// the engine is a GUI-subsystem binary with no console, and a script error
// that only reached OutputDebugString would be invisible.
class System : public SystemInterface_Win32 {
public:
    System() { log_ = std::fopen(kLogPath, "w"); }
    ~System() override {
        if (log_) std::fclose(log_);
    }
    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override {
        const char* tag = type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT ? "ERROR"
                          : type == Rml::Log::LT_WARNING                            ? "warn "
                                                                                    : "info ";
        if (log_) {
            std::fprintf(log_, "%s %s\n", tag, message.c_str());
            std::fflush(log_);
        }
        OutputDebugStringA((message + "\n").c_str());
        return true;   // never break into a debugger over a script error
    }

private:
    FILE* log_ = nullptr;
};

int traceback(lua_State* s) {
    luaL_traceback(s, s, lua_tostring(s, 1), 1);
    return 1;
}

// Call game.<fn>(args...) -- the arguments already pushed -- with a traceback
// on error. Leaves `nres` results on success, nothing on failure.
bool call_game(lua_State* L, const char* fn, int nargs, int nres) {
    const int base = lua_gettop(L) - nargs + 1;   // the first argument
    lua_pushcfunction(L, traceback);
    lua_getglobal(L, "game");
    if (!lua_istable(L, -1)) {
        lua_settop(L, base - 1);
        return false;
    }
    lua_getfield(L, -1, fn);
    lua_remove(L, -2);
    if (!lua_isfunction(L, -1)) {
        lua_settop(L, base - 1);
        return false;
    }
    lua_insert(L, base);   // fn, args..., handler
    lua_insert(L, base);   // handler, fn, args...
    const int rc = lua_pcall(L, nargs, nres, base);
    lua_remove(L, base);
    if (rc != LUA_OK) {
        Rml::Log::Message(Rml::Log::LT_ERROR, "game.%s: %s", fn, lua_tostring(L, -1));
        lua_pop(L, 1);
        return false;
    }
    return true;
}

}  // namespace

struct Ui::Impl {
    System system;
    RenderD3D12 render;
    TextInputMethodEditor_Win32 ime;
    lua_State* L = nullptr;
    bool rml_up = false;
    HWND hwnd = nullptr;
};

Ui::Ui() = default;
Ui::~Ui() { shutdown(); }

bool Ui::init(HWND hwnd, ID3D12Device* device, UINT width, UINT height, Host* host, std::string& error) {
    impl_.reset(new Impl());
    host_ = host;
    hwnd_ = hwnd;
    device_ = device;
    width_ = width;
    height_ = height;
    impl_->hwnd = hwnd;
    impl_->system.SetWindow(hwnd);
    if (!impl_->render.init(device, DXGI_FORMAT_R8G8B8A8_UNORM, error)) {
        Rml::Log::Message(Rml::Log::LT_ERROR, "%s", error.c_str());
        impl_->system.LogMessage(Rml::Log::LT_ERROR, error);
        impl_.reset();
        return false;
    }
    if (host_ && host_->image) impl_->render.set_image_source(host_->image);
    Rml::SetSystemInterface(&impl_->system);
    Rml::SetRenderInterface(&impl_->render);
    Rml::SetTextInputHandler(&impl_->ime);
    if (!Rml::Initialise()) {
        error = "Rml::Initialise failed";
        impl_->render.shutdown();
        impl_.reset();
        return false;
    }
    impl_->rml_up = true;

    // Our own state, so its lifetime is ours: closed after Rml::Shutdown.
    impl_->L = luaL_newstate();
    luaL_openlibs(impl_->L);
    Rml::Lua::Initialise(impl_->L);
    open_engine_module(impl_->L, host_);

    context_ = Rml::CreateContext("main", Rml::Vector2i(int(width), int(height)));
    if (!context_) {
        error = "Rml::CreateContext failed";
        shutdown();
        return false;
    }
    // Documents are authored in dp for 1080 lines.
    context_->SetDensityIndependentPixelRatio(Rml::Math::Max(0.75f, float(height) / 1080.0f));

    if (!Rml::Lua::Interpreter::LoadFile(kMainScript)) {
        error = std::string("could not run ") + kMainScript + " (see " + kLogPath + ")";
        shutdown();
        return false;
    }
    Rml::Log::Message(Rml::Log::LT_INFO, "ui up: %ux%u, %d documents", width, height, context_->GetNumDocuments());
    return true;
}

bool Ui::reload(std::string& error) {
    if (!device_) { error = "the ui was never up"; return false; }
    // The size the CONTEXT has now, not the one init was given: the window
    // may have been resized since, and coming back at the old size would
    // put the HUD in the wrong corner until the next resize.
    if (context_) {
        const Rml::Vector2i dim = context_->GetDimensions();
        if (dim.x > 0 && dim.y > 0) { width_ = UINT(dim.x); height_ = UINT(dim.y); }
    }
    shutdown();
    // A script that no longer runs leaves the game with NO UI, which is the
    // same state a bad script at startup leaves (Esc still quits). It is
    // recoverable: fix the file and press the key again.
    return init(hwnd_, device_, width_, height_, host_, error);
}

void Ui::shutdown() {
    if (!impl_) return;
    if (impl_->rml_up) {
        Rml::Shutdown();
        impl_->rml_up = false;
    }
    context_ = nullptr;
    if (impl_->L) {
        lua_close(impl_->L);
        impl_->L = nullptr;
    }
    impl_->render.shutdown();
    impl_.reset();
}

bool Ui::modal() const { return host_ && host_->paused && host_->paused(); }

bool Ui::typing() const {
    Rml::Element* e = context_ ? context_->GetFocusElement() : nullptr;
    return e && e->GetTagName() == "input" && e->GetAttribute<Rml::String>("type", "text") == "text" &&
           e->IsVisible(true);
}

bool Ui::centre_of(const char* id, float& x, float& y) const {
    for (int k = 0; context_ && k < context_->GetNumDocuments(); ++k) {
        Rml::ElementDocument* d = context_->GetDocument(k);
        Rml::Element* e = d && d->IsVisible() ? d->GetElementById(id) : nullptr;
        if (!e) continue;
        const Rml::Vector2f at = e->GetAbsoluteOffset(Rml::BoxArea::Border), size = e->GetBox().GetSize(Rml::BoxArea::Border);
        x = at.x + 0.5f * size.x;
        y = at.y + 0.5f * size.y;
        return true;
    }
    return false;
}

bool Ui::call_on_key(const char* name) {
    if (!impl_ || !impl_->L) return false;
    lua_pushstring(impl_->L, name);
    if (!call_game(impl_->L, "on_key", 1, 1)) return false;
    const bool consumed = lua_toboolean(impl_->L, -1) != 0;
    lua_pop(impl_->L, 1);
    return consumed;
}

bool Ui::on_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, bool mouse_captured) {
    if (!context_) return false;

    // The keys the script owns, whatever else is going on -- unless they are
    // letters and digits being typed.
    const bool text = typing();
    // A key the script acted on is spent until it is let go: held, its repeats
    // went on to the window, where E used the station it had just left and
    // Escape, its menu closed, freed the mouse and then quit the game.
    if (msg == WM_KEYDOWN) {
        const bool repeat = (lp & (1 << 30)) != 0;
        if (!repeat) spent_key_ = 0;
        else if (wp == spent_key_) return true;
    }
    if (msg == WM_KEYDOWN && (!text || wp == VK_ESCAPE)) {
        // Tab, J, M and 1-8 too: the inventory, the journal, the map and the
        // hotbar are the script's.
        static const char* kDigits[9] = {"1", "2", "3", "4", "5", "6", "7", "8", "9"};
        const char* name = wp == VK_ESCAPE ? "escape" : wp == VK_F1 ? "f1" : wp == VK_F2 ? "f2"
                         : wp == VK_OEM_3 ? "grave"
                         : wp == VK_TAB ? "tab" : wp == 'J' ? "j" : wp == 'E' ? "e"
                         // M is the map (ADR-016); Shift + M stays the
                         // window's wireframe toggle and never reaches here.
                         : (wp == 'M' && !(GetKeyState(VK_SHIFT) & 0x8000)) ? "m"
                         // The minimap's zoom (ADR-016 phase 3).
                         : wp == VK_ADD ? "kp_plus" : wp == VK_SUBTRACT ? "kp_minus"
                         : (wp >= '1' && wp <= '9') ? kDigits[wp - '1'] : nullptr;
        if (name && !(lp & (1 << 30)) && call_on_key(name)) {   // not on auto-repeat
            spent_key_ = wp;
            return true;
        }
    }

    // The right and middle buttons reach the script the same way the keys
    // do, and for the same reason: with the hammer out right mouse is the
    // build menu, which is a document. They arrive here whether or not the
    // mouse is captured -- the capture check below is about RmlUi's own
    // pointer, and a captured player right-clicking is exactly the case
    // this exists for. Behind the pause menu they are the menu's, as the
    // keys are, so the script never sees them there.
    if ((msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN) && !modal()) {
        if (call_on_key(msg == WM_RBUTTONDOWN ? "rmb" : "mmb")) return true;
    }

    const bool is_mouse = msg == WM_MOUSEMOVE || msg == WM_MOUSEWHEEL || msg == WM_MOUSELEAVE ||
                          (msg >= WM_LBUTTONDOWN && msg <= WM_MBUTTONDBLCLK);
    const bool is_key = msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_CHAR ||
                        (msg >= WM_IME_STARTCOMPOSITION && msg <= WM_IME_KEYLAST) ||
                        msg == WM_IME_CHAR || msg == WM_IME_REQUEST;
    if (!is_mouse && !is_key) return false;

    const bool paused = modal();
    if (is_key) {
        if (!paused && !text) return false;
        RmlWin32::WindowProcedure(context_, impl_->ime, hwnd, msg, wp, lp);
        return true;   // nothing reaches the game behind a menu
    }

    if (mouse_captured) return false;
    // The swapchain can be smaller than the window (borderless at a lower
    // resolution, stretched), so window pixels are scaled to the context's.
    if (msg != WM_MOUSEWHEEL && msg != WM_MOUSELEAVE) {
        RECT cr;
        GetClientRect(hwnd, &cr);
        const Rml::Vector2i dim = context_->GetDimensions();
        const int cw = cr.right - cr.left, ch = cr.bottom - cr.top;
        if (cw > 0 && ch > 0 && (cw != dim.x || ch != dim.y)) {
            const int x = int(short(LOWORD(lp))) * dim.x / cw;
            const int y = int(short(HIWORD(lp))) * dim.y / ch;
            lp = MAKELPARAM(WORD(short(x)), WORD(short(y)));
        }
    }
    // "Propagating" is RmlUi's "the mouse is over no element": a click on
    // no element is the game's (it captures the mouse).
    // For a press, what it was over BEFORE its handler ran: a right click on a
    // slot redraws the slot, the element under the mouse is gone, and the
    // click read as one on no element -- it took the mouse and shut the bag.
    const bool press = msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN;
    const bool over = press && context_->IsMouseInteracting();
    const bool propagating = RmlWin32::WindowProcedure(context_, impl_->ime, hwnd, msg, wp, lp);
    return paused || over || !propagating;
}

bool Ui::run(const std::string& code) {
    if (!context_ || code.empty()) return false;
    const bool ok = Rml::Lua::Interpreter::DoString(code, "--ui");
    context_->Update();
    return ok;
}

void Ui::update(float dt) {
    if (!context_) return;
    lua_pushnumber(impl_->L, dt);
    call_game(impl_->L, "on_update", 1, 0);
    context_->Update();
}

void Ui::draw(ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE rtv, UINT width, UINT height) {
    if (!context_) return;
    const Rml::Vector2i dim = context_->GetDimensions();
    if (dim.x != int(width) || dim.y != int(height)) {
        context_->SetDimensions(Rml::Vector2i(int(width), int(height)));
        context_->SetDensityIndependentPixelRatio(Rml::Math::Max(0.75f, float(height) / 1080.0f));
        context_->Update();
    }
    impl_->render.begin_frame(cmd, rtv, width, height);
    context_->Render();
    impl_->render.end_frame();
}

}  // namespace ui
}  // namespace engine
