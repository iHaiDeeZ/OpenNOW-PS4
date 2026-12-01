// SPDX-License-Identifier: GPL-3.0-or-later
// PS4 USB keyboard (libSceKeyboard), USB mouse (libSceMouse) and the system text keyboard
// (libSceImeDialog). Everything is polled from the screen thread; each module is loaded first
// and left alone if it can't load (a call into an unloaded module ends the app).
#pragma once
#include <cstddef>
#include <cstdint>

namespace opennow::ps4hid {
// One key going down or up. vk/scan are Windows virtual-key and set-1 scan codes (what the
// stream's input channel carries); ch is the printable US-layout character for a key going down
// (0 for none); hid is the USB usage, used for menu navigation.
struct KeyEvent { std::uint16_t vk=0, scan=0, hid=0; bool down=false; char ch=0; };
// Mouse buttons use the stream's numbering: 1 left, 2 middle, 3 right, 4 back, 5 forward.
struct MouseFrame {
    int dx=0, dy=0, wheel=0;           // motion and wheel notches since the last call
    unsigned pressed=0, released=0;    // bit (1<<button) for each press / release since the last call
    bool connected=false;
};
enum class Ime { idle, running, done, cancelled };

void open(int userId) noexcept;                       // once a user is known; safe to call again
unsigned keys(KeyEvent* out, unsigned capacity) noexcept;
std::uint8_t modifiers() noexcept;                    // input_queue.hpp modifierShift/Ctrl/Alt bits
MouseFrame mouse() noexcept;
bool keyboardConnected() noexcept;
bool mouseConnected() noexcept;
// The PS4's own keyboard dialog. search=true labels its enter key "Search".
bool imeOpen(const char16_t* title, const char* initial, bool search) noexcept;
Ime imePoll(char* out, std::size_t capacity) noexcept; // done: ASCII text in out (others dropped)
bool imeActive() noexcept;
}
