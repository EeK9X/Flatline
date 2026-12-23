// Checks on what motion clarity's presenter really showed (1.60), for the
// Windows self-test (Flatline.exe --motion-selftest). The presenter writes one
// line per picture it presents and saves some of them; these functions decide
// whether the strobing was whole: every cycle shown from its first picture to
// its last, in order, and every row of the screen given the same light.
//
// The fault this guards against (1.56): a refresh that lights only part of the
// screen shown twice, or a cycle cut short, which the eye sees as a flash and as
// beams on half the screen.
#pragma once

#include <string>
#include <vector>

namespace spikebuster::core {

// One presented picture, as the presenter logs it (refreshes.txt).
struct CaptureLine {
    int picture = 0;          // Counts up by one.
    double windowStart = 0;   // The scan's step this picture shows (0, 1, ... ratio - 1).
    bool newCycle = false;    // First picture of a cycle.
    bool latched = false;     // The cycle shows a new game frame.
    bool hold = false;        // Held steady: evenly lit, no strobing.
    int missed = 0;           // Refreshes the display repeated just before this picture.
    int saved = -1;           // Number of the saved picture (refreshNNN.bmp), -1: not saved.
    double wakeMs = 0;        // When its turn began: as the display took the picture before it (1.97).
};

// Parses refreshes.txt ("picture windowStart newCycle latched hold missed saved [wakeMs]" per line).
std::vector<CaptureLine> ParseCaptureLog(const std::string& text);

struct CadenceCheck {
    int pictures = 0;
    int cycles = 0;        // Strobed cycles shown whole.
    int broken = 0;        // Cycles cut short or out of order (never allowed).
    int lateCycles = 0;    // Whole cycles that showed the frame before again (the game was late).
    int held = 0;          // Pictures shown held steady.
    int missed = 0;        // Refreshes the display repeated.
    int firstBroken = -1;  // Picture number of the first fault.
    bool Ok() const { return broken == 0; }
};

// `ratio`: refreshes per game frame (2, 3 or 4). The log's last cycle may be
// unfinished; a cycle that turns into a held picture isn't a fault (the held
// picture is evenly lit).
CadenceCheck CheckCadence(const std::vector<CaptureLine>& lines, int ratio);

// Light per row over one strobed cycle. `pictures[k][row]` is the row's mean
// light (linear, not gamma encoded) in the cycle's k-th picture. Returns how
// uneven the rows' sums are: (brightest - darkest) / mean, 0 for perfectly even,
// and -1 when nothing is lit or the pictures don't match.
double RowLightSpread(const std::vector<std::vector<double>>& pictures);

} // namespace spikebuster::core
