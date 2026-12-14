// MIDI Out at the speed of a MIDI cable.
//
// The machine's UART sends a byte every 320 us (31250 baud, 10 bits), but the emulation runs in
// slices (one audio buffer at a time) and, while it loads from disk, faster than real time. Handing
// its bytes to the MIDI port as they come - a whole SysEx message at once when its F7 arrives - sent
// them in bursts far faster than a MIDI cable: interfaces and receivers lost data, and programs on
// the other end of a virtual cable got dumps much faster than from the machine.
// Here the bytes go into a queue and a thread sends them at most at the cable's rate, as they become
// due: channel and system messages whole, SysEx in small pieces (the MIDI APIs take the continuation
// of a SysEx message without its F0: see the RtMidi changes).
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

class MidiPacer {
public:
    // send: hands a message (or a piece of a SysEx message) to the port
    explicit MidiPacer(std::function<void(std::vector<unsigned char> &)> send_) : send(std::move(send_)) {
        th = std::thread([this] { run(); });
    }
    ~MidiPacer() {
        { std::lock_guard<std::mutex> g(mx); quit = true; }
        cv.notify_all();
        th.join();
    }
    void push(uint8_t b) {
        { std::lock_guard<std::mutex> g(mx); q.push_back(b); }
        cv.notify_one();
    }
    void clear() { std::lock_guard<std::mutex> g(mx); q.clear(); }
    size_t queued() { std::lock_guard<std::mutex> g(mx); return q.size(); }

private:
    using clock = std::chrono::steady_clock;
    static constexpr double BYTE_S = 10.0 / 31250.0;     // one byte on the cable
    std::function<void(std::vector<unsigned char> &)> send;
    std::thread th;
    std::mutex mx;
    std::condition_variable cv;
    std::deque<uint8_t> q;
    bool quit = false;
    // the message being assembled (in the thread only)
    std::vector<unsigned char> msg;
    int need = 0;                                         // data bytes still expected; -1 = inside SysEx

    void run() {
        clock::time_point next = clock::now();            // when the cable is free again
        std::vector<unsigned char> sx;                    // SysEx bytes due, not yet sent
        for (;;) {
            uint8_t b;
            {
                std::unique_lock<std::mutex> g(mx);
                if (q.empty() && !sx.empty()) {           // nothing more yet: send the SysEx piece now
                    g.unlock(); flush_sx(sx); continue;
                }
                cv.wait(g, [&] { return quit || !q.empty(); });
                if (quit) return;
                b = q.front(); q.pop_front();
            }
            // the cable's rate: wait until this byte's turn (never catching up in a burst after a pause)
            const clock::time_point now = clock::now();
            if (next < now) next = now;
            else if (next - now > std::chrono::microseconds(1500)) {
                flush_sx(sx);                             // (what is due goes out before waiting)
                std::this_thread::sleep_until(next - std::chrono::microseconds(500));
            }
            next += std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(BYTE_S));
            byte(b, sx);
            if (sx.size() >= 32) flush_sx(sx);
        }
    }
    void flush_sx(std::vector<unsigned char> &sx) {
        if (sx.empty()) return;
        send(sx); sx.clear();
    }
    void out(std::vector<unsigned char> m) { send(m); }
    void byte(uint8_t b, std::vector<unsigned char> &sx) {
        if (b >= 0xf8) { flush_sx(sx); out({ b }); return; }           // realtime: at once, also inside SysEx
        if (need == -1) {                                               // inside SysEx
            if ((b & 0x80) && b != 0xf7) { sx.push_back(0xf7); flush_sx(sx); need = 0; }   // ended by a status
            else {
                sx.push_back(b);
                if (b == 0xf7) { flush_sx(sx); need = 0; }
                return;
            }
        }
        if (b & 0x80) {
            if (b == 0xf0) { flush_sx(sx); sx.assign(1, b); need = -1; msg.clear(); return; }
            msg.assign(1, b);
            const int hi4 = b & 0xf0;
            need = (hi4 == 0xc0 || hi4 == 0xd0 || b == 0xf1 || b == 0xf3) ? 1 : (b == 0xf2 || hi4 < 0xf0) ? 2 : 0;
            if (need == 0) { out(msg); msg.clear(); }
            return;
        }
        if (msg.empty()) return;                                        // data byte without a status
        msg.push_back(b);
        if ((int)msg.size() == need + 1) {
            out(msg);
            const uint8_t st = msg[0];
            if (st < 0xf0) msg.assign(1, st); else msg.clear();         // running status
        }
    }
};
