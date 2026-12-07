#pragma once
/*
 * ============================================================================
 *  OCULUS // Single-Header Real-Time 3D Gothic Crimson-Monochrome ASCII Engine
 *  File: oculus_eye.hpp  (C++17, Zero External Dependencies, Zero Assets)
 * ============================================================================
 *
 *  Quick Integration Example (Win32 / DirectX / OpenGL / Dear ImGui):
 *  ------------------------------------------------------------------
 *    #include "oculus_eye.hpp"
 *
 *    oculus::Engine eye(160, 74); // Default 1280x888 (or e.g. 88x42 for compact loaders)
 *
 *    // Per frame:
 *    eye.Update(dtSeconds, mouseDxFromEyeCenterPx, mouseDyFromEyeCenterPx, 620.0f);
 *
 *    // Option A: Get 32-bit pixel buffer for Win32 GDI / DX11 / DX9 / OpenGL textures
 *    const uint32_t* bgra = eye.RenderPixelsBGRA(); // 0xFFRRGGBB (B,G,R,A bytes on little-endian)
 *    const uint32_t* rgba = eye.RenderPixelsRGBA(); // 0xFFBBGGRR (R,G,B,A bytes on little-endian)
 *    int widthPx  = eye.PixelWidth();               // cols * 8
 *    int heightPx = eye.PixelHeight();              // rows * 12
 *
 *    // Option B: Read raw colored ASCII cell grid (cols * rows) for custom UI / ImDrawList
 *    const oculus::Cell* grid = eye.Cells();
 *
 *    // Interactive triggers (bind to button clicks, auth status, injection/loading spikes):
 *    eye.TriggerBlink(false);
 *    eye.TriggerThreatSpike(0.75f, 0.90f);
 *    eye.TriggerGlitch(0.95f, 0.35f);
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")
#endif

namespace oculus {

// ----------------------------------------------------------------------------
// Public Data Structures & Loader State Machine
// ----------------------------------------------------------------------------
enum class LoaderState : uint8_t {
    Idle          = 0,  // Calm cursor tracking, subtle heartbeat
    AuthFocus     = 1,  // Focused pupil constriction (hovering Login / Inject)
    PrivacySquint = 2,  // Suspicious squint + gaze aversion (password / key input)
    Loading       = 3,  // 3D iris progress arc, spinning reticle, elevated BPM
    Success       = 4,  // White catchlight flash + calm blink + ASCII dissolve
    Error         = 5,  // Overdrive crimson glitch, slit pupil spike, vessel surge
};

struct Cell {
    char    ch;
    uint8_t fgR, fgG, fgB;
    uint8_t bgR, bgG, bgB;
    uint8_t _pad;
};

struct Telemetry {
    uint64_t    frameCount      = 0;
    float       timeSec         = 0.0f;
    float       yawDeg          = 0.0f;
    float       pitchDeg        = 0.0f;
    float       pupilScale      = 1.0f;
    float       openness        = 1.0f;
    float       squint          = 0.0f;  // [0..1]
    float       slitMorph       = 0.0f;  // [0..1]
    float       heartbeatBpm    = 62.0f;
    float       threat          = 0.0f;  // [0..1]
    float       glitchIntensity = 0.0f;  // [0..1]
    float       progress        = 0.0f;  // [0..1]
    LoaderState loaderState     = LoaderState::Idle;
    bool        autoGaze        = false;
};

struct Config {
    float sphereRadius         = 1.05f;
    float cameraZ              = 2.65f;
    float fovScale             = 0.94f;

    float apertureHalfW        = 0.98f;
    float upperLidHeight       = 0.445f;
    float lowerLidDepth        = 0.405f;

    float irisAngle            = 0.445f;
    float anteriorChamberDepth = 0.135f;

    float pupilBaseAngle       = 0.132f;
    float pupilMinAngle        = 0.070f;
    float pupilMaxAngle        = 0.228f;

    float maxYawDeg            = 36.0f;
    float maxPitchDeg          = 24.0f;

    float gazeStiffness        = 135.0f;
    float gazeDamping          = 19.5f;
    float pupilStiffness       = 68.0f;
    float pupilDamping         = 13.0f;

    float velocityThreatOnset  = 1150.0f;
    float velocityThreatMax    = 4200.0f;
    float threatDecayRate      = 0.48f;

    // Visual & Loader FX Toggles
    bool enableSlitPupil        = true;
    bool enableSquint           = true;
    bool enableHeartbeat        = true;
    bool enableEmberGlow        = true;
    bool enableReticle          = true;
    bool enablePhosphorTrail    = true;
    bool enableScanlines        = true;
    bool enableVignette         = true;
    bool enablePeripheralMatrix = true;
    bool wakeUpOnStart          = true;
};

// ----------------------------------------------------------------------------
// Fast Vectorizable Math & Deterministic PRNG Helpers
// ----------------------------------------------------------------------------
namespace detail {

constexpr float kPi    = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

inline float Clamp(float v, float lo, float hi) noexcept {
    return v < lo ? lo : (v > hi ? hi : v);
}

inline int ClampInt(int v, int lo, int hi) noexcept {
    return v < lo ? lo : (v > hi ? hi : v);
}

inline float Smoothstep(float e0, float e1, float x) noexcept {
    const float denom = (e1 - e0) > 1e-6f ? (e1 - e0) : 1e-6f;
    const float t = Clamp((x - e0) / denom, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Minimax polynomial fast acos(x) for x in [-1, 1], max error < 0.0007 rad
inline float FastAcos(float x) noexcept {
    x = Clamp(x, -1.0f, 1.0f);
    const float negate = (x < 0.0f) ? 1.0f : 0.0f;
    const float ax = std::fabs(x);
    float ret = -0.0187293f;
    ret = ret * ax + 0.0742610f;
    ret = ret * ax - 0.2121144f;
    ret = ret * ax + 1.5707288f;
    ret *= std::sqrt((std::max)(0.0f, 1.0f - ax));
    ret = ret - 2.0f * negate * ret;
    return negate * kPi + ret;
}

// Fast polynomial atan2(y, x), max error < 0.0008 rad
inline float FastAtan2(float y, float x) noexcept {
    if (x == 0.0f && y == 0.0f) return 0.0f;
    const float ay = std::fabs(y);
    const float ax = std::fabs(x);
    const bool swapXY = (ay > ax);
    const float num = swapXY ? ax : ay;
    const float den = swapXY ? ay : ax;
    const float z = num / (den + 1e-20f);
    const float z2 = z * z;
    float a = ((0.07765095f * z2 - 0.28743447f) * z2 + 0.9951816f) * z;
    if (swapXY) a = (0.5f * kPi) - a;
    if (x < 0.0f) a = kPi - a;
    return (y < 0.0f) ? -a : a;
}

// Xorshift32 ultra-fast deterministic PRNG
struct FastRng {
    uint32_t state = 0xDEADBEEFu;
    explicit FastRng(uint32_t seed = 0xDEADBEEFu) noexcept : state(seed ? seed : 1u) {}

    inline uint32_t NextU32() noexcept {
        uint32_t x = state;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        state = x;
        return x;
    }

    inline float NextFloat() noexcept {
        return static_cast<float>(NextU32() & 0x00FFFFFFu) * (1.0f / 16777216.0f);
    }

    inline float Uniform(float lo, float hi) noexcept {
        return lo + (hi - lo) * NextFloat();
    }

    inline int RangeInt(int lo, int hiInclusive) noexcept {
        if (hiInclusive <= lo) return lo;
        const uint32_t span = static_cast<uint32_t>(hiInclusive - lo + 1);
        return lo + static_cast<int>(NextU32() % span);
    }
};

// Coherent 2D lattice value noise in [-1, +1]
inline float Hash2D(int ix, int iy, uint32_t seed) noexcept {
    uint32_t h = static_cast<uint32_t>(ix) * 374761393u
               + static_cast<uint32_t>(iy) * 668265263u
               + seed * 1442695041u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return (static_cast<float>(h) * (1.0f / 2147483647.5f)) - 1.0f;
}

inline float ValueNoise2D(float x, float y, uint32_t seed) noexcept {
    const int xi = static_cast<int>(std::floor(x));
    const int yi = static_cast<int>(std::floor(y));
    const float xf = x - static_cast<float>(xi);
    const float yf = y - static_cast<float>(yi);

    const float u = xf * xf * xf * (xf * (xf * 6.0f - 15.0f) + 10.0f);
    const float v = yf * yf * yf * (yf * (yf * 6.0f - 15.0f) + 10.0f);

    const float n00 = Hash2D(xi, yi, seed);
    const float n10 = Hash2D(xi + 1, yi, seed);
    const float n01 = Hash2D(xi, yi + 1, seed);
    const float n11 = Hash2D(xi + 1, yi + 1, seed);

    const float nx0 = n00 + u * (n10 - n00);
    const float nx1 = n01 + u * (n11 - n01);
    return nx0 + v * (nx1 - nx0);
}

inline float Fbm2D(float x, float y, int octaves, float lacunarity, float gain, uint32_t seed) noexcept {
    float total = 0.0f;
    float amp = 1.0f;
    float freq = 1.0f;
    float norm = 0.0f;
    for (int i = 0; i < octaves; ++i) {
        total += amp * ValueNoise2D(x * freq, y * freq, seed + static_cast<uint32_t>(i * 97));
        norm += amp;
        amp *= gain;
        freq *= lacunarity;
    }
    return total / (norm > 1e-6f ? norm : 1.0f);
}

// SWAR (SIMD Within A Register) alpha blend of 32-bit 0xFF_C2_C1_C0 color over background
inline uint32_t SwarBlend(uint32_t fg, uint32_t bg, uint32_t alpha255) noexcept {
    if (alpha255 == 0u) return bg;
    if (alpha255 >= 255u) return fg | 0xFF000000u;
    const uint32_t a = alpha255 + 1u;          // [1..256] for exact >> 8 shift
    const uint32_t invA = 256u - alpha255;
    const uint32_t rb = (((fg & 0x00FF00FFu) * a + (bg & 0x00FF00FFu) * invA) >> 8) & 0x00FF00FFu;
    const uint32_t g  = (((fg & 0x0000FF00u) * a + (bg & 0x0000FF00u) * invA) >> 8) & 0x0000FF00u;
    return 0xFF000000u | rb | g;
}

} // namespace detail

// ----------------------------------------------------------------------------
// Main Single-Header 3D ASCII Eye Engine
// ----------------------------------------------------------------------------
class Engine {
public:
    static constexpr int kCellW    = 8;
    static constexpr int kCellH    = 12;
    static constexpr int kLutR     = 256;
    static constexpr int kLutTheta = 720;
    static constexpr int kMaxGlyphs = 128;

    explicit Engine(int cols = 160, int rows = 74, const Config& cfg = Config{})
        : cols_((std::max)(24, cols)),
          rows_((std::max)(16, rows)),
          cfg_(cfg),
          rng_(1337u),
          glitchRng_(666u) {
        InitFontAtlas();
        InitProceduralLuts();
        InitGeometryGrid();

        const size_t nCells = static_cast<size_t>(cols_ * rows_);
        glyphIdx_.assign(nCells, 0);
        fgR_.assign(nCells, 0);
        fgG_.assign(nCells, 0);
        fgB_.assign(nCells, 0);
        bgR_.assign(nCells, 0);
        bgG_.assign(nCells, 0);
        bgB_.assign(nCells, 0);
        trailGlyph_.assign(nCells, 0);
        trailR_.assign(nCells, 0.0f);
        trailG_.assign(nCells, 0.0f);
        trailB_.assign(nCells, 0.0f);
        cells_.resize(nCells);
        pixels_.assign(static_cast<size_t>(PixelWidth() * PixelHeight()), 0xFF000000u);

        if (cfg_.wakeUpOnStart) {
            TriggerWakeUp();
        }
    }

    // Resize ASCII grid dynamically (e.g. if loader panel resizes)
    void ResizeGrid(int cols, int rows) {
        cols = (std::max)(24, cols);
        rows = (std::max)(16, rows);
        if (cols == cols_ && rows == rows_) return;
        cols_ = cols;
        rows_ = rows;
        InitGeometryGrid();
        const size_t nCells = static_cast<size_t>(cols_ * rows_);
        glyphIdx_.assign(nCells, 0);
        fgR_.assign(nCells, 0);
        fgG_.assign(nCells, 0);
        fgB_.assign(nCells, 0);
        bgR_.assign(nCells, 0);
        bgG_.assign(nCells, 0);
        bgB_.assign(nCells, 0);
        trailGlyph_.assign(nCells, 0);
        trailR_.assign(nCells, 0.0f);
        trailG_.assign(nCells, 0.0f);
        trailB_.assign(nCells, 0.0f);
        cells_.resize(nCells);
        pixels_.assign(static_cast<size_t>(PixelWidth() * PixelHeight()), 0xFF000000u);
    }

    // Dimensions & Configuration Access
    int Cols() const noexcept { return cols_; }
    int Rows() const noexcept { return rows_; }
    int PixelWidth() const noexcept { return cols_ * kCellW; }
    int PixelHeight() const noexcept { return rows_ * kCellH; }
    const Telemetry& GetTelemetry() const noexcept { return telemetry_; }
    Config& MutableConfig() noexcept { return cfg_; }
    const Config& GetConfig() const noexcept { return cfg_; }

    // Interactive Controls & Loader Event Hooks
    void TriggerBlink(bool doubleBlink = false) noexcept {
        isBlinking_ = true;
        blinkTimer_ = 0.0f;
        blinkDuration_ = rng_.Uniform(0.20f, 0.26f);
        pendingDoubleBlink_ = doubleBlink;
    }

    void TriggerGlitch(float intensity = 0.92f, float durationSec = 0.32f) noexcept {
        glitchIntensity_ = (std::max)(glitchIntensity_, detail::Clamp(intensity, 0.0f, 1.0f));
        const float rem = (std::max)(0.0f, glitchBurstDur_ - glitchBurstTimer_);
        glitchBurstTimer_ = 0.0f;
        glitchBurstDur_ = (std::max)(rem, durationSec);
    }

    void TriggerThreatSpike(float amount = 0.65f, float glitchBoost = 0.85f) noexcept {
        threat_ = detail::Clamp(threat_ + amount, 0.0f, 1.0f);
        shockTimer_ = 0.0f;
        TriggerGlitch(glitchBoost, 0.34f);
    }

    // Play boot / eyelid wake-up scanline animation
    void TriggerWakeUp() noexcept {
        wakeActive_ = true;
        wakeTimer_ = 0.0f;
        openness_ = 0.0f;
        dissolveProgress_ = 0.0f;
        successTimer_ = 0.0f;
        if (loaderState_ == LoaderState::Success) {
            loaderState_ = LoaderState::Idle;
        }
    }

    // Bind loader UI state (Idle, AuthFocus, PrivacySquint, Loading, Success, Error)
    void SetLoaderState(LoaderState state) noexcept {
        if (loaderState_ == state) return;
        loaderState_ = state;
        if (state == LoaderState::Error) {
            TriggerThreatSpike(0.95f, 1.0f);
            errorTimer_ = 1.6f;
        } else if (state == LoaderState::Success) {
            successTimer_ = 0.0f;
            dissolveProgress_ = 0.0f;
            threat_ *= 0.25f;
            TriggerBlink(false);
        } else if (state == LoaderState::Loading) {
            TriggerGlitch(0.45f, 0.20f);
        } else {
            dissolveProgress_ = 0.0f;
            successTimer_ = 0.0f;
        }
    }

    LoaderState GetLoaderState() const noexcept { return loaderState_; }

    // Set progress [0..1] for the 3D spherical iris progress arc in LoaderState::Loading
    void SetProgress(float progress01) noexcept {
        progress_ = detail::Clamp(progress01, 0.0f, 1.0f);
    }

    // Manual squint & slit pupil overrides (-1.0f = automatic physiological behavior)
    void SetManualSquint(float squint01) noexcept { manualSquint_ = squint01; }
    void SetManualSlit(float slit01) noexcept { manualSlit_ = slit01; }

    // Optional: tie loader progress / auth stage to baseline agitation [0..1]
    void SetThreatFloor(float floorVal) noexcept {
        threatFloor_ = detail::Clamp(floorVal, 0.0f, 1.0f);
    }

    void SetAutoGaze(bool enabled) noexcept { autoGaze_ = enabled; }
    bool IsAutoGaze() const noexcept { return autoGaze_; }

    // ------------------------------------------------------------------------
    // Step 1: Advance kinematics & shade the 3D ASCII grid (takes ~0.25 ms!)
    // ------------------------------------------------------------------------
    void Update(float dt, float cursorDxPx, float cursorDyPx, float refDistPx = 620.0f) noexcept {
        dt = detail::Clamp(dt, 0.0001f, 0.05f);
        timeSec_ += dt;
        ++frameCount_;

        UpdateKinematics(dt, cursorDxPx, cursorDyPx, (std::max)(180.0f, refDistPx));
        ProjectAndShade(dt);

        if (glitchIntensity_ > 0.03f) {
            ApplyGlitch();
        }
        ApplyPostAtmosphere(dt);
        cellsDirty_ = true;
    }

    // ------------------------------------------------------------------------
    // Step 2A: Rasterize to 32-bit BGRA pixel buffer (Win32 GDI / DX11 / DX9)
    //          Byte layout on x86/x64: [B, G, R, 0xFF] == uint32_t 0xFFRRGGBB
    // ------------------------------------------------------------------------
    const uint32_t* RenderPixelsBGRA() noexcept {
        RasterizePixels(false);
        return pixels_.data();
    }

    // ------------------------------------------------------------------------
    // Step 2B: Rasterize to 32-bit RGBA pixel buffer (OpenGL / Vulkan / ImGui)
    //          Byte layout on x86/x64: [R, G, B, 0xFF] == uint32_t 0xFFBBGGRR
    // ------------------------------------------------------------------------
    const uint32_t* RenderPixelsRGBA() noexcept {
        RasterizePixels(true);
        return pixels_.data();
    }

    // ------------------------------------------------------------------------
    // Step 2C: Access raw ASCII Cell array (cols * rows) for custom UI / Console
    // ------------------------------------------------------------------------
    const Cell* Cells() noexcept {
        if (cellsDirty_) {
            const size_t n = static_cast<size_t>(cols_ * rows_);
            for (size_t i = 0; i < n; ++i) {
                Cell& c = cells_[i];
                c.ch  = chars_[glyphIdx_[i]];
                c.fgR = fgR_[i];
                c.fgG = fgG_[i];
                c.fgB = fgB_[i];
                c.bgR = bgR_[i];
                c.bgG = bgG_[i];
                c.bgB = bgB_[i];
                c._pad = 0;
            }
            cellsDirty_ = false;
        }
        return cells_.data();
    }

#ifdef IMGUI_VERSION
    // Optional Zero-Effort Dear ImGui DrawList Renderer (available automatically if imgui.h is included first!)
    void RenderImGuiDrawList(ImDrawList* dl, ImVec2 origin, float cellW = 7.0f, float cellH = 12.0f) noexcept {
        const Cell* grid = Cells();
        dl->AddRectFilled(
            origin,
            ImVec2(origin.x + cols_ * cellW, origin.y + rows_ * cellH),
            IM_COL32(0, 0, 0, 255)
        );
        char buf[2] = {0, 0};
        for (int r = 0; r < rows_; ++r) {
            const float py = origin.y + r * cellH;
            const int rowOff = r * cols_;
            for (int c = 0; c < cols_; ++c) {
                const Cell& cell = grid[rowOff + c];
                const float px = origin.x + c * cellW;
                if (cell.bgR | cell.bgG | cell.bgB) {
                    dl->AddRectFilled(
                        ImVec2(px, py),
                        ImVec2(px + cellW, py + cellH),
                        IM_COL32(cell.bgR, cell.bgG, cell.bgB, 255)
                    );
                }
                if (cell.ch != ' ') {
                    buf[0] = cell.ch;
                    dl->AddText(ImVec2(px, py), IM_COL32(cell.fgR, cell.fgG, cell.fgB, 255), buf, buf + 1);
                }
            }
        }
    }
#endif

private:
    int cols_;
    int rows_;
    Config cfg_;
    detail::FastRng rng_;
    detail::FastRng glitchRng_;

    // Kinematic & Loader Visual FX State
    uint64_t frameCount_ = 0;
    float timeSec_ = 0.0f;
    float yaw_ = 0.0f, pitch_ = 0.0f;
    float yawVel_ = 0.0f, pitchVel_ = 0.0f;
    float pupilScale_ = 1.0f, pupilVel_ = 0.0f;
    float openness_ = 1.0f;
    float squint_ = 0.0f;
    float slitMorph_ = 0.0f;
    float manualSquint_ = -1.0f;
    float manualSlit_ = -1.0f;
    float heartbeatPhase_ = 0.0f;
    float heartbeatVal_ = 0.0f;
    float heartbeatBpm_ = 62.0f;
    float threat_ = 0.0f;
    float threatFloor_ = 0.0f;
    float glitchIntensity_ = 0.0f;
    float reticleAlpha_ = 0.0f;
    bool  autoGaze_ = false;

    LoaderState loaderState_ = LoaderState::Idle;
    float progress_ = 0.0f;
    float errorTimer_ = 0.0f;
    float successTimer_ = 0.0f;
    float dissolveProgress_ = 0.0f;
    bool  wakeActive_ = false;
    float wakeTimer_ = 0.0f;
    float wakeDuration_ = 1.05f;
    float cursorDirX_ = 0.0f;
    float cursorDirY_ = 0.0f;

    bool  hasPrevCursor_ = false;
    float prevCursorX_ = 0.0f, prevCursorY_ = 0.0f;
    float smoothedSpeed_ = 0.0f;
    float idleTimer_ = 0.0f;
    float saccadeYaw_ = 0.0f, saccadePitch_ = 0.0f;
    float nextSaccadeIn_ = 1.4f;

    bool  isBlinking_ = false;
    bool  pendingDoubleBlink_ = false;
    float blinkTimer_ = 0.0f;
    float blinkDuration_ = 0.24f;
    float nextBlinkIn_ = 3.2f;

    float shockTimer_ = 99.0f;
    float nextGlitchIn_ = 4.1f;
    float glitchBurstTimer_ = 0.0f;
    float glitchBurstDur_ = 0.0f;

    Telemetry telemetry_{};

    // Font glyph atlas: [glyphIndex][kCellH][kCellW] grayscale coverage 0..255
    int glyphCount_ = 0;
    std::array<char, kMaxGlyphs> chars_{};
    std::array<int, 256> charToIdx_{};
    std::vector<uint8_t> atlas_; // glyphCount_ * kCellH * kCellW
    std::vector<int> rampIndices_;
    std::vector<int> glitchPool_;
    int idxSlash_ = 1, idxBslash_ = 1, idxEq_ = 1, idxUnder_ = 1;
    int idxPipe_ = 1, idxCaret_ = 1, idxRingLo_ = 1, idxRingHi_ = 1;
    int idxDash_ = 1, idxDot_ = 1, idxColon_ = 1, idxStar_ = 1;

    // Pre-baked Polar Procedural Texture LUTs (kLutR x kLutTheta)
    std::vector<float> irisCrimsonLut_;
    std::vector<float> irisSilverLut_;
    std::vector<float> irisLimbusLut_;
    std::vector<float> veinCalmLut_;
    std::vector<float> veinThreatLut_;
    std::vector<float> scleraMarbleLut_;

    // Precomputed Per-Cell Static 3D Ray & Socket Geometry (SoA layout for SIMD)
    std::vector<float> vx_, vy_;
    std::vector<float> nx_, ny_, nz_;
    std::vector<float> viewX_, viewY_, viewZ_;
    std::vector<float> keyDiffuse_, fresnel_, crimsonRim_;
    std::vector<float> almondU_, uAbs_;
    std::vector<float> baseUpper_, baseLower_, closedBase_;
    std::vector<float> caruncleMask_, lashWave_, socketFalloff_;
    std::vector<float> bayerDither_;
    std::vector<uint8_t> sphereMask_;

    // Frame output & CRT phosphor persistence buffers
    std::vector<int> glyphIdx_;
    std::vector<uint8_t> fgR_, fgG_, fgB_;
    std::vector<uint8_t> bgR_, bgG_, bgB_;
    std::vector<int> trailGlyph_;
    std::vector<float> trailR_, trailG_, trailB_;
    std::vector<Cell> cells_;
    bool cellsDirty_ = true;
    std::vector<uint32_t> pixels_;

    // ------------------------------------------------------------------------
    // Font Atlas Builder (Win32 GDI Consolas Bold + Built-in Vector Fallback)
    // ------------------------------------------------------------------------
    void InitFontAtlas() {
        static constexpr const char* kCandidates =
            " .'`,-~:;+=*?!cvoaezx#%&$@MW"
            "/\\|_()^<>[]"
            "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:";

        charToIdx_.fill(0);
        chars_.fill(' ');
        glyphCount_ = 0;

        bool seen[256] = {false};
        auto addChar = [&](char c) {
            const uint8_t uc = static_cast<uint8_t>(c);
            if (!seen[uc] && glyphCount_ < kMaxGlyphs) {
                seen[uc] = true;
                charToIdx_[uc] = glyphCount_;
                chars_[glyphCount_] = c;
                ++glyphCount_;
            }
        };

        addChar(' ');
        for (const char* p = kCandidates; *p; ++p) {
            addChar(*p);
        }

        atlas_.assign(static_cast<size_t>(glyphCount_ * kCellH * kCellW), 0u);

        bool gdiOk = false;
#ifdef _WIN32
        HDC screenDc = GetDC(nullptr);
        HDC memDc = CreateCompatibleDC(screenDc);
        if (screenDc) ReleaseDC(nullptr, screenDc);

        if (memDc) {
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth       = kCellW * 2;
            bmi.bmiHeader.biHeight      = -(kCellH * 2); // Top-down
            bmi.bmiHeader.biPlanes      = 1;
            bmi.bmiHeader.biBitCount    = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            void* dibBits = nullptr;
            HBITMAP hBmp = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &dibBits, nullptr, 0);
            HFONT hFont = CreateFontA(
                -kCellH, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                ANSI_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                ANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, "Consolas"
            );

            if (hBmp && hFont && dibBits) {
                HGDIOBJ oldBmp  = SelectObject(memDc, hBmp);
                HGDIOBJ oldFont = SelectObject(memDc, hFont);
                SetBkMode(memDc, OPAQUE);
                SetBkColor(memDc, RGB(0, 0, 0));
                SetTextColor(memDc, RGB(255, 255, 255));

                auto* px = static_cast<uint32_t*>(dibBits);
                const int stride = kCellW * 2;

                for (int gi = 1; gi < glyphCount_; ++gi) {
                    std::memset(px, 0, sizeof(uint32_t) * stride * kCellH * 2);
                    const char ch = chars_[gi];
                    SIZE sz{};
                    GetTextExtentPoint32A(memDc, &ch, 1, &sz);
                    const int ox = (std::max)(0, (kCellW - static_cast<int>(sz.cx)) / 2);
                    TextOutA(memDc, ox, 0, &ch, 1);
                    GdiFlush();

                    uint8_t* dst = &atlas_[static_cast<size_t>(gi * kCellH * kCellW)];
                    for (int r = 0; r < kCellH; ++r) {
                        for (int c = 0; c < kCellW; ++c) {
                            const uint32_t v = px[r * stride + c];
                            const int lum = static_cast<int>(((v & 0xFFu) + ((v >> 8) & 0xFFu) + ((v >> 16) & 0xFFu)) / 3u);
                            dst[r * kCellW + c] = static_cast<uint8_t>(detail::ClampInt((lum * 296) >> 8, 0, 255));
                        }
                    }
                }

                SelectObject(memDc, oldFont);
                SelectObject(memDc, oldBmp);
                gdiOk = true;
            }
            if (hFont) DeleteObject(hFont);
            if (hBmp) DeleteObject(hBmp);
            DeleteDC(memDc);
        }
#endif
        if (!gdiOk) {
            BuildFallbackProceduralFont();
        }

        // Sort density ramp monotonically by actual measured glyph pixel ink
        static constexpr const char* kRampChars = " .'`,-~:;+=*?!cvoaezx#%&$@MW";
        struct InkPair { float ink; int idx; };
        std::vector<InkPair> pairs;
        pairs.push_back({0.0f, 0});
        for (const char* p = kRampChars + 1; *p; ++p) {
            const int idx = charToIdx_[static_cast<uint8_t>(*p)];
            if (idx > 0) {
                const uint8_t* g = &atlas_[static_cast<size_t>(idx * kCellH * kCellW)];
                int sum = 0;
                for (int k = 0; k < kCellH * kCellW; ++k) sum += g[k];
                if (sum > 0) {
                    pairs.push_back({static_cast<float>(sum), idx});
                }
            }
        }
        std::sort(pairs.begin(), pairs.end(), [](const InkPair& a, const InkPair& b) {
            return a.ink < b.ink;
        });
        rampIndices_.clear();
        for (const auto& pr : pairs) rampIndices_.push_back(pr.idx);
        if (rampIndices_.size() < 2) rampIndices_.push_back(1);

        static constexpr const char* kGlitchChars = "#$%&?!~^/\\<>|01XMW@+*:=";
        glitchPool_.clear();
        for (const char* p = kGlitchChars; *p; ++p) {
            const int idx = charToIdx_[static_cast<uint8_t>(*p)];
            if (idx > 0) glitchPool_.push_back(idx);
        }
        if (glitchPool_.empty()) glitchPool_.push_back(1);

        idxSlash_  = charToIdx_[static_cast<uint8_t>('/')];
        idxBslash_ = charToIdx_[static_cast<uint8_t>('\\')];
        idxEq_     = charToIdx_[static_cast<uint8_t>('=')];
        idxUnder_  = charToIdx_[static_cast<uint8_t>('_')];
        idxPipe_   = charToIdx_[static_cast<uint8_t>('|')];
        idxCaret_  = charToIdx_[static_cast<uint8_t>('^')];
        idxRingLo_ = charToIdx_[static_cast<uint8_t>('+')];
        idxRingHi_ = charToIdx_[static_cast<uint8_t>('#')];
        idxDash_   = charToIdx_[static_cast<uint8_t>('-')];
        idxDot_    = charToIdx_[static_cast<uint8_t>('.')];
        idxColon_  = charToIdx_[static_cast<uint8_t>(':')];
        idxStar_   = charToIdx_[static_cast<uint8_t>('*')];
    }

    // Portable procedural glyph stroke fallback for headless/non-Win32 targets
    void BuildFallbackProceduralFont() noexcept {
        for (int gi = 1; gi < glyphCount_; ++gi) {
            uint8_t* dst = &atlas_[static_cast<size_t>(gi * kCellH * kCellW)];
            const uint8_t ch = static_cast<uint8_t>(chars_[gi]);
            const int density = 2 + (gi % 14);
            for (int r = 1; r < kCellH - 1; ++r) {
                for (int c = 1; c < kCellW - 1; ++c) {
                    const uint32_t h = (ch * 131u + static_cast<uint32_t>(r * 17 + c * 31)) & 15u;
                    if (static_cast<int>(h) < density) {
                        dst[r * kCellW + c] = 235u;
                    }
                }
            }
        }
    }

    // ------------------------------------------------------------------------
    // Pre-Bake Seamless Polar Procedural Iris & Vascular Sclera LUTs
    // ------------------------------------------------------------------------
    void InitProceduralLuts() {
        const size_t lutSize = static_cast<size_t>(kLutR * kLutTheta);
        irisCrimsonLut_.resize(lutSize);
        irisSilverLut_.resize(lutSize);
        irisLimbusLut_.resize(lutSize);
        veinCalmLut_.resize(lutSize);
        veinThreatLut_.resize(lutSize);
        scleraMarbleLut_.resize(lutSize);

        for (int ri = 0; ri < kLutR; ++ri) {
            const float u = static_cast<float>(ri) / static_cast<float>(kLutR - 1);
            const float alpha = u * 1.45f;
            const float innerDim = 0.84f + 0.16f * detail::Smoothstep(0.03f, 0.22f, u);
            const float limbusDark = detail::Smoothstep(0.79f, 0.99f, u);
            const float cryptZone = std::exp(-((u - 0.44f) * (u - 0.44f)) / (0.22f * 0.22f));
            const float ruffEnv = std::exp(-(u * u) / (0.058f * 0.058f));
            const float furrowEnv = detail::Smoothstep(0.45f, 0.85f, u) * (1.0f - limbusDark) * 0.16f;

            const float limbusFade = detail::Smoothstep(cfg_.irisAngle * 1.01f, cfg_.irisAngle + 0.24f, alpha);
            const float periphBoost = 0.45f + 0.75f * detail::Smoothstep(0.52f, 1.05f, alpha);
            const float threatFade = detail::Smoothstep(cfg_.irisAngle * 0.98f, cfg_.irisAngle + 0.14f, alpha);

            for (int ti = 0; ti < kLutTheta; ++ti) {
                const float th = -detail::kPi + detail::kTwoPi * (static_cast<float>(ti) / static_cast<float>(kLutTheta));
                const float ct = std::cos(th);
                const float st = std::sin(th);
                const size_t idx = static_cast<size_t>(ri * kLutTheta + ti);

                // --- 1. Procedural Iris Stroma, Collarette, Crypts & Limbus ---
                const float dx = (0.35f + u) * ct;
                const float dy = (0.35f + u) * st;

                const float warpAng = 0.085f * detail::Fbm2D(dx * 3.8f, dy * 3.8f, 4, 2.05f, 0.5f, 101u);
                const float warpRad = 0.055f * detail::Fbm2D(dx * 5.2f + 7.1f, dy * 5.2f - 3.4f, 3, 2.05f, 0.5f, 211u);
                const float thW = th + warpAng * (0.45f + 0.85f * std::sin(u * detail::kPi));
                const float uW = detail::Clamp(u + warpRad, 0.0f, 1.0f);

                const float f1 = 0.5f + 0.5f * std::cos(thW * 28.0f + 1.6f * detail::ValueNoise2D(dx * 4.5f, dy * 4.5f, 307u));
                const float f2 = 0.5f + 0.5f * std::sin(thW * 58.0f - 1.9f * uW + 1.3f * detail::ValueNoise2D(dx * 8.0f, dy * 8.0f, 409u));
                const float f3 = 0.5f + 0.5f * std::cos(thW * 108.0f + 0.9f * std::sin(uW * 6.0f));

                const float rawFib = 0.46f * f1 + 0.34f * f2 + 0.20f * f3;
                const float fineFibers = std::pow((std::max)(0.0f, rawFib), 1.38f);
                const float sharpSpokes = std::pow((std::max)(0.0f, f1 * 0.6f + f2 * 0.4f), 2.6f);

                const float colPos = 0.28f
                    + 0.055f * detail::Fbm2D(ct * 3.2f, st * 3.2f, 3, 2.05f, 0.5f, 523u)
                    + 0.025f * std::cos(th * 21.0f);
                const float distCol = std::fabs(u - colPos);
                const float colRidge = std::exp(-(distCol * distCol) / (0.062f * 0.062f));
                const float colSharp = std::exp(-(distCol * distCol) / (0.024f * 0.024f));

                const float cryptNoise = detail::Fbm2D(dx * 7.5f, dy * 7.5f, 3, 2.05f, 0.5f, 617u);
                const float cryptPits = detail::Clamp((cryptNoise - 0.18f) * 3.1f, 0.0f, 1.0f) * cryptZone;

                const float ruff = (0.45f + 0.55f * std::cos(th * 48.0f)) * ruffEnv;
                const float furrows = (0.5f + 0.5f * std::sin(uW * 34.0f + 2.5f * warpAng)) * furrowEnv;

                float crimStroma = (0.38f + 0.96f * fineFibers + 0.48f * colRidge + furrows)
                                 * (1.0f - 0.65f * cryptPits)
                                 * (1.0f - 0.82f * limbusDark);
                crimStroma = detail::Clamp(crimStroma * innerDim + 0.42f * ruff, 0.0f, 1.45f);

                const float silver = detail::Clamp(
                    colSharp * (0.52f + 0.68f * fineFibers)
                    + sharpSpokes * 0.42f * (1.0f - limbusDark) * (1.0f - cryptPits),
                    0.0f, 1.0f
                );

                irisCrimsonLut_[idx] = crimStroma;
                irisSilverLut_[idx]  = silver;
                irisLimbusLut_[idx]  = limbusDark;

                // --- 2. Procedural Scleral Blood Vessels (Ridged Multifractal) ---
                const float sx = alpha * ct;
                const float sy = alpha * st;
                const float wx = 0.22f * detail::Fbm2D(sx * 3.1f, sy * 3.1f, 3, 2.05f, 0.5f, 733u);
                const float wy = 0.22f * detail::Fbm2D(sx * 3.1f + 11.3f, sy * 3.1f - 8.7f, 3, 2.05f, 0.5f, 829u);
                const float xw = sx + wx;
                const float yw = sy + wy;

                const float nTrunk = detail::Fbm2D(xw * 3.6f, yw * 3.6f, 4, 2.05f, 0.55f, 911u);
                const float trunk  = std::pow(detail::Clamp(1.0f - std::fabs(nTrunk), 0.0f, 1.0f), 15.0f);

                const float nCap = detail::Fbm2D(xw * 7.8f + 4.2f, yw * 7.8f - 2.9f, 3, 2.05f, 0.5f, 1013u);
                const float caps = std::pow(detail::Clamp(1.0f - std::fabs(nCap), 0.0f, 1.0f), 22.0f);

                const float nMic = detail::Fbm2D(xw * 13.5f, yw * 13.5f, 2, 2.05f, 0.5f, 1117u);
                const float mic  = std::pow(detail::Clamp(1.0f - std::fabs(nMic), 0.0f, 1.0f), 26.0f);

                const float horizBias = 0.52f + 0.68f * (ct * ct);
                veinCalmLut_[idx] = detail::Clamp(
                    (trunk * 1.05f + caps * 0.58f) * limbusFade * periphBoost * horizBias,
                    0.0f, 1.0f
                );
                veinThreatLut_[idx] = detail::Clamp(
                    (trunk * 0.45f + caps * 0.65f + mic * 0.75f) * threatFade * (0.65f + 0.55f * horizBias),
                    0.0f, 1.0f
                );
                scleraMarbleLut_[idx] = 0.94f + 0.06f * detail::Fbm2D(sx * 5.0f, sy * 5.0f, 3, 2.05f, 0.5f, 1223u);
            }
        }
    }

    // ------------------------------------------------------------------------
    // Precompute Static Camera Rays & Eyelid/Socket Field for Current Grid Size
    // ------------------------------------------------------------------------
    void InitGeometryGrid() {
        static constexpr float kBayer[4][4] = {
            { 0.0f / 16.0f - 0.5f,  8.0f / 16.0f - 0.5f,  2.0f / 16.0f - 0.5f, 10.0f / 16.0f - 0.5f},
            {12.0f / 16.0f - 0.5f,  4.0f / 16.0f - 0.5f, 14.0f / 16.0f - 0.5f,  6.0f / 16.0f - 0.5f},
            { 3.0f / 16.0f - 0.5f, 11.0f / 16.0f - 0.5f,  1.0f / 16.0f - 0.5f,  9.0f / 16.0f - 0.5f},
            {15.0f / 16.0f - 0.5f,  7.0f / 16.0f - 0.5f, 13.0f / 16.0f - 0.5f,  5.0f / 16.0f - 0.5f},
        };

        const size_t n = static_cast<size_t>(cols_ * rows_);
        vx_.resize(n);          vy_.resize(n);
        nx_.resize(n);          ny_.resize(n);          nz_.resize(n);
        viewX_.resize(n);       viewY_.resize(n);       viewZ_.resize(n);
        keyDiffuse_.resize(n);  fresnel_.resize(n);     crimsonRim_.resize(n);
        almondU_.resize(n);     uAbs_.resize(n);
        baseUpper_.resize(n);   baseLower_.resize(n);   closedBase_.resize(n);
        caruncleMask_.resize(n); lashWave_.resize(n);   socketFalloff_.resize(n);
        bayerDither_.resize(n);
        sphereMask_.resize(n);

        const float canvasW = static_cast<float>(cols_ * kCellW);
        const float canvasH = static_cast<float>(rows_ * kCellH);
        const float scale   = 2.0f * cfg_.fovScale / canvasH;
        const float camZ    = cfg_.cameraZ;
        const float focal   = 2.15f;
        const float cTerm   = camZ * camZ - cfg_.sphereRadius * cfg_.sphereRadius;
        const float invR    = 1.0f / cfg_.sphereRadius;

        // Key light direction normalized (-0.36, +0.48, +0.80)
        float lx = -0.36f, ly = 0.48f, lz = 0.80f;
        const float lInv = 1.0f / std::sqrt(lx * lx + ly * ly + lz * lz);
        lx *= lInv; ly *= lInv; lz *= lInv;

        for (int r = 0; r < rows_; ++r) {
            const float py = (0.5f * canvasH - (static_cast<float>(r) + 0.5f) * kCellH) * scale;
            for (int c = 0; c < cols_; ++c) {
                const size_t i = static_cast<size_t>(r * cols_ + c);
                const float px = ((static_cast<float>(c) + 0.5f) * kCellW - 0.5f * canvasW) * scale;

                vx_[i] = px;
                vy_[i] = py;
                bayerDither_[i] = kBayer[r & 3][c & 3];

                const float invLen = 1.0f / std::sqrt(px * px + py * py + focal * focal);
                const float rdx = px * invLen;
                const float rdy = py * invLen;
                const float rdz = -focal * invLen;

                viewX_[i] = -rdx;
                viewY_[i] = -rdy;
                viewZ_[i] = -rdz;

                const float b = camZ * rdz;
                const float disc = b * b - cTerm;
                if (disc > 0.0f) {
                    sphereMask_[i] = 1u;
                    const float tHit = -b - std::sqrt(disc);
                    const float nx = (rdx * tHit) * invR;
                    const float ny = (rdy * tHit) * invR;
                    const float nz = (std::max)(0.0f, (camZ + rdz * tHit) * invR);
                    nx_[i] = nx; ny_[i] = ny; nz_[i] = nz;

                    const float ndotl = nx * lx + ny * ly + nz * lz;
                    keyDiffuse_[i] = detail::Clamp(ndotl * 0.78f + 0.24f, 0.0f, 1.0f);

                    const float fres = std::pow(1.0f - detail::Clamp(nz, 0.0f, 1.0f), 2.4f);
                    const float rimDir = detail::Clamp(nx * 0.65f - ny * 0.50f, 0.0f, 1.0f);
                    fresnel_[i] = fres;
                    crimsonRim_[i] = fres * (0.28f + 0.72f * rimDir);
                } else {
                    sphereMask_[i] = 0u;
                    nx_[i] = ny_[i] = nz_[i] = 0.0f;
                    keyDiffuse_[i] = fresnel_[i] = crimsonRim_[i] = 0.0f;
                }

                const float u = px / cfg_.apertureHalfW;
                const float ua = detail::Clamp(std::fabs(u), 0.0f, 1.45f);
                almondU_[i] = u;
                uAbs_[i]    = ua;

                const float inSpan = detail::Clamp(1.0f - u * u, 0.0f, 1.0f);
                baseUpper_[i]  = cfg_.upperLidHeight * std::pow(inSpan, 0.68f) * (1.0f - 0.11f * u);
                baseLower_[i]  = -cfg_.lowerLidDepth * std::pow(inSpan, 0.82f) * (1.0f + 0.14f * u);
                closedBase_[i] = -0.06f * std::pow(inSpan, 0.75f);

                const float carDist = std::hypot((u + 0.90f) * 1.15f, (py + 0.03f) * 2.4f);
                caruncleMask_[i] = detail::Clamp(1.0f - carDist / 0.14f, 0.0f, 1.0f);

                const float lashPhase = px * 46.0f + std::sin(px * 13.0f) * 1.8f;
                lashWave_[i] = 0.55f + 0.45f * std::fabs(std::sin(lashPhase)) * (0.65f + 0.35f * std::cos(px * 19.0f));

                const float sockRad = std::hypot(px * 0.78f, py * 1.18f);
                socketFalloff_[i] = detail::Clamp(1.0f - (std::max)(0.0f, sockRad - 0.82f) / 0.44f, 0.0f, 1.0f);
            }
        }
    }

    // ------------------------------------------------------------------------
    // Real-Time Oculomotor, Pupil, Squint, Heartbeat, Loader State & Blink Physics
    // ------------------------------------------------------------------------
    void UpdateKinematics(float dt, float cursorDxPx, float cursorDyPx, float refDistPx) noexcept {
        float rawSpeed = 0.0f;
        if (hasPrevCursor_) {
            rawSpeed = std::hypot(cursorDxPx - prevCursorX_, cursorDyPx - prevCursorY_) / dt;
        }
        prevCursorX_ = cursorDxPx;
        prevCursorY_ = cursorDyPx;
        hasPrevCursor_ = true;

        cursorDirX_ = cursorDxPx / refDistPx;
        cursorDirY_ = -cursorDyPx / refDistPx;

        smoothedSpeed_ += (rawSpeed - smoothedSpeed_) * (1.0f - std::exp(-dt * 14.0f));
        idleTimer_ = (rawSpeed > 28.0f) ? 0.0f : (idleTimer_ + dt);

        // Loader State Overrides (Error decay, Success dissolve, Wake-up boot)
        if (loaderState_ == LoaderState::Error) {
            errorTimer_ -= dt;
            if (errorTimer_ <= 0.0f) {
                loaderState_ = LoaderState::Idle;
            }
        }
        if (loaderState_ == LoaderState::Success) {
            successTimer_ += dt;
            if (successTimer_ > 0.28f) {
                dissolveProgress_ = detail::Clamp((successTimer_ - 0.28f) / 0.85f, 0.0f, 1.0f);
            }
        } else {
            dissolveProgress_ = (std::max)(0.0f, dissolveProgress_ - dt * 3.0f);
        }

        if (wakeActive_) {
            wakeTimer_ += dt;
            if (wakeTimer_ >= wakeDuration_) {
                wakeActive_ = false;
            }
        }

        // Threat agitation dynamics
        float stateFloor = threatFloor_;
        if (loaderState_ == LoaderState::Loading) {
            stateFloor = (std::max)(stateFloor, 0.28f + 0.42f * progress_);
        } else if (loaderState_ == LoaderState::Error) {
            stateFloor = (std::max)(stateFloor, 0.85f);
        } else if (loaderState_ == LoaderState::AuthFocus) {
            stateFloor = (std::max)(stateFloor, 0.14f);
        }

        if (smoothedSpeed_ > cfg_.velocityThreatOnset) {
            float normV = (smoothedSpeed_ - cfg_.velocityThreatOnset)
                        / (cfg_.velocityThreatMax - cfg_.velocityThreatOnset);
            normV = detail::Clamp(normV, 0.0f, 1.0f);
            const float prox = (std::hypot(cursorDxPx, cursorDyPx) < 420.0f) ? 1.45f : 1.0f;
            threat_ = (std::min)(1.0f, threat_ + normV * prox * dt * 3.4f);
        } else {
            threat_ = (std::max)(stateFloor, threat_ - cfg_.threatDecayRate * dt);
        }
        threat_ = (std::max)(stateFloor, threat_);

        // Double-Beat Cardiac Heartbeat Pulse (62 BPM calm -> 145 BPM agitated/loading)
        heartbeatBpm_ = 62.0f + 78.0f * threat_ + ((loaderState_ == LoaderState::Loading) ? 16.0f : 0.0f);
        if (cfg_.enableHeartbeat) {
            heartbeatPhase_ += dt * (heartbeatBpm_ / 60.0f);
            if (heartbeatPhase_ >= 1.0f) heartbeatPhase_ -= std::floor(heartbeatPhase_);
            // Systolic 'lub' (0.10) + Diastolic 'dub' (0.28)
            const float d1 = (heartbeatPhase_ - 0.10f) / 0.045f;
            const float d2 = (heartbeatPhase_ - 0.28f) / 0.055f;
            heartbeatVal_ = std::exp(-(d1 * d1)) + 0.62f * std::exp(-(d2 * d2));
        } else {
            heartbeatVal_ = 0.0f;
        }

        // Target yaw & pitch
        const float maxYaw   = cfg_.maxYawDeg * (detail::kPi / 180.0f);
        const float maxPitch = cfg_.maxPitchDeg * (detail::kPi / 180.0f);
        float baseYaw = 0.0f, basePitch = 0.0f;

        if (autoGaze_) {
            nextSaccadeIn_ -= dt;
            if (nextSaccadeIn_ <= 0.0f) {
                saccadeYaw_    = rng_.Uniform(-0.82f, 0.82f) * maxYaw;
                saccadePitch_  = rng_.Uniform(-0.72f, 0.72f) * maxPitch;
                nextSaccadeIn_ = rng_.Uniform(0.55f, 2.2f);
            }
            baseYaw   = saccadeYaw_;
            basePitch = saccadePitch_;
        } else {
            const float rawYaw   = detail::FastAtan2(cursorDxPx, refDistPx);
            const float rawPitch = detail::FastAtan2(-cursorDyPx, refDistPx);
            baseYaw   = maxYaw * std::tanh(rawYaw / maxYaw);
            basePitch = maxPitch * std::tanh(rawPitch / maxPitch);

            if (idleTimer_ > 1.25f) {
                nextSaccadeIn_ -= dt;
                if (nextSaccadeIn_ <= 0.0f) {
                    const float amp = 0.035f + 0.045f * threat_;
                    saccadeYaw_    = rng_.Uniform(-amp, amp);
                    saccadePitch_  = rng_.Uniform(-amp * 0.7f, amp * 0.7f);
                    nextSaccadeIn_ = rng_.Uniform(0.45f, 1.65f);
                }
            } else {
                const float decay = std::exp(-dt * 10.0f);
                saccadeYaw_   *= decay;
                saccadePitch_ *= decay;
            }
            baseYaw   += saccadeYaw_;
            basePitch += saccadePitch_;

            // Subtle privacy gaze aversion when hovering password/license input
            if (loaderState_ == LoaderState::PrivacySquint) {
                baseYaw = baseYaw * 0.45f + (baseYaw >= 0.0f ? -0.24f : 0.24f);
                basePitch = basePitch * 0.45f + 0.10f;
            }
        }

        if (threat_ > 0.08f) {
            const float tr = threat_ * 0.016f;
            baseYaw   += tr * std::sin(timeSec_ * 47.0f);
            basePitch += tr * std::cos(timeSec_ * 53.0f);
        }

        const float targetYaw   = detail::Clamp(baseYaw, -maxYaw, maxYaw);
        const float targetPitch = detail::Clamp(basePitch, -maxPitch, maxPitch);

        yawVel_   += (cfg_.gazeStiffness * (targetYaw - yaw_) - cfg_.gazeDamping * yawVel_) * dt;
        pitchVel_ += (cfg_.gazeStiffness * (targetPitch - pitch_) - cfg_.gazeDamping * pitchVel_) * dt;
        yaw_      += yawVel_ * dt;
        pitch_    += pitchVel_ * dt;

        // Dynamic pupil response
        shockTimer_ += dt;
        const float hippus = 0.038f * std::sin(timeSec_ * 1.65f) + 0.022f * std::sin(timeSec_ * 3.1f + 1.1f);
        const float distNorm = (std::min)(1.5f, std::hypot(cursorDxPx, cursorDyPx) / 480.0f);
        const float focusOff = -0.14f * (1.0f - (std::min)(1.0f, distNorm));

        float shockWave = 0.0f;
        if (shockTimer_ < 1.1f) {
            if (shockTimer_ < 0.16f) {
                shockWave = -0.44f * std::sin((shockTimer_ / 0.16f) * (detail::kPi * 0.5f));
            } else {
                const float tr = (shockTimer_ - 0.16f) / 0.94f;
                shockWave = 0.36f * std::sin(tr * detail::kPi) * (1.0f - tr * 0.5f);
            }
        }

        const float threatDil = 0.24f * threat_ + 0.065f * threat_ * std::sin(timeSec_ * 21.0f);
        const float velConstrict = -0.18f * (std::min)(1.0f, smoothedSpeed_ / 2800.0f);
        const float statePupil = (loaderState_ == LoaderState::AuthFocus || loaderState_ == LoaderState::Success)
                               ? -0.20f
                               : (loaderState_ == LoaderState::Loading ? -0.10f : 0.0f);

        const float minScale = cfg_.pupilMinAngle / cfg_.pupilBaseAngle;
        const float maxScale = cfg_.pupilMaxAngle / cfg_.pupilBaseAngle;
        const float targetPupil = detail::Clamp(
            1.0f + hippus + focusOff + threatDil + velConstrict + shockWave + statePupil,
            minScale, maxScale
        );

        pupilVel_   += (cfg_.pupilStiffness * (targetPupil - pupilScale_) - cfg_.pupilDamping * pupilVel_) * dt;
        pupilScale_  = detail::Clamp(pupilScale_ + pupilVel_ * dt, minScale, maxScale);

        // Slit pupil morph (predatory demonic slit at high threat or Error state)
        float targetSlit = 0.0f;
        if (manualSlit_ >= 0.0f) {
            targetSlit = detail::Clamp(manualSlit_, 0.0f, 1.0f);
        } else if (cfg_.enableSlitPupil) {
            targetSlit = detail::Smoothstep(0.54f, 0.92f, threat_);
            if (loaderState_ == LoaderState::Error) {
                targetSlit = (std::max)(targetSlit, 0.92f);
            } else if (loaderState_ == LoaderState::Loading && progress_ > 0.65f) {
                targetSlit = (std::max)(targetSlit, (progress_ - 0.65f) * 1.4f);
            }
        }
        slitMorph_ += (targetSlit - slitMorph_) * (1.0f - std::exp(-dt * 8.5f));

        // Anatomical Squint (suspicious narrowed lower/upper lids)
        float targetSquint = 0.0f;
        if (manualSquint_ >= 0.0f) {
            targetSquint = detail::Clamp(manualSquint_, 0.0f, 1.0f);
        } else if (cfg_.enableSquint) {
            if (loaderState_ == LoaderState::PrivacySquint) {
                targetSquint = 0.68f;
            } else if (loaderState_ == LoaderState::AuthFocus) {
                targetSquint = 0.24f;
            } else if (loaderState_ == LoaderState::Loading) {
                targetSquint = 0.20f + 0.25f * progress_;
            } else if (threat_ > 0.35f && threat_ < 0.78f) {
                // Predatory squint during rising suspicion, wide-eyed stare at >0.85 overdrive
                targetSquint = 0.32f * std::sin(((threat_ - 0.35f) / 0.43f) * detail::kPi);
            }
        }
        squint_ += (targetSquint - squint_) * (1.0f - std::exp(-dt * 9.0f));

        // Tactical Reticle visibility
        float targetReticle = 0.0f;
        if (cfg_.enableReticle) {
            if (loaderState_ == LoaderState::Loading) {
                targetReticle = 1.0f;
            } else if (loaderState_ == LoaderState::AuthFocus) {
                targetReticle = 0.65f;
            } else {
                targetReticle = detail::Smoothstep(0.18f, 0.55f, threat_);
            }
        }
        reticleAlpha_ += (targetReticle - reticleAlpha_) * (1.0f - std::exp(-dt * 7.0f));

        // Blinking, Wake-Up Eyelids & Threat Widening
        if (!isBlinking_ && !wakeActive_) {
            const float rateMult = (loaderState_ == LoaderState::Loading) ? 0.35f : (1.0f - 0.45f * threat_);
            nextBlinkIn_ -= dt * rateMult;
            if (nextBlinkIn_ <= 0.0f) {
                TriggerBlink(rng_.NextFloat() < 0.18f);
                nextBlinkIn_ = rng_.Uniform(2.6f, 5.8f);
            }
        }

        const float baseOpen = 1.0f + 0.11f * (std::max)(0.0f, threat_ - 0.35f);
        if (wakeActive_) {
            const float wu = wakeTimer_ / wakeDuration_;
            if (wu < 0.22f) {
                openness_ = 0.0f;
            } else if (wu < 0.68f) {
                const float t = (wu - 0.22f) / 0.46f;
                openness_ = baseOpen * (t * t * (3.0f - 2.0f * t));
            } else {
                // Quick awakening double-flutter settle
                const float t = (wu - 0.68f) / 0.32f;
                openness_ = baseOpen * (1.0f - 0.45f * std::sin(t * detail::kPi));
            }
        } else if (isBlinking_) {
            blinkTimer_ += dt;
            const float u = blinkTimer_ / blinkDuration_;
            if (u >= 1.0f) {
                isBlinking_ = false;
                openness_ = baseOpen;
                if (pendingDoubleBlink_) {
                    pendingDoubleBlink_ = false;
                    TriggerBlink(false);
                }
            } else {
                float closure = 0.0f;
                if (u < 0.28f) {
                    const float k = u / 0.28f;
                    closure = k * k * (3.0f - 2.0f * k);
                } else if (u < 0.40f) {
                    closure = 1.0f;
                } else {
                    const float k = (u - 0.40f) / 0.60f;
                    closure = std::pow(1.0f - k, 2.2f);
                }
                openness_ = baseOpen * (1.0f - closure);
            }
        } else {
            openness_ = baseOpen;
        }

        // Glitch overdrive scheduler
        nextGlitchIn_ -= dt * (1.0f + 3.2f * threat_);
        if (nextGlitchIn_ <= 0.0f) {
            TriggerGlitch(rng_.Uniform(0.28f, 0.62f) + 0.38f * threat_, rng_.Uniform(0.10f, 0.28f));
            nextGlitchIn_ = rng_.Uniform(2.5f, 6.2f);
        }

        if (glitchBurstTimer_ < glitchBurstDur_) {
            glitchBurstTimer_ += dt;
            const float rem = 1.0f - (glitchBurstTimer_ / (std::max)(1e-4f, glitchBurstDur_));
            glitchIntensity_ = (std::max)(threat_ * 0.35f, (std::min)(1.0f, glitchIntensity_ * (0.85f + 0.15f * rem)));
        } else {
            const float ambient = (std::max)(0.0f, (threat_ - 0.30f) * 0.55f);
            glitchIntensity_ += (ambient - glitchIntensity_) * (1.0f - std::exp(-dt * 9.0f));
        }

        telemetry_.frameCount      = frameCount_;
        telemetry_.timeSec         = timeSec_;
        telemetry_.yawDeg          = yaw_ * (180.0f / detail::kPi);
        telemetry_.pitchDeg        = pitch_ * (180.0f / detail::kPi);
        telemetry_.pupilScale      = pupilScale_;
        telemetry_.openness        = openness_;
        telemetry_.squint          = squint_;
        telemetry_.slitMorph       = slitMorph_;
        telemetry_.heartbeatBpm    = heartbeatBpm_;
        telemetry_.threat          = threat_;
        telemetry_.glitchIntensity = glitchIntensity_;
        telemetry_.progress        = progress_;
        telemetry_.loaderState     = loaderState_;
        telemetry_.autoGaze        = autoGaze_;
    }

    inline float SamplePolarLut(const std::vector<float>& lut, float rNorm, float theta) const noexcept {
        const int ri = detail::ClampInt(static_cast<int>(rNorm * (kLutR - 1)), 0, kLutR - 1);
        int ti = static_cast<int>((theta + detail::kPi) * (static_cast<float>(kLutTheta) / detail::kTwoPi));
        ti %= kLutTheta;
        if (ti < 0) ti += kLutTheta;
        return lut[static_cast<size_t>(ri * kLutTheta + ti)];
    }

    // ------------------------------------------------------------------------
    // Single-Pass Cache-Hot 3D Projection + Procedural Shading + ASCII Mapping
    // ------------------------------------------------------------------------
    void ProjectAndShade(float /*dt*/) noexcept {
        const size_t n = static_cast<size_t>(cols_ * rows_);
        const int nRamp = static_cast<int>(rampIndices_.size());

        const float cy = std::cos(yaw_);
        const float sy = std::sin(yaw_);
        const float cp = std::cos(pitch_);
        const float sp = std::sin(pitch_);
        const float fx = sy * cp;
        const float fy = sp;
        const float fz = cy * cp;

        // Eye-local key light for concave iris bowl illumination
        const float llocX = cy * (-0.36f) - sy * 0.80f;
        const float lrz   = sy * (-0.36f) + cy * 0.80f;
        const float llocY = cp * 0.48f - sp * lrz;

        const float pitchShift = 0.14f * sp;
        const float openK      = openness_;
        // Squint narrows the aperture asymmetrically (lower lid lifts, upper lid drops slightly)
        const float upperOpenK = openK * (1.0f - 0.18f * squint_);
        const float lowerOpenK = (std::min)(1.06f, openK * 0.95f + 0.05f) * (1.0f - 0.56f * squint_);
        const float creaseOff  = 0.115f + 0.055f * (1.0f - (std::min)(1.0f, upperOpenK));
        const float ridgeDenom = 0.065f + 0.04f * (1.0f - (std::min)(1.0f, upperOpenK));

        const float pupilR     = std::sin(cfg_.pupilBaseAngle * pupilScale_);
        const float irisOuterR = std::sin(cfg_.irisAngle);
        const float invIrisSpan = 1.0f / (std::max)(1e-4f, irisOuterR - pupilR);

        // Slit pupil coordinate scales (0 = perfect circle, 1 = vertical demonic slit)
        const float slitXScale = 1.0f + 2.45f * slitMorph_;
        const float slitYScale = 1.0f - 0.34f * slitMorph_;

        // Cardiac heartbeat + threat vascular surge
        const float hbBoost = heartbeatVal_ * (0.28f + 0.48f * threat_);
        const float pulse = 0.45f + 0.55f * heartbeatVal_;
        const float veinRCol = 155.0f * (1.05f - 0.30f * threat_) + 255.0f * (0.35f * threat_ + 0.22f * hbBoost);
        const float veinGCol = 10.0f  * (1.05f - 0.30f * threat_) + 28.0f  * (0.35f * threat_);
        const float veinBCol = 24.0f  * (1.05f - 0.30f * threat_) + 50.0f  * (0.35f * threat_);

        const float irisBaseR = 232.0f * (1.0f - 0.40f * threat_) + 255.0f * (0.40f + 0.35f * threat_ + 0.16f * hbBoost);
        const float irisBaseG = 20.0f  * (1.0f - 0.40f * threat_) + 28.0f  * (0.40f + 0.35f * threat_);
        const float irisBaseB = 40.0f  * (1.0f - 0.40f * threat_) + 50.0f  * (0.40f + 0.35f * threat_);

        const float emberStrength = cfg_.enableEmberGlow
            ? (0.14f * threat_ + 0.24f * slitMorph_ + 0.12f * hbBoost)
            : 0.0f;

        const float successFlash = (loaderState_ == LoaderState::Success && successTimer_ < 0.35f)
            ? std::exp(-((successTimer_ - 0.12f) * (successTimer_ - 0.12f)) / (0.09f * 0.09f))
            : 0.0f;

        const float retSpinA = timeSec_ * (0.85f + 1.6f * threat_);
        const float retSpinB = -timeSec_ * (0.55f + 1.1f * threat_);
        const float progAngle = progress_ * detail::kTwoPi;

        for (size_t i = 0; i < n; ++i) {
            const float u   = almondU_[i];
            const float ua  = uAbs_[i];
            const float vy  = vy_[i];

            const float closedLine = closedBase_[i] + pitchShift * 0.5f + 0.03f * squint_;
            const float upperY = closedLine + (baseUpper_[i] + pitchShift - closedLine) * upperOpenK;
            const float lowerY = closedLine + (baseLower_[i] + pitchShift * 0.65f - closedLine) * lowerOpenK;

            const bool openAperture = (ua < 1.0f) && (vy < upperY) && (vy > lowerY) && (sphereMask_[i] != 0u);

            float rOut = 0.0f, gOut = 0.0f, bOut = 0.0f;
            float catchVal = 0.0f;
            int edgeHint = 0;
            int forcedGlyph = 0;

            if (!openAperture) {
                // --- Exterior Gothic Socket, Eyelid Folds, Waterline Rims & Eyelashes ---
                const float sockFall = socketFalloff_[i];
                if (sockFall <= 0.001f) {
                    glyphIdx_[i] = 0;
                    fgR_[i] = fgG_[i] = fgB_[i] = 0;
                    bgR_[i] = bgG_[i] = bgB_[i] = 0;
                    continue;
                }

                const float aboveUpper = vy - upperY;
                const float belowLower = lowerY - vy;
                const float xEnv = std::exp(-(u * 0.86f) * (u * 0.86f));

                float lidSkin = 0.0f;
                if (aboveUpper > 0.015f) {
                    const float dCrease = aboveUpper - creaseOff * detail::Clamp(1.12f - 0.35f * ua * ua, 0.3f, 1.2f);
                    const float ridgeT = (aboveUpper - creaseOff * 0.52f) / ridgeDenom;
                    const float upperRidge = std::exp(-(ridgeT * ridgeT)) * xEnv;
                    const float creaseTrough = 1.0f - 0.72f * std::exp(-(dCrease * dCrease) / (0.022f * 0.022f));
                    const float browT = (aboveUpper - (creaseOff + 0.14f)) / 0.11f;
                    const float browArch = std::exp(-(browT * browT)) * std::exp(-((u - 0.06f) * 0.78f) * ((u - 0.06f) * 0.78f)) * 0.34f;
                    lidSkin += (upperRidge * 0.56f + browArch) * creaseTrough;
                } else {
                    const float browT = (aboveUpper - (creaseOff + 0.14f)) / 0.11f;
                    if (std::fabs(browT) < 2.6f) {
                        const float dCrease = aboveUpper - creaseOff * detail::Clamp(1.12f - 0.35f * ua * ua, 0.3f, 1.2f);
                        const float creaseTrough = 1.0f - 0.72f * std::exp(-(dCrease * dCrease) / (0.022f * 0.022f));
                        lidSkin += std::exp(-(browT * browT)) * std::exp(-((u - 0.06f) * 0.78f) * ((u - 0.06f) * 0.78f)) * 0.34f * creaseTrough;
                    }
                }

                if (belowLower > 0.01f) {
                    const float bagT = (belowLower - 0.065f) / 0.075f;
                    const float trT  = (belowLower - 0.145f) / 0.024f;
                    lidSkin += std::exp(-(bagT * bagT)) * xEnv * 0.42f * (1.0f - 0.60f * std::exp(-(trT * trT)));
                }

                if (openK < 0.35f && ua < 1.05f) {
                    const float csT = (vy - closedLine) / 0.022f;
                    const float closedSeal = std::exp(-(csT * csT)) * (1.05f - ua) * (1.0f - openK / 0.35f) * 0.65f;
                    if (closedSeal > lidSkin) lidSkin = closedSeal;
                }

                const float ls = detail::Clamp(lidSkin * sockFall, 0.0f, 1.0f);
                if (ls > 0.015f) {
                    const float k0 = (std::min)(ls * 3.2f, 1.0f);
                    const float k1 = std::pow(ls, 1.35f);
                    rOut = 16.0f * k0 + (54.0f + 18.0f * threat_) * k1;
                    gOut = 15.0f * k0 + 51.0f * k1;
                    bOut = 17.0f * k0 + (55.0f + 2.0f * threat_) * k1;
                }

                // Eyelid waterline rims
                float upperRim = 0.0f;
                if (aboveUpper >= -0.008f && aboveUpper < 0.036f && ua < 1.05f) {
                    upperRim = detail::Clamp(1.0f - std::fabs(aboveUpper - 0.014f) / 0.024f, 0.0f, 1.0f);
                }
                float lowerRim = 0.0f;
                if (belowLower >= -0.006f && belowLower < 0.028f && ua < 1.03f) {
                    lowerRim = detail::Clamp(1.0f - std::fabs(belowLower - 0.011f) / 0.020f, 0.0f, 1.0f) * 0.88f;
                }
                const float rimTot = (std::max)(upperRim, lowerRim);
                if (rimTot > 0.18f) {
                    rOut = rOut * (1.0f - rimTot * 0.75f) + 108.0f * (rimTot * 0.85f);
                    gOut = gOut * (1.0f - rimTot * 0.75f) + 102.0f * (rimTot * 0.85f);
                    bOut = bOut * (1.0f - rimTot * 0.75f) + 106.0f * (rimTot * 0.85f);
                    edgeHint = 1;
                }

                // Upper eyelashes
                if (ua < 1.04f && aboveUpper > 0.005f) {
                    const float lashReach = (0.045f + 0.038f * openK) * lashWave_[i] * detail::Clamp(1.05f - ua, 0.0f, 1.0f);
                    if (aboveUpper < lashReach && lashReach > 1e-4f) {
                        const float lv = 1.0f - aboveUpper / lashReach;
                        if (lv > 0.32f) {
                            rOut = (std::max)(rOut * 0.35f, 86.0f * lv);
                            gOut = (std::max)(gOut * 0.35f, 80.0f * lv);
                            bOut = (std::max)(bOut * 0.35f, 84.0f * lv);
                            edgeHint = 2;
                        }
                    }
                }
            } else {
                // --- Interior 3D Eyeball: Sclera, Blood Vessels, Recessed Iris, Pupil & Catchlight ---
                const float distUpper = upperY - vy;
                const float distLower = vy - lowerY;

                float uAo = detail::Clamp(distUpper / 0.165f, 0.0f, 1.0f);
                uAo = uAo * uAo * (3.0f - 2.0f * uAo);
                const float lAo = detail::Clamp(distLower / 0.085f, 0.0f, 1.0f);
                const float cAo = detail::Clamp((1.0f - ua) / 0.18f, 0.0f, 1.0f);
                const float eyelidAo = (0.14f + 0.86f * uAo) * (0.38f + 0.62f * lAo) * (0.35f + 0.65f * cAo);

                const float menT = (distLower - 0.014f) / 0.013f;
                const float meniscus = std::exp(-(menT * menT)) * detail::Clamp(1.0f - ua * 1.08f, 0.0f, 1.0f);

                const float nx = nx_[i];
                const float ny = ny_[i];
                const float nz = nz_[i];

                // 3D inverse gaze rotation into eye-local coordinates
                const float rx   = cy * nx - sy * nz;
                const float rz   = sy * nx + cy * nz;
                const float locX = rx;
                const float locY = cp * ny - sp * rz;
                const float locZ = sp * ny + cp * rz;

                const float alpha = detail::FastAcos(locZ);
                const float theta = detail::FastAtan2(locY, locX);

                // Anterior chamber corneal refraction parallax
                const float vrx   = cy * viewX_[i] - sy * viewZ_[i];
                const float vrz   = sy * viewX_[i] + cy * viewZ_[i];
                const float vlocY = cp * viewY_[i] - sp * vrz;
                const float vlocZ = (std::max)(0.24f, sp * viewY_[i] + cp * vrz);

                const float normA = alpha / (cfg_.irisAngle * 1.15f);
                const float depth = (cfg_.anteriorChamberDepth * 0.65f) * detail::Clamp(1.0f - normA * normA, 0.0f, 1.0f);
                const float invVz = depth / vlocZ;
                const float irisPx = locX - vrx * invVz;
                const float irisPy = locY - vlocY * invVz;

                const float irisR  = std::hypot(irisPx, irisPy);
                const float irisTh = detail::FastAtan2(irisPy, irisPx);
                const float concave = detail::Clamp(0.80f - 0.58f * (irisPx * llocX + irisPy * llocY), 0.32f, 1.30f);

                // Corneal bulge normal & fast integer-power glossy catchlights
                const float corneaMask = detail::Clamp(1.0f - alpha / (cfg_.irisAngle * 1.06f), 0.0f, 1.0f);
                const float bulgeK = 0.36f * corneaMask;
                float bnx = nx + (nx - fx * locZ) * bulgeK;
                float bny = ny + (ny - fy * locZ) * bulgeK;
                float bnz = nz + (nz - fz * locZ) * bulgeK;
                const float bInv = 1.0f / (std::max)(1e-5f, std::sqrt(bnx * bnx + bny * bny + bnz * bnz));
                bnx *= bInv; bny *= bInv; bnz *= bInv;

                const float s1 = detail::Clamp(bnx * (-0.135f) + bny * 0.155f + bnz * 0.9786f, 0.0f, 1.0f);
                float p1 = s1 * s1; p1 *= p1; p1 *= p1; p1 *= p1; // ^16
                const float s1_64  = (p1 * p1) * (p1 * p1);
                const float s1_256 = (s1_64 * s1_64) * (s1_64 * s1_64);
                const float s1_512 = s1_256 * s1_256;

                const float s2 = detail::Clamp(bnx * 0.145f + bny * (-0.130f) + bnz * 0.9808f, 0.0f, 1.0f);
                float p2 = s2 * s2; p2 *= p2; p2 *= p2; p2 *= p2; // ^16
                const float s2_256  = (p2 * p2) * (p2 * p2);
                const float s2_1024 = (s2_256 * s2_256) * (s2_256 * s2_256);

                const float lidSpecMask = detail::Clamp(distUpper / 0.032f, 0.0f, 1.0f);
                catchVal = detail::Clamp((s1_512 * 1.65f + s1_256 * 0.45f + s2_1024 * 1.15f) * lidSpecMask, 0.0f, 1.0f);

                // Sclera & Blood Vessels
                const float alphaNorm = detail::Clamp(alpha / 1.45f, 0.0f, 1.0f);
                const float marble   = SamplePolarLut(scleraMarbleLut_, alphaNorm, theta);
                const float vCalm    = SamplePolarLut(veinCalmLut_, alphaNorm, theta);
                const float vThreat  = SamplePolarLut(veinThreatLut_, alphaNorm, theta);
                const float veinStr  = detail::Clamp(
                    vCalm * (1.05f + 0.45f * threat_) + vThreat * threat_ * (0.80f + 0.35f * pulse),
                    0.0f, 1.0f
                );

                const float kd = keyDiffuse_[i];
                const float sclLum = detail::Clamp(kd * eyelidAo * marble * (1.0f - 0.40f * fresnel_[i]), 0.0f, 1.0f);
                const float crimRim = crimsonRim_[i] * eyelidAo * (0.55f + 0.65f * threat_);

                float sclR = 18.0f + (224.0f - 18.0f) * sclLum + 46.0f * crimRim;
                float sclG = 16.0f + (220.0f - 16.0f) * sclLum +  2.0f * crimRim;
                float sclB = 18.0f + (224.0f - 18.0f) * sclLum +  8.0f * crimRim;

                const float veinLit = veinStr * (0.38f + 0.82f * eyelidAo);
                const float veinKeep = 1.0f - veinStr * 0.84f;
                sclR = sclR * veinKeep + veinRCol * veinLit;
                sclG = sclG * veinKeep + veinGCol * veinLit;
                sclB = sclB * veinKeep + veinBCol * veinLit;

                const float car = caruncleMask_[i];
                if (car > 0.02f) {
                    const float ca = car * (0.45f + 0.55f * eyelidAo);
                    const float ck = 1.0f - car * 0.85f;
                    sclR = sclR * ck + 124.0f * ca;
                    sclG = sclG * ck +  14.0f * ca;
                    sclB = sclB * ck +  26.0f * ca;
                }

                // Iris, Slit Pupil & Inner Ember Glow
                const float pupilMetric = std::hypot(irisPx * slitXScale, irisPy * slitYScale);
                if (irisR < irisOuterR + 0.020f) {
                    const float uIris = detail::Clamp((pupilMetric - pupilR) * invIrisSpan, 0.0f, 1.0f);
                    const float crimFib  = SamplePolarLut(irisCrimsonLut_, uIris, irisTh);
                    const float silvFib  = SamplePolarLut(irisSilverLut_, uIris, irisTh);
                    const float limbusDk = SamplePolarLut(irisLimbusLut_, uIris, irisTh);

                    const float irisIllum = detail::Clamp(concave * eyelidAo * (0.42f + 0.75f * kd), 0.14f, 1.40f);
                    const float silvScale = silvFib * irisIllum * (0.92f - 0.18f * threat_ + 0.16f * hbBoost);
                    const float pupilInside = detail::Smoothstep(pupilR - 0.009f, pupilR + 0.013f, pupilMetric);
                    const float limbusKeep = (1.0f - 0.76f * limbusDk) * pupilInside;

                    float irR = (46.0f * 0.45f + irisBaseR * (crimFib * irisIllum) + 236.0f * silvScale) * limbusKeep;
                    float irG = ( 2.0f * 0.45f + irisBaseG * (crimFib * irisIllum) + 224.0f * silvScale) * limbusKeep;
                    float irB = ( 8.0f * 0.45f + irisBaseB * (crimFib * irisIllum) + 226.0f * silvScale) * limbusKeep;

                    // Subtle smoldering crimson tapetum lucidum glow deep inside the pupil
                    if (emberStrength > 0.01f && pupilInside < 0.95f) {
                        const float emberCore = std::exp(-(pupilMetric * pupilMetric) / (0.045f * 0.045f + 1e-4f));
                        const float emberMask = (1.0f - pupilInside) * (0.45f + 0.55f * emberCore) * emberStrength * eyelidAo;
                        irR += 155.0f * emberMask;
                        irG +=   8.0f * emberMask;
                        irB +=  18.0f * emberMask;
                    }

                    const float irisBlend = 1.0f - detail::Smoothstep(irisOuterR - 0.022f, irisOuterR + 0.013f, irisR);
                    rOut = sclR * (1.0f - irisBlend) + irR * irisBlend;
                    gOut = sclG * (1.0f - irisBlend) + irG * irisBlend;
                    bOut = sclB * (1.0f - irisBlend) + irB * irisBlend;

                    if ((std::fabs(irisR - irisOuterR) < 0.020f) ||
                        (std::fabs(pupilMetric - pupilR) < 0.014f && catchVal < 0.25f)) {
                        edgeHint = 3;
                    }
                } else {
                    rOut = sclR;
                    gOut = sclG;
                    bOut = sclB;
                }

                // 3D Spherical Loader Progress Arc & Tactical/Occult Visor Reticle
                if (loaderState_ == LoaderState::Loading &&
                    irisR > irisOuterR * 1.04f && irisR < irisOuterR * 1.15f) {
                    // Clockwise from 12 o'clock (-irisTh + pi/2)
                    float cwAng = (0.5f * detail::kPi) - irisTh;
                    while (cwAng < 0.0f) cwAng += detail::kTwoPi;
                    while (cwAng >= detail::kTwoPi) cwAng -= detail::kTwoPi;

                    if (cwAng <= progAngle) {
                        const float head = (cwAng > progAngle - 0.22f) ? 1.0f : 0.0f;
                        const float arcBright = (0.75f + 0.25f * head) * (0.55f + 0.45f * eyelidAo);
                        if (head > 0.5f) {
                            rOut = 255.0f * arcBright;
                            gOut = 245.0f * arcBright;
                            bOut = 250.0f * arcBright;
                            forcedGlyph = idxRingHi_;
                        } else {
                            rOut = 245.0f * arcBright;
                            gOut = 22.0f  * arcBright;
                            bOut = 42.0f  * arcBright;
                            forcedGlyph = idxEq_;
                        }
                    } else {
                        // Dim track slot
                        rOut = (std::max)(rOut, 48.0f * eyelidAo);
                        gOut = (std::max)(gOut, 18.0f * eyelidAo);
                        bOut = (std::max)(bOut, 22.0f * eyelidAo);
                        forcedGlyph = idxDot_;
                    }
                } else if (reticleAlpha_ > 0.04f) {
                    // Rotating dashed outer visor ring + cardinal ticks in 3D eye-local space
                    const bool onRing1 = (std::fabs(irisR - irisOuterR * 1.24f) < 0.016f);
                    const bool onTicks = (irisR > irisOuterR * 1.29f && irisR < irisOuterR * 1.44f);
                    if (onRing1) {
                        const float dash = std::sin((irisTh + retSpinA) * 16.0f);
                        if (dash > 0.18f) {
                            const float k = reticleAlpha_ * (0.45f + 0.55f * eyelidAo);
                            rOut = rOut * (1.0f - k * 0.7f) + 235.0f * k;
                            gOut = gOut * (1.0f - k * 0.7f) + (loaderState_ == LoaderState::Loading ? 210.0f : 22.0f) * k;
                            bOut = bOut * (1.0f - k * 0.7f) + (loaderState_ == LoaderState::Loading ? 220.0f : 42.0f) * k;
                            forcedGlyph = (dash > 0.65f) ? idxRingLo_ : idxDash_;
                        }
                    } else if (onTicks) {
                        const float tick = std::cos((irisTh + retSpinB) * 4.0f);
                        if (tick > 0.965f) {
                            const float k = reticleAlpha_ * (0.55f + 0.45f * eyelidAo);
                            rOut = rOut * (1.0f - k * 0.7f) + 245.0f * k;
                            gOut = gOut * (1.0f - k * 0.7f) + 235.0f * k;
                            bOut = bOut * (1.0f - k * 0.7f) + 240.0f * k;
                            forcedGlyph = idxStar_;
                        }
                    }
                }

                // Wet tear meniscus & bright pure-white corneal catchlights (+ Success flash)
                const float specTot = detail::Clamp(
                    catchVal * (1.0f + 1.2f * successFlash) + meniscus * 0.36f + successFlash * 0.35f,
                    0.0f, 1.0f
                );
                if (specTot > 0.001f) {
                    const float sk = 1.0f - specTot * 0.75f;
                    const float sa = 255.0f * (specTot * 1.08f);
                    rOut = rOut * sk + sa;
                    gOut = gOut * sk + sa;
                    bOut = bOut * sk + sa;
                }
            }

            rOut = detail::Clamp(rOut, 0.0f, 255.0f);
            gOut = detail::Clamp(gOut, 0.0f, 255.0f);
            bOut = detail::Clamp(bOut, 0.0f, 255.0f);

            const float luma = (0.46f * rOut + 0.38f * gOut + 0.16f * bOut) * (1.0f / 255.0f);
            const float effLuma = (std::max)(luma, (rOut * (1.0f / 255.0f)) * 0.68f);

            if (effLuma <= 0.016f && forcedGlyph == 0) {
                glyphIdx_[i] = 0;
                fgR_[i] = fgG_[i] = fgB_[i] = 0;
                bgR_[i] = bgG_[i] = bgB_[i] = 0;
                continue;
            }

            const float dithered = detail::Clamp(effLuma + bayerDither_[i] * 0.032f, 0.018f, 1.0f);
            const int rampPos = detail::ClampInt(static_cast<int>(dithered * (nRamp - 1) + 0.5f), 0, nRamp - 1);
            int gIdx = (forcedGlyph != 0) ? forcedGlyph : rampIndices_[static_cast<size_t>(rampPos)];

            // Directional ASCII contour overrides
            if (forcedGlyph == 0) {
                if (edgeHint == 1) {
                    const bool isUpper = (vy >= 0.0f);
                    if (u < -0.34f)      gIdx = isUpper ? idxSlash_  : idxBslash_;
                    else if (u > 0.34f)  gIdx = isUpper ? idxBslash_ : idxSlash_;
                    else                 gIdx = isUpper ? idxEq_     : idxUnder_;
                } else if (edgeHint == 2) {
                    if (u <= -0.28f)           gIdx = idxBslash_;
                    else if (u >= 0.28f)       gIdx = idxSlash_;
                    else if (std::fabs(u) < 0.18f) gIdx = idxCaret_;
                    else                       gIdx = idxPipe_;
                } else if (edgeHint == 3 && effLuma > 0.08f) {
                    gIdx = (effLuma > 0.38f) ? idxRingHi_ : idxRingLo_;
                }
            }

            glyphIdx_[i] = gIdx;
            fgR_[i] = static_cast<uint8_t>(detail::Clamp(rOut * 1.14f, 0.0f, 255.0f));
            fgG_[i] = static_cast<uint8_t>(detail::Clamp(gOut * 1.14f, 0.0f, 255.0f));
            fgB_[i] = static_cast<uint8_t>(detail::Clamp(bOut * 1.14f, 0.0f, 255.0f));

            const float crimExcess = (std::max)(0.0f, rOut - gOut * 1.8f);
            float bgRf = crimExcess * (0.09f + 0.07f * threat_);
            float bgGf = 0.0f;
            float bgBf = crimExcess * 0.015f;
            if (catchVal > 0.45f) {
                bgRf += 34.0f * catchVal;
                bgGf += 34.0f * catchVal;
                bgBf += 38.0f * catchVal;
            }
            bgR_[i] = static_cast<uint8_t>(detail::Clamp(bgRf, 0.0f, 255.0f));
            bgG_[i] = static_cast<uint8_t>(detail::Clamp(bgGf, 0.0f, 255.0f));
            bgB_[i] = static_cast<uint8_t>(detail::Clamp(bgBf, 0.0f, 255.0f));
        }
    }

    // ------------------------------------------------------------------------
    // Gothic Crimson Glitch / Overdrive Post-Processor
    // ------------------------------------------------------------------------
    void ApplyGlitch() noexcept {
        static constexpr const char* kTags[] = {
            "//OVRDRV::0xDEAD",
            "ERR_OCULAR_SYNC",
            "[THREAT_LOCK]",
            "SIG_CRIMSON_99",
            ">>GAZE_BREACH<<",
            "0x00FF1428 //",
            "VESSEL_SURGE",
        };

        const float gi = (std::min)(1.0f, glitchIntensity_);
        const int poolN = static_cast<int>(glitchPool_.size());

        // 1. Chromatic Red-Channel Horizontal Ghost Split
        if (gi > 0.18f) {
            int shift = 1 + static_cast<int>(gi * 4.0f + 0.5f);
            if (glitchRng_.NextFloat() < 0.5f) shift = -shift;

            for (int r = 0; r < rows_; ++r) {
                const int rowOff = r * cols_;
                for (int c = 0; c < cols_; ++c) {
                    const int dst = rowOff + c;
                    if (glyphIdx_[dst] != 0) continue;
                    int srcCol = (c - shift) % cols_;
                    if (srcCol < 0) srcCol += cols_;
                    const uint8_t redGhost = fgR_[rowOff + srcCol];
                    if (redGhost > 65u && glitchRng_.NextFloat() < (0.28f * gi)) {
                        glyphIdx_[dst] = glitchPool_[glitchRng_.RangeInt(0, poolN - 1)];
                        fgR_[dst] = static_cast<uint8_t>((redGhost * 217u) >> 8);
                        fgG_[dst] = 6u;
                        fgB_[dst] = 18u;
                    }
                }
            }
        }

        // 2. Horizontal Scanline Tear Displacement & Character Corruption
        const int nSlices = 1 + static_cast<int>(gi * 8.0f);
        std::vector<int> tmpG(static_cast<size_t>(cols_));
        std::vector<uint8_t> tmpFR(static_cast<size_t>(cols_)), tmpFG(static_cast<size_t>(cols_)), tmpFB(static_cast<size_t>(cols_));
        std::vector<uint8_t> tmpBR(static_cast<size_t>(cols_)), tmpBG(static_cast<size_t>(cols_)), tmpBB(static_cast<size_t>(cols_));

        for (int s = 0; s < nSlices; ++s) {
            if (glitchRng_.NextFloat() > (0.45f + 0.55f * gi)) continue;
            const int r0 = glitchRng_.RangeInt(1, (std::max)(1, rows_ - 4));
            const int bh = glitchRng_.RangeInt(1, (std::max)(2, static_cast<int>(2 + gi * 3.5f)));
            const int r1 = (std::min)(rows_, r0 + bh);
            const int maxShift = (std::max)(2, static_cast<int>(3 + gi * 16.0f));
            int dx = glitchRng_.RangeInt(-maxShift, maxShift);
            if (dx == 0) dx = 3;

            for (int r = r0; r < r1; ++r) {
                const int rowOff = r * cols_;
                for (int c = 0; c < cols_; ++c) {
                    int sc = (c - dx) % cols_;
                    if (sc < 0) sc += cols_;
                    const int si = rowOff + sc;
                    tmpG[c]  = glyphIdx_[si];
                    tmpFR[c] = fgR_[si]; tmpFG[c] = fgG_[si]; tmpFB[c] = fgB_[si];
                    tmpBR[c] = bgR_[si]; tmpBG[c] = bgG_[si]; tmpBB[c] = bgB_[si];
                }
                for (int c = 0; c < cols_; ++c) {
                    const int di = rowOff + c;
                    glyphIdx_[di] = tmpG[c];
                    fgR_[di] = tmpFR[c]; fgG_[di] = tmpFG[c]; fgB_[di] = tmpFB[c];
                    bgR_[di] = tmpBR[c]; bgG_[di] = tmpBG[c]; bgB_[di] = tmpBB[c];

                    if (glitchRng_.NextFloat() < (0.14f + 0.34f * gi) &&
                        (glyphIdx_[di] != 0 || glitchRng_.NextFloat() < (0.16f * gi))) {
                        glyphIdx_[di] = glitchPool_[glitchRng_.RangeInt(0, poolN - 1)];
                        if (glitchRng_.NextFloat() < 0.18f) {
                            fgR_[di] = 248u; fgG_[di] = 244u; fgB_[di] = 248u;
                        } else {
                            fgR_[di] = 250u; fgG_[di] = 16u;  fgB_[di] = 38u;
                            bgR_[di] = 28u;  bgG_[di] = 0u;   bgB_[di] = 5u;
                        }
                    }
                }
            }
        }

        // 3. Localized Static Noise Bursts
        if (gi > 0.25f && glitchRng_.NextFloat() < (0.45f + 0.50f * gi) && cols_ > 30) {
            const int nBursts = 1 + static_cast<int>(gi * 3.0f);
            for (int b = 0; b < nBursts; ++b) {
                const int br = glitchRng_.RangeInt(1, (std::max)(1, rows_ - 3));
                const int bc = glitchRng_.RangeInt(1, (std::max)(1, cols_ - 26));
                const int bh = glitchRng_.RangeInt(1, 2);
                const int bw = glitchRng_.RangeInt(8, (std::min)(24, cols_ - bc));
                for (int r = br; r < (std::min)(rows_, br + bh); ++r) {
                    for (int c = bc; c < bc + bw; ++c) {
                        if (glitchRng_.NextFloat() < (0.45f + 0.40f * gi)) {
                            const int di = r * cols_ + c;
                            glyphIdx_[di] = glitchPool_[glitchRng_.RangeInt(0, poolN - 1)];
                            if (glitchRng_.NextFloat() < 0.78f) {
                                fgR_[di] = 225u; fgG_[di] = 14u;  fgB_[di] = 32u;
                            } else {
                                fgR_[di] = 175u; fgG_[di] = 170u; fgB_[di] = 175u;
                            }
                            bgR_[di] = 18u; bgG_[di] = 0u; bgB_[di] = 3u;
                        }
                    }
                }
            }
        }

        // 4. Peripheral Gothic Telemetry Stamp during Overdrive
        if (gi > 0.42f && glitchRng_.NextFloat() < 0.65f && cols_ > 36 && rows_ > 12) {
            const char* tag = kTags[glitchRng_.RangeInt(0, 6)];
            const int len = static_cast<int>(std::strlen(tag));
            const int tr = (glitchRng_.NextFloat() < 0.5f)
                ? glitchRng_.RangeInt(2, 4)
                : glitchRng_.RangeInt(rows_ - 5, rows_ - 3);
            const int tc = (glitchRng_.NextFloat() < 0.5f)
                ? glitchRng_.RangeInt(2, 5)
                : glitchRng_.RangeInt((std::max)(2, cols_ - len - 5), (std::max)(2, cols_ - len - 2));
            const uint8_t brVal = (glitchRng_.NextFloat() < 0.7f) ? 235u : 145u;

            for (int k = 0; k < len; ++k) {
                const int col = tc + k;
                if (col >= 0 && col < cols_) {
                    const int di = tr * cols_ + col;
                    const int mapped = charToIdx_[static_cast<uint8_t>(tag[k])];
                    glyphIdx_[di] = (mapped > 0) ? mapped : idxRingHi_;
                    fgR_[di] = brVal; fgG_[di] = 14u; fgB_[di] = 30u;
                    bgR_[di] = 18u;   bgG_[di] = 0u;  bgB_[di] = 4u;
                }
            }
        }
    }

    // ------------------------------------------------------------------------
    // Post-Atmosphere: Wake-Up Sweep, Peripheral Matrix, Phosphor Trail,
    // Breathing Vignette & Success Dissolve Wave
    // ------------------------------------------------------------------------
    void ApplyPostAtmosphere(float dt) noexcept {
        const size_t n = static_cast<size_t>(cols_ * rows_);
        const int poolN = static_cast<int>(glitchPool_.size());

        // 1. Peripheral ASCII Matrix (subtle drifting hex/runes in outer void near cursor/threat)
        if (cfg_.enablePeripheralMatrix && cols_ > 36 && rows_ > 14 && dissolveProgress_ < 0.5f) {
            const float matrixProb = 0.08f + 0.42f * threat_ + (loaderState_ == LoaderState::Loading ? 0.25f : 0.0f);
            if (glitchRng_.NextFloat() < matrixProb) {
                const int count = 1 + static_cast<int>(threat_ * 3.0f);
                const int cxBias = detail::ClampInt(
                    static_cast<int>((0.5f + 0.38f * detail::Clamp(cursorDirX_, -1.0f, 1.0f)) * cols_),
                    4, cols_ - 12
                );
                const int cyBias = detail::ClampInt(
                    static_cast<int>((0.5f - 0.38f * detail::Clamp(cursorDirY_, -1.0f, 1.0f)) * rows_),
                    2, rows_ - 3
                );
                for (int k = 0; k < count; ++k) {
                    const int r = detail::ClampInt(cyBias + glitchRng_.RangeInt(-10, 10), 1, rows_ - 2);
                    const int c = detail::ClampInt(cxBias + glitchRng_.RangeInt(-24, 24), 2, cols_ - 10);
                    const int di = r * cols_ + c;
                    if (glyphIdx_[di] == 0) {
                        static constexpr const char* kHex = "0123456789ABCDEF";
                        char buf[6];
                        buf[0] = '0';
                        buf[1] = 'x';
                        buf[2] = kHex[glitchRng_.RangeInt(0, 15)];
                        buf[3] = kHex[glitchRng_.RangeInt(0, 15)];
                        buf[4] = '\0';
                        for (int j = 0; j < 4 && (c + j) < cols_; ++j) {
                            const int idx = di + j;
                            if (glyphIdx_[idx] == 0) {
                                const int m = charToIdx_[static_cast<uint8_t>(buf[j])];
                                glyphIdx_[idx] = (m > 0) ? m : idxDot_;
                                const uint8_t lum = static_cast<uint8_t>(68 + static_cast<int>(85.0f * threat_));
                                fgR_[idx] = lum;
                                fgG_[idx] = static_cast<uint8_t>(8 + static_cast<int>(12.0f * (1.0f - threat_)));
                                fgB_[idx] = static_cast<uint8_t>(16 + static_cast<int>(14.0f * threat_));
                            }
                        }
                    }
                }
            }
        }

        // 2. Wake-Up Boot Scanline Sweep
        if (wakeActive_) {
            const float wu = wakeTimer_ / wakeDuration_;
            if (wu < 0.72f) {
                const int scanRow = detail::ClampInt(static_cast<int>((wu / 0.72f) * rows_), 0, rows_ - 1);
                for (int dr = -1; dr <= 0; ++dr) {
                    const int r = scanRow + dr;
                    if (r < 0 || r >= rows_) continue;
                    const int rowOff = r * cols_;
                    const bool isHead = (dr == 0);
                    for (int c = 0; c < cols_; ++c) {
                        const int di = rowOff + c;
                        if (isHead && ((c + static_cast<int>(frameCount_)) % 5 != 0)) {
                            glyphIdx_[di] = (c % 7 == 0) ? idxStar_ : idxDash_;
                            fgR_[di] = 235u; fgG_[di] = 18u; fgB_[di] = 36u;
                            bgR_[di] = 22u;  bgG_[di] = 0u;  bgB_[di] = 4u;
                        }
                    }
                }
            }
        }

        // 3. CRT Crimson Phosphor Persistence Trail + Breathing Crimson Vignette + Success Dissolve
        const float trailDecay = cfg_.enablePhosphorTrail ? std::exp(-dt * 12.5f) : 0.0f;
        const float vigPulse = cfg_.enableVignette
            ? (0.12f * threat_ + 0.08f * heartbeatVal_ * (0.25f + threat_) + (loaderState_ == LoaderState::Loading ? 0.14f : 0.0f))
            : 0.0f;
        const bool doDissolve = (dissolveProgress_ > 0.001f);

        for (int r = 0; r < rows_; ++r) {
            const float ny = (static_cast<float>(r) / static_cast<float>((std::max)(1, rows_ - 1))) * 2.0f - 1.0f;
            const float ny2 = ny * ny;
            const int rowOff = r * cols_;

            for (int c = 0; c < cols_; ++c) {
                const size_t i = static_cast<size_t>(rowOff + c);

                // Success ASCII dissolve wave (sweeps radially outward)
                if (doDissolve) {
                    const float nx = (static_cast<float>(c) / static_cast<float>((std::max)(1, cols_ - 1))) * 2.0f - 1.0f;
                    const float rad = std::hypot(nx * 0.85f, ny) * 0.72f;
                    const float thresh = dissolveProgress_ * 1.45f - rad + bayerDither_[i] * 0.24f;
                    if (thresh > 0.28f) {
                        glyphIdx_[i] = 0;
                        fgR_[i] = fgG_[i] = fgB_[i] = 0;
                        bgR_[i] = bgG_[i] = bgB_[i] = 0;
                        trailR_[i] = trailG_[i] = trailB_[i] = 0.0f;
                        continue;
                    } else if (thresh > 0.12f && glyphIdx_[i] != 0) {
                        glyphIdx_[i] = glitchPool_[static_cast<int>(i + frameCount_) % poolN];
                        fgR_[i] = 240u; fgG_[i] = 24u; fgB_[i] = 44u;
                    }
                }

                // Phosphor persistence
                if (cfg_.enablePhosphorTrail) {
                    const float curR = static_cast<float>(fgR_[i]);
                    const float curG = static_cast<float>(fgG_[i]);
                    const float curB = static_cast<float>(fgB_[i]);
                    const float decR = trailR_[i] * trailDecay;
                    const float decG = trailG_[i] * (trailDecay * 0.72f); // Warm crimson phosphor shift
                    const float decB = trailB_[i] * (trailDecay * 0.78f);

                    if (glyphIdx_[i] == 0 && decR > 26.0f && trailGlyph_[i] != 0) {
                        glyphIdx_[i] = trailGlyph_[i];
                        fgR_[i] = static_cast<uint8_t>(detail::Clamp(decR, 0.0f, 255.0f));
                        fgG_[i] = static_cast<uint8_t>(detail::Clamp(decG * 0.55f, 0.0f, 255.0f));
                        fgB_[i] = static_cast<uint8_t>(detail::Clamp(decB * 0.65f, 0.0f, 255.0f));
                        trailR_[i] = decR;
                        trailG_[i] = decG;
                        trailB_[i] = decB;
                    } else {
                        if (curR >= decR || glyphIdx_[i] != 0) {
                            trailGlyph_[i] = glyphIdx_[i];
                            trailR_[i] = (std::max)(curR, decR);
                            trailG_[i] = (std::max)(curG, decG);
                            trailB_[i] = (std::max)(curB, decB);
                        } else {
                            trailR_[i] = decR;
                            trailG_[i] = decG;
                            trailB_[i] = decB;
                        }
                    }
                }

                // Breathing Crimson Border Vignette
                if (vigPulse > 0.015f) {
                    const float nx = (static_cast<float>(c) / static_cast<float>((std::max)(1, cols_ - 1))) * 2.0f - 1.0f;
                    const float edgeDist = (std::max)(0.0f, (nx * nx * 0.65f + ny2 * 0.85f) - 0.55f);
                    if (edgeDist > 0.0f) {
                        const float v = (std::min)(1.0f, edgeDist * 1.4f) * vigPulse;
                        const int addR = static_cast<int>(v * 42.0f);
                        const int addB = static_cast<int>(v * 7.0f);
                        bgR_[i] = static_cast<uint8_t>((std::min)(255, static_cast<int>(bgR_[i]) + addR));
                        bgB_[i] = static_cast<uint8_t>((std::min)(255, static_cast<int>(bgB_[i]) + addB));
                    }
                }
            }
        }
        (void)n;
    }

    // ------------------------------------------------------------------------
    // Ultra-Fast SWAR Glyph Atlas Rasterizer + Branchless CRT Scanlines
    // ------------------------------------------------------------------------
    void RasterizePixels(bool rgbaOrder) noexcept {
        const int outW = PixelWidth();
        uint32_t* fb = pixels_.data();
        const bool scanlines = cfg_.enableScanlines;

        for (int r = 0; r < rows_; ++r) {
            const int cellRowOff = r * cols_;
            uint32_t* rowBase = fb + static_cast<size_t>(r * kCellH * outW);

            for (int c = 0; c < cols_; ++c) {
                const int ci = cellRowOff + c;
                const int gi = glyphIdx_[ci];
                uint32_t* cellDst = rowBase + static_cast<size_t>(c * kCellW);

                const uint32_t bR = bgR_[ci], bG = bgG_[ci], bB = bgB_[ci];
                const uint32_t bgPacked = rgbaOrder
                    ? (0xFF000000u | (bB << 16) | (bG << 8) | bR)
                    : (0xFF000000u | (bR << 16) | (bG << 8) | bB);
                const uint32_t bgOdd = scanlines
                    ? (bgPacked - ((bgPacked & 0x00F8F8F8u) >> 3))
                    : bgPacked;

                // Fast path for empty void / solid background cells
                if (gi == 0) {
                    const uint64_t pairEven = (static_cast<uint64_t>(bgPacked) << 32) | bgPacked;
                    const uint64_t pairOdd  = (static_cast<uint64_t>(bgOdd) << 32) | bgOdd;
                    for (int y = 0; y < kCellH; ++y) {
                        const uint64_t p64 = (y & 1) ? pairOdd : pairEven;
                        auto* dst64 = reinterpret_cast<uint64_t*>(cellDst + y * outW);
                        dst64[0] = p64;
                        dst64[1] = p64;
                        dst64[2] = p64;
                        dst64[3] = p64;
                    }
                    continue;
                }

                const uint32_t fR = fgR_[ci], fG = fgG_[ci], fB = fgB_[ci];
                const uint32_t fgPacked = rgbaOrder
                    ? (0xFF000000u | (fB << 16) | (fG << 8) | fR)
                    : (0xFF000000u | (fR << 16) | (fG << 8) | fB);

                const uint8_t* glyphMask = &atlas_[static_cast<size_t>(gi * kCellH * kCellW)];

                for (int y = 0; y < kCellH; ++y) {
                    uint32_t* dstLine = cellDst + y * outW;
                    const uint8_t* maskLine = glyphMask + y * kCellW;
                    if (scanlines && (y & 1)) {
                        for (int x = 0; x < kCellW; ++x) {
                            const uint32_t px = detail::SwarBlend(fgPacked, bgPacked, maskLine[x]);
                            dstLine[x] = px - ((px & 0x00F8F8F8u) >> 3); // 87.5% CRT scanline
                        }
                    } else {
                        for (int x = 0; x < kCellW; ++x) {
                            dstLine[x] = detail::SwarBlend(fgPacked, bgPacked, maskLine[x]);
                        }
                    }
                }
            }
        }
    }
};

} // namespace oculus
