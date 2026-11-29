#pragma once
#include "core/runtime.hpp"
#include <string>
#include <vector>
namespace toolsUi {
// Optional layouts of a panel, listed as the game's radio rows in its ⋯ menu
// (the current one marked; a click on another one applies it), e.g. the
// notebook's full and compact versions.
struct Layout {std::string label,help;};
struct Layouts {std::vector<Layout> choices;int (*current)()=nullptr;bool (*choose)(int)=nullptr;};
// Registered once at installation; visibility is changed only by an explicit UI action.
// button (optional): whether the tool has its top-bar button, read at each
// refresh of the bar, so an option adds or removes it (always there without).
void Register(const char* key, const char* title, int icon, bool (*visible)(), bool (*toggle)(), Layouts layouts = {},
    bool (*button)() = nullptr);
bool ChooseLayout(const char* key, int layout);
struct Shortcut {std::string key,title;int icon=0;};
// The top-bar buttons, in registration order: the tools whose button is on.
std::vector<Shortcut> Shortcuts();
bool Visible(const char* key);
bool Toggle(const char* key);
// The panel's native window while it is built (between its AttachHeader and
// DetachHeader), null otherwise: its place and size go with the game's
// layouts (preset-windows.cpp).
managed::Obj Window(const char* key);
// Every panel's header (the soul panel's too) as its « Réduire les titres des
// modules » setting is now, after the settings themselves changed.
void ApplyHeaderSizes();
void AttachHeader(const char* key, managed::Obj window);
void DetachHeader(const char* key);
// A scrolling body inside a mod window. A resizable window keeps no size caps:
// the scroll view fills whatever height the user gives the window.
managed::Obj ScrollBody(managed::Obj window, managed::Obj root, bool resizable = false);
void Install();
// False until Install completed: AttachHeader and ScrollBody throw, so a panel
// refuses to install without it. The registry (Register, Shortcuts, Visible,
// Toggle, ChooseLayout, Window) holds no native contract and works either way.
bool Available();
void Tick();
void Restore();
bool CleanupPending();
}
