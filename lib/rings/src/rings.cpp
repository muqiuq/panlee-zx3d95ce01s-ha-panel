#include "rings.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef __XTENSA__
#pragma GCC optimize("O3")
#endif

namespace rings {

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kCenter = kSize / 2.0f;
constexpr float kDistanceUnits = 24.0f;  // per pixel in the stamps
constexpr float kSpacing = 1.8f;         // pixels between two stamps

struct Ring {
    float radius;
    float flips;  // turns around its own diameter during the animation
    float drift;  // turns of that diameter
    float light;  // rounds per second of the light on it
    uint8_t color[3];
};

// From the outer to the inner ring.
constexpr Ring kRings[3] = {
    {136.0f, 2.0f, 0.45f, 0.55f, {30, 160, 255}},
    {108.0f, -3.0f, -0.60f, -0.70f, {255, 45, 160}},
    {80.0f, 4.0f, 0.80f, 0.90f, {255, 165, 40}},
};

constexpr uint8_t kDither[4][4] = {{0, 4, 1, 5}, {6, 2, 7, 3}, {1, 5, 0, 4}, {7, 3, 6, 2}};

float smooth(float x) {
    x = std::min(1.0f, std::max(0.0f, x));
    return x * x * (3.0f - 2.0f * x);
}

uint16_t pack(int r, int g, int b) {
    return static_cast<uint16_t>((r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3);
}

}  // namespace

void Renderer::begin(Tables* tables, Buffers* buffers) {
    t_ = tables;
    b_ = buffers;
    for (int s = 0; s < kScales; ++s) {
        const float scale = 0.65f + 0.6f * s / (kScales - 1);  // far to near
        for (int py = 0; py < 2; ++py) {
            for (int px = 0; px < 2; ++px) {
                for (int y = 0; y < kStampSize; ++y) {
                    for (int x = 0; x < kStampSize; ++x) {
                        const float dx = x - kStampReach - px * 0.5f;
                        const float dy = y - kStampReach - py * 0.5f;
                        const float d = sqrtf(dx * dx + dy * dy) / scale * kDistanceUnits;
                        t_->stamp[s][py][px][y][x] = static_cast<uint8_t>(std::min(255.0f, d));
                    }
                }
            }
        }
    }
    for (int i = 0; i < 256; ++i) {
        const float d = i / kDistanceUnits;
        const float body = 1.0f - smooth((d - 3.6f) / 1.8f);
        const float core = std::max(0.0f, d - 0.9f);  // even center, otherwise the single stamps show
        t_->color[i] = static_cast<uint8_t>(255.0f * body * (1.0f - 0.07f * d));
        t_->white[i] = static_cast<uint8_t>(210.0f * expf(-core * core / 2.6f));
        t_->cover[i] = static_cast<uint8_t>(255.0f * (1.0f - smooth((d - 5.6f) / 3.0f)));
    }
    std::fill_n(b_->near, kSize * kSize, 0xFFFF);
}

void Renderer::addGlow(float x, float y, const uint8_t* color, float level) {
    const float cx = x / kCell;
    const float cy = y / kCell;
    const int ix = static_cast<int>(cx);
    const int iy = static_cast<int>(cy);
    if (cx < 0 || cy < 0 || ix >= kCells - 1 || iy >= kCells - 1) {
        return;
    }
    const float fx = cx - ix;
    const float fy = cy - iy;
    const float weight[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
    for (int i = 0; i < 4; ++i) {
        uint16_t* cell = &b_->glow[((iy + i / 2) * kCells + ix + i % 2) * 3];
        for (int c = 0; c < 3; ++c) {
            cell[c] = static_cast<uint16_t>(std::min(65535.0f, cell[c] + color[c] * level * weight[i]));
        }
    }
}

// Marks the distance to the center line for every pixel around one half of a ring.
void Renderer::drawHalf(int index, bool front, float seconds, float level) {
    const Ring& ring = kRings[index];
    std::fill_n(t_->left, kSize, static_cast<int16_t>(kSize));
    std::fill_n(t_->right, kSize, static_cast<int16_t>(-1));

    // Flat towards the viewer at the start and at the end, spinning fastest in between.
    const float end = kDurationMs / 1000.0f;
    const float progress = smooth((seconds - 0.5f) / (end - 1.7f));
    const float flip = 2.0f * kPi * ring.flips * progress;
    const float drift = 2.0f * kPi * (ring.drift * progress + index / 3.0f);
    const float ux = cosf(drift);
    const float uy = sinf(drift);
    const float tilt = cosf(flip);
    const float depth = sinf(flip);

    const float drawn = 1.02f * smooth((seconds - 0.25f * index) / 1.3f);  // part of the ring that exists already
    const float light = ring.light * seconds;
    const int points = static_cast<int>(ring.radius * kPi / kSpacing);
    const bool upper = (depth >= 0) == front;  // the half with sin(s) > 0 is in front
    // Points across the axis, to the side of this half.
    const float side = upper == (tilt >= 0) ? 1.0f : -1.0f;
    const int sideX = static_cast<int>(-uy * side * 256.0f);
    const int sideY = static_cast<int>(ux * side * 256.0f);
    for (int i = 0; i <= points; ++i) {
        const float turn = (upper ? 0.0f : 0.5f) + 0.5f * i / points;
        if (turn > drawn) {
            break;
        }
        const float s = 2.0f * kPi * turn;
        const float u = ring.radius * cosf(s);
        const float v = ring.radius * sinf(s);
        const float z = sinf(s) * depth;  // -1 far, 1 near
        const float x = kCenter + ux * u - uy * tilt * v;
        const float y = kCenter + uy * u + ux * tilt * v;

        // A light with a long tail runs along the ring, a second one opposite to it.
        float behind = (ring.light > 0 ? light - turn : turn - light) * 2.0f;
        behind -= floorf(behind);
        const float shine = std::max(expf(-behind * 5.0f), smooth((behind - 0.94f) / 0.06f));
        const float bright = level * (0.52f + 0.48f * shine) * (0.72f + 0.28f * z);
        if (i % 3 == 0) {
            addGlow(x, y, ring.color, bright * 30.0f);
        }

        const int x2 = static_cast<int>(x * 2.0f + 0.5f);
        const int y2 = static_cast<int>(y * 2.0f + 0.5f);
        const int left = x2 / 2 - kStampReach;
        const int top = y2 / 2 - kStampReach;
        const int scale = std::min(kScales - 1, std::max(0, static_cast<int>((z + 1.0f) * 0.5f * (kScales - 1) + 0.5f)));
        const auto& stamp = t_->stamp[scale][y2 & 1][x2 & 1];
        // At the axis the halves meet exactly; the ends must not cut into the other half.
        const bool atEnd = std::min(i, points - i) * kSpacing < 14.0f;
        const uint16_t dark = static_cast<uint16_t>(255.0f * (1.0f - std::min(1.0f, bright)));
        if (left < 0 || top < 0 || left + kStampSize > kSize || top + kStampSize > kSize) {
            continue;
        }
        for (int row = 0; row < kStampSize; ++row) {
            uint16_t* line = &b_->near[(top + row) * kSize + left];
            const uint8_t* d = stamp[row];
            int across = (left - kSize / 2) * sideX + (top + row - kSize / 2) * sideY;
            for (int col = 0; col < kStampSize; ++col, across += sideX) {
                const uint16_t value = static_cast<uint16_t>(d[col] << 8 | dark);
                if (value < line[col] && (!atEnd || across >= 0)) {
                    line[col] = value;
                }
            }
            t_->left[top + row] = std::min(t_->left[top + row], static_cast<int16_t>(left));
            t_->right[top + row] = std::max(t_->right[top + row], static_cast<int16_t>(left + kStampSize - 1));
        }
    }
}

// Puts the marked half over what is there already and clears the marks.
void Renderer::compose(int index, uint16_t* out) {
    const uint8_t* color = kRings[index].color;
    for (int y = 0; y < kSize; ++y) {
        uint16_t* line = &b_->near[y * kSize];
        uint16_t* pixels = &out[y * kSize];
        for (int x = t_->left[y]; x <= t_->right[y]; ++x) {
            const uint16_t value = line[x];
            if (value == 0xFFFF) {
                continue;
            }
            line[x] = 0xFFFF;
            const int d = value >> 8;
            const int bright = 255 - (value & 255);
            const int keep = 255 - t_->cover[d];
            const int body = t_->color[d] * bright >> 8;
            const int white = t_->white[d] * bright >> 8;
            const uint16_t below = pixels[x];
            const int r = ((below >> 8 & 0xF8) * keep >> 8) + (color[0] * body >> 8) + white;
            const int g = ((below >> 3 & 0xFC) * keep >> 8) + (color[1] * body >> 8) + white;
            const int b = ((below << 3 & 0xF8) * keep >> 8) + (color[2] * body >> 8) + white;
            pixels[x] = pack(std::min(255, r), std::min(255, g), std::min(255, b));
        }
    }
}

// Two rounds of a running average in all four directions: close to a round, soft glow.
void Renderer::blurGlow() {
    uint16_t* glow = b_->glow;
    auto run = [](uint16_t* first, int step) {
        for (int c = 0; c < 3; ++c) {
            int value = 0;
            uint16_t* p = first + c;
            for (int i = 0; i < kCells; ++i, p += step) {
                value += (*p - value) * 90 / 256;
                *p = static_cast<uint16_t>(value);
            }
            value = 0;
            for (int i = 0; i < kCells; ++i) {
                p -= step;
                value += (*p - value) * 90 / 256;
                *p = static_cast<uint16_t>(value);
            }
        }
    };
    for (int round = 0; round < 2; ++round) {
        for (int y = 0; y < kCells; ++y) {
            run(&glow[y * kCells * 3], 3);
        }
        for (int x = 0; x < kCells; ++x) {
            run(&glow[x * 3], kCells * 3);
        }
    }
    // Ends softly before the border of the frame.
    for (int y = 0; y < kCells; ++y) {
        for (int x = 0; x < kCells; ++x) {
            const int border = std::min(std::min(x, y), kCells - 1 - std::max(x, y));
            if (border < 6) {
                for (int c = 0; c < 3; ++c) {
                    uint16_t& cell = glow[(y * kCells + x) * 3 + c];
                    cell = static_cast<uint16_t>(cell * border / 6);
                }
            }
        }
    }
}

// Adds the glow, enlarged to the full size.
void Renderer::finish(uint16_t* out) {
    for (int y = 0; y < kSize; ++y) {
        const uint16_t* above = &b_->glow[y / kCell * kCells * 3];
        const uint16_t* below = above + kCells * 3;
        const int fy = y % kCell;
        int from[3];
        for (int c = 0; c < 3; ++c) {
            from[c] = above[c] * (kCell - fy) + below[c] * fy;
        }
        for (int cell = 1; cell < kCells; ++cell) {
            int step[3];
            int value[3];
            for (int c = 0; c < 3; ++c) {
                const int to = above[cell * 3 + c] * (kCell - fy) + below[cell * 3 + c] * fy;
                value[c] = from[c] * kCell;
                step[c] = to - from[c];
                from[c] = to;
            }
            for (int i = 0; i < kCell; ++i, ++out) {
                // Dithering hides the steps of RGB565 in the glow.
                const int dither = kDither[y & 3][i & 3];
                const int r = (*out >> 8 & 0xF8) + (value[0] >> 8) + dither;
                const int g = (*out >> 3 & 0xFC) + (value[1] >> 8) + dither / 2;
                const int b = (*out << 3 & 0xF8) + (value[2] >> 8) + dither;
                *out = pack(std::min(255, r), std::min(255, g), std::min(255, b));
                value[0] += step[0];
                value[1] += step[1];
                value[2] += step[2];
            }
        }
    }
}

void Renderer::render(uint16_t* out, int32_t ms) {
    const float seconds = ms / 1000.0f;
    const float left = kDurationMs / 1000.0f - seconds;
    const float level = (1.0f + 0.5f * smooth((1.7f - left) / 0.5f)) * smooth(left / 0.8f);

    std::fill_n(out, kSize * kSize, pack(kBackground[0], kBackground[1], kBackground[2]));
    memset(b_->glow, 0, sizeof(b_->glow));
    for (int i = 0; i < 6; ++i) {
        const int ring = i < 3 ? i : 5 - i;
        drawHalf(ring, i >= 3, seconds, level);
        compose(ring, out);
    }
    // A pulsing light in the center.
    constexpr uint8_t kCore[3] = {150, 190, 255};
    addGlow(kCenter, kCenter, kCore, level * smooth((seconds - 0.6f) / 1.5f) * (165.0f + 45.0f * sinf(seconds * 5.0f)));
    blurGlow();
    finish(out);
}

}  // namespace rings
