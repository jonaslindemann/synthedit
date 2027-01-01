// yamaha4op_fm.hpp - what the parameters of Yamaha's 4-operator synths mean for the sound.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace synth::fm {

struct Algorithm {
    struct Link {
        int from, to; // operators 1-4; from modulates to
    };
    std::vector<Link> links;
    std::vector<int> carriers; // operators that are heard
    // For drawing, for operators 1-4: column in halves, and rows above the output.
    std::array<std::array<int, 2>, 4> places;

    bool isCarrier(int op) const
    {
        return std::find(carriers.begin(), carriers.end(), op) != carriers.end();
    }
};

// Indexed by the raw value, 0-7. Operator 4 also has the feedback.
inline const std::array<Algorithm, 8> &algorithms()
{
    static const std::array<Algorithm, 8> all{{
        {{{4, 3}, {3, 2}, {2, 1}}, {1}, {{{0, 0}, {0, 1}, {0, 2}, {0, 3}}}},
        {{{4, 2}, {3, 2}, {2, 1}}, {1}, {{{1, 0}, {1, 1}, {0, 2}, {2, 2}}}},
        {{{4, 1}, {3, 2}, {2, 1}}, {1}, {{{1, 0}, {0, 1}, {0, 2}, {2, 1}}}},
        {{{4, 3}, {3, 1}, {2, 1}}, {1}, {{{1, 0}, {0, 1}, {2, 1}, {2, 2}}}},
        {{{4, 3}, {2, 1}}, {1, 3}, {{{0, 0}, {0, 1}, {2, 0}, {2, 1}}}},
        {{{4, 1}, {4, 2}, {4, 3}}, {1, 2, 3}, {{{0, 0}, {2, 0}, {4, 0}, {2, 1}}}},
        {{{4, 3}}, {1, 2, 3}, {{{0, 0}, {2, 0}, {4, 0}, {4, 1}}}},
        {{}, {1, 2, 3, 4}, {{{0, 0}, {2, 0}, {4, 0}, {6, 0}}}},
    }};
    return all;
}

// The sound chip multiplies by 1/2 or 1-15, by one of four factors, and the fine value adds
// sixteenths. The coarse value, 0-63, runs through all multiples in order of size.
inline double ratio(int coarse, int fine)
{
    struct Step {
        double value, factor;
    };
    constexpr double b = 1.41, c = 1.57, d = 1.73;
    static constexpr std::array<Step, 64> steps{{
        {0.50, 1},  {0.71, b},  {0.78, c},  {0.87, d},  {1.00, 1},  {1.41, b},  {1.57, c},  {1.73, d},
        {2.00, 1},  {2.82, b},  {3.00, 1},  {3.14, c},  {3.46, d},  {4.00, 1},  {4.24, b},  {4.71, c},
        {5.00, 1},  {5.19, d},  {5.65, b},  {6.00, 1},  {6.28, c},  {6.92, d},  {7.00, 1},  {7.07, b},
        {7.85, c},  {8.00, 1},  {8.48, b},  {8.65, d},  {9.00, 1},  {9.42, c},  {9.89, b},  {10.00, 1},
        {10.38, d}, {10.99, c}, {11.00, 1}, {11.30, b}, {12.00, 1}, {12.11, d}, {12.56, c}, {12.72, b},
        {13.00, 1}, {13.84, d}, {14.00, 1}, {14.10, b}, {14.13, c}, {15.00, 1}, {15.55, b}, {15.57, d},
        {15.70, c}, {16.96, b}, {17.27, c}, {17.30, d}, {18.37, b}, {18.84, c}, {19.03, d}, {19.78, b},
        {20.41, c}, {20.76, d}, {21.20, b}, {21.98, c}, {22.49, d}, {23.55, c}, {24.22, d}, {25.95, d},
    }};
    const auto &step = steps[static_cast<std::size_t>(std::clamp(coarse, 0, 63))];
    // The multiple 1/2 has only 8 fine steps.
    const int sixteenths = std::clamp(fine, 0, step.value < 1 ? 7 : 15);
    return step.value + step.factor * sixteenths / 16;
}

// In Hz, for the fixed frequency mode. Uses only the upper bits of the coarse value.
inline int fixedFrequency(int coarse, int fine, int range)
{
    const int multiple = std::clamp(coarse, 0, 63) / 4;
    const int base = multiple == 0 ? 8 + std::clamp(fine, 0, 7) : multiple * 16 + std::clamp(fine, 0, 15);
    return base << std::clamp(range, 0, 7);
}

// Waveforms W1-W8 as wave 0-7; phase 0-1, result -1 to 1.
inline double waveform(int wave, double phase)
{
    constexpr double pi = 3.14159265358979323846;
    wave = std::clamp(wave, 0, 7);
    if (wave >= 2 && phase >= 0.5)
        return 0;
    const double s = std::sin(2 * pi * phase * (wave >= 4 ? 2 : 1));
    const double shaped = wave % 2 == 0 ? s : s * std::abs(s);
    return wave >= 6 ? std::abs(shaped) : shaped;
}

} // namespace synth::fm
