// Ensoniq EPS-16 Plus (rack): MC68000 @ 10 MHz + ES5700 GLU + ES5701 Super-GLU,
// ES5505 OTIS, ES5510 ESP, HD68440 DMAC, MC68681 DUART, WD1772 FDC, optional WD33C93 SCSI.
//
// Memory map (from the boot ROM and the main board schematic):
//   000000-07FFFF  OS DRAM (mirrored at F80000-FFFFFF); boot ROM overlaid at 0 for the reset vectors
//   200000-20001F  ES5505 OTIS (16-bit, A4-A1 = register)
//   240000-2400FF  HD68440 DMAC (ch0 = floppy, ch1 = SCSI)
//   260000-2601FF  ES5510 ESP (odd bytes, A8-A1 = host register)
//   280000-28001F  MC68681 DUART (odd bytes): A = MIDI, B = front panel
//   2C0000-2C0007  WD1772 FDC (odd bytes)
//   300000-300003  WD33C93 SCSI (optional), 340000 its DMA data port
//   600000-7FFFFF  sound memory (1M x 16 max, OTIS bank BS=1)
//   400000-5FFFFF  OTIS bank 0: the FB-2 Flash Bank (1 MB, mirrored at 500000) when installed
//   C00000-C1FFFF  boot ROM (2 x 27C512)
// DUART outputs (pins = inverted OPR): OP0 /DSEL, OP1 SSEL, OP2 SAMPEN, OP3 ESP HALT,
//   OP4 AN1, OP5 AN2, OP6 AN0, OP7 LINE/MIC.  Inputs: IP0 DSTAT, IP1 /DSKCHG, IP2 E (1.25 MHz).
#pragma once
#include "midi_held.h"
#include <cstdint>
#include <string>
#include <vector>
#include <deque>
#include <functional>
#include <mutex>
#include <atomic>
#include "duart.h"
#include "wd1772.h"
#include "hd63450.h"
#include "es5505.h"
#include "es5510.h"
#include "dac_out.h"
#include "adc_in.h"
#include "panel.h"
#include "scsi.h"
#include "flash_bank.h"

class Eps16 {
public:
    void snap(struct StateIO &s);          // save states (state_io.h)
    // Save states: the whole machine (not the ROM, not the disks: the floppy goes back in from its
    // file, the SCSI drives and the FB-2's contents stay as they are). load_state() refuses a state made with other ROMs.
    std::vector<uint8_t> save_state();
    std::vector<uint8_t> save_state_raw();                     // (the same in two steps: the copy, quick,
    static std::vector<uint8_t> pack_state(const std::vector<uint8_t> &raw);   //  and the packing, done without the machine)
    bool load_state(const std::vector<uint8_t> &data, std::string *why = nullptr);
    Eps16();
    ~Eps16();
    Eps16(const Eps16 &) = delete;
    Eps16 &operator=(const Eps16 &) = delete;
    struct m68k_state *cpu68 = nullptr;     // this machine's 68000 (musashi/m68k.h)
    bool load_rom(const std::string &even, const std::string &odd);
    bool load_rom_dir(const std::string &dir);
    void set_wave_mb(int mb);              // sound memory: 1, 2 or 4 MB
    void reset();
    void run(int64_t clocks);
    uint64_t cycles() const { return total_cycles; }
    // Fast disk access: true while the floppy, a SCSI drive or the FB-2 has been written / read in the
    // last second (of the machine's time) and the sequencer is stopped (PLAY / REC off: songs keep their
    // timing). The front ends then run the machine as fast as the computer allows, without its sound, so
    // that files load and save sooner.
    bool disk_busy() const {
        // (not while a panel button is held: the OS times its auto-repeat - scrolling through the files
        // with an arrow held - with the machine's clock, which would run too fast)
        // (nor while MIDI goes out: a SysEx dump and the handshakes with the other end keep real time)
        return total_cycles - disk_clock < (uint64_t)cpu_clock && total_cycles - midi_clock >= (uint64_t)(cpu_clock / 2)
            && !seq_running() && !panel.any_held();
    }
    bool seq_running() const {               // PLAY annunciator, or REC / ODUB without STOP
        return panel.ind3[12] != 0 || ((panel.ind3[3] || panel.ind3[14]) && !panel.ind3[11]);
    }

    bool insert_disk(const std::string &path);
    void eject_disk();

    void feed_input(const float *lr, size_t frames, double rate);
    float in_peak = 0;

    // MIDI In. Patch Select from another Ensoniq (controller 70: 0x40 left, 0x20 right) also works the
    // Patch Select input of the panel, so that the edit pages show it (OO / *O / O* / **) as with the
    // buttons; the message still reaches the OS as MIDI
    void midi_in(uint8_t b) { duart.rx_byte(0, b); held.byte(b); watch_patch_select(b); }
    MidiHeld held;                     // the notes held by MIDI In: released when a state is loaded
    uint8_t ps_status = 0, ps_ctl = 0; int ps_got = 0;
    void watch_patch_select(uint8_t b);
    std::function<void(uint8_t)> midi_out;

    double out_rate = 44100.0;
    std::vector<float> audio;              // interleaved L/R at out_rate
    bool aux_to_main[3] = { true, true, true };
    std::vector<float> audio_aux;          // 6 channels when an output is taken out of the mix
    DacOut dac;                            // the TDA1541A converters, and the step to out_rate
    bool aux_separate() const { return !aux_to_main[0] || !aux_to_main[1] || !aux_to_main[2]; }
    bool fx_enabled = true;
    bool aux1_mix = true;                  // AUX 1 bus (OTIS channel 1) mixed dry into the main outputs
    bool bus_to_main[2] = { true, true };  // BUS 2 / BUS 3 reach the ESP (main mix); off = OEX-6 outputs only

