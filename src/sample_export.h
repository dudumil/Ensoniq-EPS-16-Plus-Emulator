// File > Export Samples to WAV: the WaveSamples of the instruments in the machine's memory, one
// .wav file each (16-bit mono, at the WaveSample's own rate), with a "smpl" chunk (root key, fine
// tune, loop points and loop type), an "inst" chunk (key and velocity range) and the WaveSample's
// name. One folder per instrument, and in it one folder per layer ("Layer 1", "Layer 2 (name)"...).
//
// The instruments are found in the sound RAM by their parameter blocks (ASR-10 External Command
// Specification, section 7: instrument, layer and WaveSample blocks, as they are in RAM). The
// EPS-16 PLUS keeps the same blocks in its wave RAM.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace sample_export {

struct Result {
    int instruments = 0, samples = 0;
    std::string error;             // "" if every file was written
};

// Where the OS keeps its table of the instruments in use (instruments deleted from the machine stay in
// the sound RAM until something is loaded over them): os = a copy of the OS RAM (the same as the sound
// RAM on the ASR-10), base = the CPU address of the sound RAM's first byte. Without it every instrument
// found is written.
struct Live { const std::vector<uint8_t> *os = nullptr; uint32_t base = 0; };

// ram: a copy of the machine's sound RAM as big-endian words; dir: the folder to write into
Result export_wavs(const std::vector<uint8_t> &ram, const std::string &dir, const Live &live = Live());

}
