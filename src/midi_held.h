// The notes and the sustain pedals held down by what has come into MIDI In.
//
// A save state (a slot of the app, a project of the plug-in) keeps the notes that were sounding when it
// was made, but the key that holds them is long gone when it is loaded: nothing would ever release them.
// So the machine remembers what is held, the state carries it, and loading a state releases it. (The OS
// ignores All Notes Off, controller 123: each note needs its own note off.)
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
#include "state_io.h"

class MidiHeld {
public:
    void clear() { memset(note, 0, sizeof note); pedal = 0; status = 0; got = 0; }
    // every byte that goes into MIDI In
    void byte(uint8_t b) {
        if (b >= 0xf8) return;                                // real time bytes come anywhere
        if (b & 0x80) { status = b < 0xf0 ? b : 0; got = 0; return; }
        if (!status) return;
        const int kind = status & 0xf0, ch = status & 15;
        if (kind == 0xc0 || kind == 0xd0) return;             // one data byte
        if (!got) { first = b; got = 1; return; }
        got = 0;                                              // (running status: the next pair)
        const uint8_t bit = (uint8_t)(1 << (first & 7));
        if (kind == 0x90 && b) note[ch][first >> 3] |= bit;
        else if (kind == 0x90 || kind == 0x80) note[ch][first >> 3] &= (uint8_t)~bit;
        else if (kind == 0xb0 && first == 64) { if (b >= 64) pedal |= (uint16_t)(1 << ch); else pedal &= (uint16_t)~(1 << ch); }
    }
    // the MIDI messages that release everything; nothing is held afterwards
    std::vector<uint8_t> release() {
        std::vector<uint8_t> r;
        for (int ch = 0; ch < 16; ch++) {
            if (pedal & (1 << ch)) for (int b : { 0xb0 | ch, 64, 0 }) r.push_back((uint8_t)b);
            bool on = false;
            for (int n = 0; n < 128; n++) {
                if (!(note[ch][n >> 3] & (1 << (n & 7)))) continue;
                if (!on) { r.push_back((uint8_t)(0x80 | ch)); on = true; }
                r.push_back((uint8_t)n); r.push_back(64);
            }
        }
        clear();
        return r;
    }
    // a state made before this list was kept: every note of every channel, in case one is held
    void assume_all() { memset(note, 0xff, sizeof note); pedal = 0xffff; }
    void snap(StateIO &s) { s(note, pedal, status, first, got); }

private:
    uint8_t note[16][16] = {};
    uint16_t pedal = 0;
    uint8_t status = 0, first = 0, got = 0;
};
