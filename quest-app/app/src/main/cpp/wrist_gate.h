#pragma once
// The same side must remain visible for the whole dwell. Once acquired,
// accept a wider cone and short gaps without moving the panel to the other arm.
struct WristGate {
    int side=-1, candidate=-1;
    double since=0, seen=0, last=0;
    static bool matches(bool held, float distance, float centered, float facing, float up) {
        return distance>(held?.16f:.23f) && distance<(held?.88f:.72f) &&
            centered>(held?.69f:.87f) && facing>(held?.28f:.63f) && up>(held?-.15f:.12f);
    }
    int step(double ms, int best, bool enabled) {
        if (!enabled || (last && ms-last>500)) { candidate=side=-1; }
        last=ms;
        if (!enabled) return -1;
        if (side>=0) {
            if(best==side) seen=ms;
            if(ms-seen>260) candidate=side=-1;
        } else if(best!=candidate) {
            candidate=best; since=ms;
        } else if(best>=0 && ms-since>=220) {
            side=best; seen=ms;
        }
        return side;
    }
};