    uint32_t read(uint32_t a, int sz);
    void     write(uint32_t a, uint32_t v, int sz);
    int      int_ack(int level);

    Duart   duart;
    Wd1772  fdc;
    Hd63450 dmac;
    ES5505  otis;
    ES5510  esp;
    Panel   panel;
    Wd33c93 scsi;
    bool scsi_fitted = true;
    FlashBank flash;                       // FB-2 Flash Bank (OTIS bank 0), when installed
    // Memory mod (experimental): 2 MB of RAM on the J2 connector instead of the FB-2, as OTIS bank 0
    // = CPU $400000-$5FFFFF (4 rows of 256K words picked by MA9/MA10 with CAS0, like bank 1). The
    // stock OS does not use it (it takes anything under $600000 for flash): the OS has to be patched.
    std::vector<uint16_t> wave0;           // (empty when not fitted)
    void set_bank0_ram(bool on) { wave0.assign(on ? (1u << 20) : 0, 0); }
    bool bank0_ram() const { return !wave0.empty(); }

    std::vector<uint8_t> rom;
    std::vector<uint8_t> ram;              // OS RAM
    uint32_t ram_mask = 0x7ffff;
    std::vector<uint16_t> wave;            // sound memory
    uint32_t wave_words = 0;

    double cpu_clock = 10000000.0;
    double otis_clock = 10000000.0;
    int esp_out_port = 1;                  // ESP serial output feeding the main DAC
    uint8_t op_pins = 0xff;                // DUART output pins
    // analog mux inputs (AN2-AN0): values 0..1023
    enum { AN_PITCH = 0, AN_MOD = 2, AN_VOLUME = 3, AN_PEDAL = 4, AN_DATA = 5, AN_REF = 7 };
    uint16_t analog[8] = { 512, 0, 0, 1023, 1023, 627, 0, 600 };

    bool trace_io = false, trace_unknown = true;
    uint32_t last_pc() const;
    // the 68000's word and long reads: RAM at once (inline), everything else through read()
    uint32_t read16(uint32_t a) {
        a &= 0xffffff;
        if ((a < 0x200000 || a >= 0xf80000) && !boot_overlay) { const uint32_t o = a & ram_mask; return (ram[o] << 8) | ram[(o + 1) & ram_mask]; }
        return read(a, 2);
    }
    uint32_t read32(uint32_t a) {
        a &= 0xffffff;
        if ((a < 0x200000 || a >= 0xf80000) && !boot_overlay) {
            const uint32_t o = a & ram_mask;
            return ((uint32_t)ram[o] << 24) | (ram[(o + 1) & ram_mask] << 16) | (ram[(o + 2) & ram_mask] << 8) | ram[(o + 3) & ram_mask];
        }
        return read(a, 4);
    }
    void seed_pot_filter(uint16_t v);
    std::function<void(uint32_t)> on_instr;

private:
    uint64_t total_cycles = 0;
    uint64_t disk_clock = 0;           // last time the floppy / SCSI / FB-2 was used (disk_busy)
    uint64_t midi_clock = 0;           // last time a byte went out of MIDI Out (disk_busy)
    uint32_t disk_act = 0;
    double otis_acc = 0, duart_acc = 0;
    bool boot_overlay = true;
    bool irq_duart = false, irq_dmac = false, irq_otis = false;
    void update_ipl();
    void otis_frame();
    int16_t pcm78();                       // one conversion of the sampling input (the PCM78)
    uint64_t ser_clock = 0, ser_next = 0;  // OTIS clocks, for the serial word timing
    double esp_rate = 44643;
    std::mutex input_mx;
    std::deque<float> input;
    double input_rate = 44100, in_pos = 0;
    float in_last = 0;
    // The analog section between the SAMPLE IN jack and the PCM78 (main board, sheet 3), run on the
    // input at the computer's rate: C148 / C149 (10 uF back to back) into R156 100K (a 0.32 Hz high
    // pass); the input preamp's R136 220K || C128 10 pF (one pole at 72 kHz); the INPUT FILTER, two
    // equal third-order low-pass sections on NE5532s (R153 / R138 / R139 1.78K, C114 4700 pF to ground,
    // C130 || C131 2 x 8200 pF feedback, C142 470 pF; then R154 / R157 / R158, C151, C154 || C155, C153):
    // each a pole at 26.2 kHz and a pair at 27.4 kHz, Q 1.21 (+0.8 dB at 18 kHz, -1.2 dB at 25 kHz,
    // -5.7 at 30, -19 at 40). Then the track and hold (U47/C, C116, U50/B) and the PCM78.
    adc::Biquad in_flt[6];
    double in_flt_rate = 0;
    adc::Reader in_adc;                    // the input between the computer's samples (adc_in.h)
    adc::Sar in_sar;                       // the PCM78's bit weights
    adc::Rng in_noise{78};
    bool in_sar_made = false;
    int unknown_budget = 300;
    bool dskchg = false;                   // /DSKCHG pin state (true = high = no change)
    unsigned last_steps = 0;
    uint32_t io_read(uint32_t a, int sz);
    uint32_t wave_index(uint32_t a) const;
    void io_write(uint32_t a, uint32_t v, int sz);
};

