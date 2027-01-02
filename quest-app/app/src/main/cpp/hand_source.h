#pragma once
// Distinguish a tracked controller on the desk from the one in the hand.
// Use independent timers so changing hands never interrupts the other ray.
struct HandSource {
    bool parked = false;
    double apartSince = -1, lastPalm = -1;
    bool controller(bool valid, bool mixed, bool touched, bool tracked,
                    float distanceSquared, double now) {
        if (!mixed || !valid || touched) {
            *this = {};
            return valid;
        }
        if (tracked) lastPalm = now;
        if (tracked && distanceSquared > .22f*.22f) {
            if (apartSince < 0) apartSince = now;
            if (now - apartSince >= 150) parked = true;
        } else {
            apartSince = -1;
            if ((tracked && distanceSquared < .13f*.13f) ||
                (!tracked && now - lastPalm > 350)) parked = false;
        }
        return !parked;
    }
};
