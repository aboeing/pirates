// pir2mid.h -- Pirates! Gold (DOS, 1993) music drivers (ASOUND.PIR / RSOUND.PIR) to Standard MIDI files, in memory.
// BSD 2-clause licence, see LICENSE. File format: fileformat.txt.
#ifndef PIR2MID_H
#define PIR2MID_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pir2mid {

struct Options {
    bool octaves = true;  // false: --dos-octaves
    bool keep = false;    // true: --keep-doubles
    bool mix = false;     // true: --win16-mix
    int passes = 2;       // --passes
    int reverb = 110;     // --reverb, -1 = off
};

struct Song {
    std::string name;  // TITLE, TAVERN1 ... as the Win16 MIDI files are named
    std::vector<uint8_t> midi;
    int voices = 0;
    int doubles = 0;
    double seconds = 0.0;
    double bpm = 0.0;
};

// data: the whole driver file. Returns false (and error) when it is not a supported driver.
bool ConvertDriver(const uint8_t* data, size_t size, const Options& options, std::vector<Song>* songs,
                   std::string* error);

}  // namespace pir2mid

#endif
