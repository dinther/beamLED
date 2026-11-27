#include "button.h"

#include <Arduino.h>

static int pin = -1;

bool buttonBegin(int p) {
    pin = p;
    pinMode(pin, INPUT_PULLUP);
    delay(20);  // let the pull-up settle
    return digitalRead(pin) == LOW;
}

void buttonPoll(const ButtonActions& a) {
    if (pin < 0) return;
    static bool down = false, longDone = false;
    static uint32_t changedAt = 0, downAt = 0, shortAt = 0;
    static bool shortWaiting = false;
    const bool now = digitalRead(pin) == LOW;
    const uint32_t t = millis();
    static bool armed = false;  // a press only counts once the button was up: holding it at
    if (!armed) {               // power-on (config mode) is not a long press
        armed = !now;
        return;
    }
    if (now != down && t - changedAt > 30) {  // debounce
        changedAt = t;
        down = now;
        if (down) {
            downAt = t;
            longDone = false;
        } else if (!longDone) {  // a short press
            if (shortWaiting && t - shortAt <= DOUBLE_MS) {  // the second one: double press
                shortWaiting = false;
                if (a.twice) a.twice();
            } else {
                shortWaiting = true;
                shortAt = t;
            }
        }
    }
    if (shortWaiting && !down && t - shortAt > DOUBLE_MS) {  // no second press came: a single one
        shortWaiting = false;
        if (a.press) a.press();
    }
    if (down && !longDone && t - downAt >= LONG_PRESS_MS) {
        longDone = true;
        shortWaiting = false;  // short then long: just the long press
        if (a.hold) a.hold();
    }
}
