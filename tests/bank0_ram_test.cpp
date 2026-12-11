// Build: g++ -std=c++17 -O2 -Isrc tests/bank0_ram_test.cpp <build>/libeps16core.a <build>/libmusashi.a -lpthread
// Run:   ./bank0_ram_test <roms folder> <OS disk image> <instrument disk image>
// Memory-mod check: 2 MB of RAM as OTIS bank 0 (CPU $400000-$5FFFFF).
//  1) CPU write / read over all of bank 0, and OTIS fetching the same words with BS = 0
//  2) the stock OS boots and loads an instrument with the RAM fitted (into bank 1, as usual)
//  3) the instrument is moved into bank 0 (pointers relocated by -$200000) and played: the OS's
//     voice code clears BS for addresses under $600000, so it must sound the same
#include "eps16.h"
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
static double rms(const std::vector<float> &a) { double s = 0; for (float v : a) s += v * v; return a.empty() ? 0 : sqrt(s / a.size()); }
int main(int argc, char **argv) {
    const char *roms = argv[1], *os = argv[2], *inst = argv[3];
    setenv("EPS_KBD", "1", 1);           // (the keyboard model: its own keys play the instrument)
    Eps16 m;
    if (!m.load_rom_dir(roms)) { printf("no ROM\n"); return 1; }
    m.set_bank0_ram(true);
    m.reset();
    // 1) memory test
    int bad = 0;
    for (uint32_t a = 0x400000; a < 0x600000; a += 2) m.write(a, (uint16_t)((a >> 1) * 2654435761u >> 16), 2);
    for (uint32_t a = 0x400000; a < 0x600000; a += 2) {
        uint16_t want = (uint16_t)((a >> 1) * 2654435761u >> 16);
        if (m.read(a, 2) != want || m.otis.read_sample_fn(m.otis.read_sample_ctx, 0, (a - 0x400000) >> 1) != want) bad++;
    }
    m.write(0x400001, 0x5a, 1); m.write(0x400000, 0xa5, 1);
    if (m.read(0x400000, 2) != 0xa55a) bad++;
    printf("1) bank 0 RAM test: %s (%d errors, 2 MB)\n", bad ? "FAIL" : "OK", bad);
    std::fill(m.wave0.begin(), m.wave0.end(), 0);
    m.reset();
    // 2) boot and load
    m.insert_disk(os);
    double t = 0, step = 0.01;
    auto run_to = [&](double until) { for (; t < until; t += step) m.run((int64_t)(m.cpu_clock * step)); };
    auto press = [&](int code) { m.panel.button(code, true); run_to(t + 0.1); m.panel.button(code, false); run_to(t + 0.9); };
    run_to(8); m.eject_disk(); m.insert_disk(inst); run_to(10);
    std::vector<uint8_t> before = m.ram;    // (OS RAM before the load: the OS code holds constants that are not pointers)
    press(26); press(35); press(2); run_to(18); press(2); run_to(20);
    printf("2) display after loading: |%s|\n", m.panel.text().c_str());
    auto play = [&](const char *what) {
        m.audio.clear(); m.panel.key(40, 110, true); run_to(t + 0.8);
        double r = rms(m.audio); m.panel.key(40, 0, false); run_to(t + 1.5);
        printf("   note from %s: rms %.4f (%zu samples)\n", what, r, m.audio.size()); return r;
    };
    double r1 = play("bank 1 (stock)");
    // 3) move into bank 0
    int rel = 0;
    auto reloc = [&](uint8_t *p, size_t n, const uint8_t *ref = nullptr) {
        for (size_t i = 0; i + 3 < n; i += 2) {
            if (ref && i >= 0x2000 && !memcmp(p + i, ref + i, 4)) continue;   // (unchanged by the load, outside the system variables)
            uint32_t v = (uint32_t)p[i] << 24 | p[i + 1] << 16 | p[i + 2] << 8 | p[i + 3];
            if (v >= 0x600000 && v <= 0x800000) { v -= 0x200000; p[i] = v >> 24; p[i + 1] = v >> 16; p[i + 2] = v >> 8; p[i + 3] = v; rel++; }
        }
    };
    std::vector<uint8_t> be(m.wave.size() * 2);
    for (size_t i = 0; i < m.wave.size(); i++) { be[2 * i] = m.wave[i] >> 8; be[2 * i + 1] = (uint8_t)m.wave[i]; }
    reloc(be.data(), be.size());
    for (size_t i = 0; i < m.wave.size() && i < m.wave0.size(); i++) m.wave0[i] = (uint16_t)(be[2 * i] << 8 | be[2 * i + 1]);
    reloc(m.ram.data(), m.ram.size(), before.data());
    std::fill(m.wave.begin(), m.wave.end(), 0);
    printf("3) moved to bank 0 (%d pointers relocated), bank 1 cleared\n", rel);
    double r2 = play("bank 0 (memory mod)");
    printf("   display: |%s|\n", m.panel.text().c_str());
    printf("RESULT: %s\n", !bad && r1 > 0.001 && r2 > 0.5 * r1 ? "bank 0 RAM plays" : "check");
}
