// The push button (to GND, with the pin's pull-up), the same on every box (beamLED, LaserBoks;
// this file is the same in both): the box says what each kind of press does.
//   press:  a short press (it waits DOUBLE_MS to see whether a second one follows)
//   twice:  a second short press within DOUBLE_MS of the first
//   hold:   held LONG_PRESS_MS (a short press just before it counts for nothing)
// Held at power-on is the box's config mode (buttonBegin says so); that hold is no long press:
// presses count only once the button has been up.
#pragma once
#include <stdint.h>

struct ButtonActions {
    void (*press)();
    void (*twice)();
    void (*hold)();
};

constexpr uint32_t LONG_PRESS_MS = 700;
constexpr uint32_t DOUBLE_MS = 400;

bool buttonBegin(int pin);                // sets the pin up; true when the button is held now
void buttonPoll(const ButtonActions& a);  // from loop(), often
