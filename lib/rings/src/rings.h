#pragma once

// Start animation: three glowing rings, one inside the other, that spin in space like a gyroscope.
//
// Each ring is drawn in two halves, the one behind the center and the one in front of it. In this order nearer parts
// always cover farther ones: far halves from the outer to the inner ring, then near halves from the inner to the outer.
// The glow is blurred at a quarter of the resolution and added at the end.
// A frame is made in bands of a few lines, so that the work on single pixels happens in fast memory.
#include <cstddef>
#include <cstdint>

namespace rings {

constexpr int kSize = 336;  // width and height of a frame
constexpr int32_t kDurationMs = 7500;

// Background of the frames; the glow needs a dark one. Exact in RGB565, so that dithering leaves it alone.
constexpr uint8_t kBackground[3] = {0, 4, 8};

class Renderer {
public:
    static constexpr int kStampReach = 9;
    static constexpr int kStampSize = 2 * kStampReach + 1;
    static constexpr int kScales = 6;  // thickness by depth
    static constexpr int kCell = 4;    // pixels per glow cell
    static constexpr int kCells = kSize / kCell + 1;
    static constexpr int kBand = 16;         // lines
    static constexpr int kMaxPoints = 256;   // of half a ring
    static_assert(kSize % kBand == 0 && kBand % kCell == 0, "bands must fit");

    // Read and written all the time: belongs into fast memory.
    struct Tables {
        uint8_t stamp[kScales][2][2][kStampSize][kStampSize];  // distance to the center line, by half pixels
        uint8_t color[256];                                    // brightness by distance
        uint8_t white[256];                                    // hot center line
        uint8_t cover[256];                                    // hides what is behind, a bit wider than the ring
        uint8_t first[kScales][2][2][kStampSize];              // visible part of each line of a stamp
        uint8_t last[kScales][2][2][kStampSize];               // last < first: none
        int16_t left[kBand];                                   // drawn part of each line
        int16_t right[kBand];
        alignas(4) uint16_t near[kBand * kSize];  // distance << 8 | darkness of the nearest point of the current half
        uint16_t pixels[kBand * kSize];
    };
    // Large, may be slow.
    struct Point {
        int16_t left;  // of its stamp
        int16_t top;
        uint8_t scale;
        uint8_t half;  // half pixels: y << 1 | x
        uint8_t dark;
        bool atEnd;
    };
    struct Half {
        int ring;
        int count;
        int sideX;  // points across the axis, to the side of this half
        int sideY;
        Point points[kMaxPoints];
    };
    struct Buffers {
        Half halves[6];  // in the order of drawing
        uint16_t glow[kCells * kCells * 3];
    };

    void begin(Tables* tables, Buffers* buffers);
    // Draws the frame `ms` after the start: kSize * kSize pixels, RGB565 in native byte order.
    void render(uint16_t* out, int32_t ms);

private:
    void placeHalf(Half& half, int ring, bool front, float seconds, float level);
    void drawHalf(const Half& half, int bandTop);
    void compose(int ring);
    void addGlow(float x, float y, const uint8_t* color, float level);
    void blurGlow();
    void finish(uint16_t* out, int bandTop);

    Tables* t_ = nullptr;
    Buffers* b_ = nullptr;
};

}  // namespace rings
