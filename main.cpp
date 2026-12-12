// ============================================================================
//  capture_demo — DXGI-захват + YOLO (ONNX Runtime / DirectML) + D2D оверлей + aim.
//
//  Потоковая модель (3 потока, zero-copy swap каналов):
//    [захват]   Desktop Duplication (BGRA) -> swap в FrameChannel
//    [инференс] берёт самый свежий кадр -> YOLO (SSSE3 + DML) -> трекинг + aim
//               (наведение сразу по готовности детекции) -> RenderState в DetChannel
//    [main]     Win32 сообщения + D2D/DirectComposition оверлей + ImGui меню
//
//  Клавиши: N  — открыть/закрыть меню настроек
//           F8 — выход (конфиг сохраняется в f6.cfg рядом с exe)
// ============================================================================

#include "ScreenCapture.h"
#include "YoloDetector.h"
#include "Loader.h"
#include "Overlay.h"
#include "Menu.h"
#include "Settings.h"

#include <opencv2/core.hpp>

#include <Windows.h>
#include <chrono>
#include <memory>
#include <string>
#include <vector>
#include <cwchar>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>

constexpr float AIM_SWITCH_HYST = 0.70f;  // гистерезис переключения цели
constexpr bool  FORCE_CPU       = false;  // false = пробуем DirectML; фолбэк на CPU

// --- разделяемые между потоками параметры (обновляются в main, читаются в infThread) ---
struct SharedAimParams
{
    std::atomic<bool>  aimEnabled  { true  };
    std::atomic<bool>  alwaysOn    { false };
    std::atomic<bool>  stickyLock  { true  };
    std::atomic<int>   headMode    { 0     };
    std::atomic<float> confThresh  { 0.30f };
    std::atomic<float> iouThresh   { 0.45f };
    std::atomic<float> headFrac    { 0.30f };
    std::atomic<float> headConf    { 0.55f };
    std::atomic<float> smoothness  { 0.15f };
    std::atomic<float> aimStrength { 0.15f };
    std::atomic<float> aimDeadzone { 8.0f  };
    std::atomic<float> aimMaxStep  { 25.0f };
    std::atomic<int>   aimFov      { 400   };
    std::atomic<int>   detMaxFps   { 120   };
    std::atomic<int>   aimKey1     { VK_LBUTTON  };
    std::atomic<int>   aimKey2     { VK_LMENU    };
    std::atomic<bool>  showHeadBoxes { true      };
    std::atomic<bool>  menuVisible { false };
};

static SharedAimParams gParams;

// Нормализация и проверка клавиш бинда (отсекает фантомные IME/драйверные VK и системные хоткеи).
static int SanitizeBindKey(int vk)
{
    if (vk <= 0) return 0;
    if (vk == VK_MENU)    vk = VK_LMENU;
    if (vk == VK_SHIFT)   vk = VK_LSHIFT;
    if (vk == VK_CONTROL) vk = VK_LCONTROL;

    if (vk == 'N' || vk == VK_INSERT || vk == VK_F8 ||
        vk == VK_ESCAPE || vk == VK_DELETE || vk == VK_BACK)
        return 0;

    switch (vk)
    {
    case VK_LBUTTON: case VK_RBUTTON: case VK_MBUTTON:
    case VK_XBUTTON1: case VK_XBUTTON2:
    case VK_LSHIFT: case VK_RSHIFT:
    case VK_LCONTROL: case VK_RCONTROL:
    case VK_LMENU: case VK_RMENU:
    case VK_TAB: case VK_SPACE: case VK_CAPITAL: case VK_RETURN:
    case VK_PRIOR: case VK_NEXT: case VK_END: case VK_HOME:
    case VK_LEFT: case VK_UP: case VK_RIGHT: case VK_DOWN:
    case VK_MULTIPLY: case VK_ADD: case VK_SUBTRACT: case VK_DECIMAL: case VK_DIVIDE:
    case VK_OEM_1: case VK_OEM_PLUS: case VK_OEM_COMMA: case VK_OEM_MINUS:
    case VK_OEM_PERIOD: case VK_OEM_2: case VK_OEM_3:
    case VK_OEM_4: case VK_OEM_5: case VK_OEM_6: case VK_OEM_7:
        return vk;
    default:
        break;
    }
    if (vk >= '0' && vk <= '9') return vk;
    if (vk >= 'A' && vk <= 'Z') return vk;
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return vk;
    if (vk >= VK_F1 && vk <= VK_F12) return vk;
    return 0;
}

static bool IsBindDown(int vk)
{
    if (vk <= 0) return false;
    if (vk == VK_MENU)
        return ((GetAsyncKeyState(VK_MENU)  & 0x8000) != 0) ||
               ((GetAsyncKeyState(VK_LMENU) & 0x8000) != 0) ||
               ((GetAsyncKeyState(VK_RMENU) & 0x8000) != 0);
    if (vk == VK_SHIFT)
        return ((GetAsyncKeyState(VK_SHIFT)  & 0x8000) != 0) ||
               ((GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0) ||
               ((GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0);
    if (vk == VK_CONTROL)
        return ((GetAsyncKeyState(VK_CONTROL)  & 0x8000) != 0) ||
               ((GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0) ||
               ((GetAsyncKeyState(VK_RCONTROL) & 0x8000) != 0);
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

static void SyncParamsFromSettings(const AimSettings& s, bool menuVisible)
{
    gParams.aimEnabled.store(s.aimEnabled,   std::memory_order_relaxed);
    gParams.alwaysOn.store(s.alwaysOn,       std::memory_order_relaxed);
    gParams.stickyLock.store(s.stickyLock,   std::memory_order_relaxed);
    gParams.headMode.store(s.headMode,       std::memory_order_relaxed);
    gParams.headFrac.store(s.headFrac,       std::memory_order_relaxed);
    gParams.headConf.store(s.headConf,       std::memory_order_relaxed);
    gParams.smoothness.store(s.smoothness,   std::memory_order_relaxed);
    gParams.aimStrength.store(s.aimStrength, std::memory_order_relaxed);
    gParams.aimDeadzone.store(s.aimDeadzone, std::memory_order_relaxed);
    gParams.aimMaxStep.store(s.aimMaxStep,   std::memory_order_relaxed);
    gParams.aimFov.store(s.aimFov,           std::memory_order_relaxed);
    gParams.detMaxFps.store(s.detMaxFps,     std::memory_order_relaxed);
    gParams.aimKey1.store(s.aimKey1,         std::memory_order_relaxed);
    gParams.aimKey2.store(s.aimKey2,         std::memory_order_relaxed);
    gParams.showHeadBoxes.store(s.showHeadBoxes, std::memory_order_relaxed);
    gParams.menuVisible.store(menuVisible,   std::memory_order_relaxed);
}

// --- пути рядом с exe ---
static std::string ExeDir()
{
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    std::string s;
    if (n > 0 && n < MAX_PATH) s.assign(buf, n);
    size_t pos = s.find_last_of("\\/");
    return (pos == std::string::npos) ? std::string() : s.substr(0, pos + 1);
}

static std::string ConfigPath()
{
    return ExeDir() + "f6.cfg";
}

static void LoadConfig(AimSettings& s)
{
    std::string path = ConfigPath();
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "r") != 0 || !f) return;
    char line[256];
    while (fgets(line, sizeof(line), f))
    {
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char* key = line;
        char* val = eq + 1;
        val[strcspn(val, "\r\n")] = '\0';
        if      (!strcmp(key, "aimEnabled"))    s.aimEnabled    = atoi(val) != 0;
        else if (!strcmp(key, "stickyLock"))    s.stickyLock    = atoi(val) != 0;
        else if (!strcmp(key, "headMode"))      s.headMode      = std::clamp(atoi(val), 0, 2);
        else if (!strcmp(key, "headFrac"))      s.headFrac      = std::clamp((float)atof(val), AimSettings::HD_MIN, AimSettings::HD_MAX);
        else if (!strcmp(key, "headConf"))      s.headConf      = std::clamp((float)atof(val), AimSettings::HC_MIN, AimSettings::HC_MAX);
        else if (!strcmp(key, "smoothness"))    s.smoothness    = std::clamp((float)atof(val), AimSettings::SM_MIN, AimSettings::SM_MAX);
        else if (!strcmp(key, "aimStrength"))   s.aimStrength   = std::clamp((float)atof(val), AimSettings::ST_MIN, AimSettings::ST_MAX);
        else if (!strcmp(key, "aimDeadzone"))   s.aimDeadzone   = std::clamp((float)atof(val), AimSettings::DZ_MIN, AimSettings::DZ_MAX);
        else if (!strcmp(key, "aimMaxStep"))    s.aimMaxStep    = std::clamp((float)atof(val), AimSettings::MS_MIN, AimSettings::MS_MAX);
        else if (!strcmp(key, "aimFov"))        s.aimFov        = std::clamp(atoi(val), AimSettings::AIMFOV_MIN, AimSettings::AIMFOV_MAX);
        else if (!strcmp(key, "detMaxFps"))     s.detMaxFps     = std::clamp(atoi(val), AimSettings::DETFPS_MIN, AimSettings::DETFPS_MAX);
        else if (!strcmp(key, "uiMaxFps"))      s.uiMaxFps      = std::clamp(atoi(val), AimSettings::UIFPS_MIN,  AimSettings::UIFPS_MAX);
        else if (!strcmp(key, "grabFocus"))     s.grabFocus     = atoi(val) != 0;
        else if (!strcmp(key, "showCrosshair")) s.showCrosshair = atoi(val) != 0;
        else if (!strcmp(key, "showBoxes"))     s.showBoxes     = atoi(val) != 0;
        else if (!strcmp(key, "showHeadBoxes")) s.showHeadBoxes = atoi(val) != 0;
        else if (!strcmp(key, "showLine"))      s.showLine      = atoi(val) != 0;
        else if (!strcmp(key, "showLog"))       s.showLog       = atoi(val) != 0;
        else if (!strcmp(key, "showFov"))       s.showFov       = atoi(val) != 0;
        else if (!strcmp(key, "aimKey1"))          s.aimKey1          = SanitizeBindKey(atoi(val));
        else if (!strcmp(key, "aimKey2"))          s.aimKey2          = SanitizeBindKey(atoi(val));
        else if (!strcmp(key, "alwaysOnKey"))      s.alwaysOnKey      = SanitizeBindKey(atoi(val));
        else if (!strcmp(key, "quickSwapEnabled")) s.quickSwapEnabled = atoi(val) != 0;
        else if (!strcmp(key, "quickSwapKey"))     s.quickSwapKey     = SanitizeBindKey(atoi(val));
        else if (!strcmp(key, "swapSlot1"))        s.swapSlot1        = SanitizeBindKey(atoi(val));
        else if (!strcmp(key, "swapSlot2"))        s.swapSlot2        = SanitizeBindKey(atoi(val));
        else if (!strcmp(key, "conf"))             gParams.confThresh.store(std::clamp((float)atof(val), 0.05f, 0.95f));
        else if (!strcmp(key, "iou"))              gParams.iouThresh.store(std::clamp((float)atof(val),  0.10f, 0.85f));
    }
    fclose(f);

    // Защита от битых/дублирующихся биндов из старых конфигов и безопасный старт без автотяги мыши.
    s.alwaysOn     = false;
    s.aimKey1      = SanitizeBindKey(s.aimKey1);
    s.aimKey2      = SanitizeBindKey(s.aimKey2);
    s.alwaysOnKey  = SanitizeBindKey(s.alwaysOnKey);
    s.quickSwapKey = SanitizeBindKey(s.quickSwapKey);
    s.swapSlot1    = SanitizeBindKey(s.swapSlot1);
    s.swapSlot2    = SanitizeBindKey(s.swapSlot2);
    if (s.alwaysOnKey > 0)
    {
        if (s.aimKey1 == s.alwaysOnKey)      s.aimKey1 = 0;
        if (s.aimKey2 == s.alwaysOnKey)      s.aimKey2 = 0;
        if (s.quickSwapKey == s.alwaysOnKey) s.quickSwapKey = 0;
        if (s.swapSlot1 == s.alwaysOnKey)    s.swapSlot1 = 0;
        if (s.swapSlot2 == s.alwaysOnKey)    s.swapSlot2 = 0;
    }
    if (s.aimKey1 > 0)
    {
        if (s.aimKey2 == s.aimKey1)   s.aimKey2 = 0;
        if (s.swapSlot1 == s.aimKey1) s.swapSlot1 = 0;
        if (s.swapSlot2 == s.aimKey1) s.swapSlot2 = 0;
    }
    if (s.aimKey2 > 0)
    {
        if (s.swapSlot1 == s.aimKey2) s.swapSlot1 = 0;
        if (s.swapSlot2 == s.aimKey2) s.swapSlot2 = 0;
    }
    if (s.quickSwapKey > 0)
    {
        if (s.quickSwapKey == s.aimKey1 || s.quickSwapKey == s.aimKey2)
            s.quickSwapKey = 0;
        if (s.swapSlot1 == s.quickSwapKey) s.swapSlot1 = 0;
        if (s.swapSlot2 == s.quickSwapKey) s.swapSlot2 = 0;
    }
    if (s.swapSlot1 > 0 && s.swapSlot2 == s.swapSlot1)
        s.swapSlot2 = 0;
}

static void SaveConfig(const AimSettings& s)
{
    std::string path = ConfigPath();
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "w") != 0 || !f) return;
    fprintf(f, "aimEnabled=%d\n",       s.aimEnabled ? 1 : 0);
    fprintf(f, "stickyLock=%d\n",       s.stickyLock ? 1 : 0);
    fprintf(f, "headMode=%d\n",         s.headMode);
    fprintf(f, "headFrac=%.3f\n",       s.headFrac);
    fprintf(f, "headConf=%.3f\n",       s.headConf);
    fprintf(f, "smoothness=%.3f\n",     s.smoothness);
    fprintf(f, "aimStrength=%.3f\n",    s.aimStrength);
    fprintf(f, "aimDeadzone=%.1f\n",    s.aimDeadzone);
    fprintf(f, "aimMaxStep=%.1f\n",     s.aimMaxStep);
    fprintf(f, "aimFov=%d\n",           s.aimFov);
    fprintf(f, "detMaxFps=%d\n",        s.detMaxFps);
    fprintf(f, "uiMaxFps=%d\n",         s.uiMaxFps);
    fprintf(f, "grabFocus=%d\n",        s.grabFocus ? 1 : 0);
    fprintf(f, "showCrosshair=%d\n",    s.showCrosshair ? 1 : 0);
    fprintf(f, "showBoxes=%d\n",        s.showBoxes ? 1 : 0);
    fprintf(f, "showHeadBoxes=%d\n",    s.showHeadBoxes ? 1 : 0);
    fprintf(f, "showLine=%d\n",         s.showLine ? 1 : 0);
    fprintf(f, "showLog=%d\n",          s.showLog ? 1 : 0);
    fprintf(f, "showFov=%d\n",          s.showFov ? 1 : 0);
    fprintf(f, "aimKey1=%d\n",          s.aimKey1);
    fprintf(f, "aimKey2=%d\n",          s.aimKey2);
    fprintf(f, "alwaysOnKey=%d\n",      s.alwaysOnKey);
    fprintf(f, "quickSwapEnabled=%d\n", s.quickSwapEnabled ? 1 : 0);
    fprintf(f, "quickSwapKey=%d\n",     s.quickSwapKey);
    fprintf(f, "swapSlot1=%d\n",        s.swapSlot1);
    fprintf(f, "swapSlot2=%d\n",        s.swapSlot2);
    fprintf(f, "conf=%.3f\n",           gParams.confThresh.load());
    fprintf(f, "iou=%.3f\n",            gParams.iouThresh.load());
    fclose(f);
}

static std::wstring GetOnnxPath()
{
    int n = 0;
    LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &n);
    std::wstring path = L"best.onnx";
    if (n >= 2 && args && args[1] && wcslen(args[1]) > 0)
        path = args[1];
    if (args) LocalFree(args);
    return path;
}

static void Fatal(const wchar_t* msg)
{
    MessageBoxW(nullptr, msg, L"capture_demo", MB_ICONERROR | MB_OK);
}

static void WaitMicroseconds(HANDLE timer, std::chrono::microseconds rem)
{
    if (rem <= std::chrono::microseconds(400))
        return;
    if (timer)
    {
        LARGE_INTEGER due{};
        due.QuadPart = -(std::chrono::duration_cast<std::chrono::nanoseconds>(rem).count() / 100);
        if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
        {
            WaitForSingleObject(timer, INFINITE);
            return;
        }
    }
    std::this_thread::sleep_for(rem);
}

static void MoveMouse(int dx, int dy)
{
    if (dx == 0 && dy == 0) return;
    INPUT in[1]{};
    in[0].type       = INPUT_MOUSE;
    in[0].mi.dx      = dx;
    in[0].mi.dy      = dy;
    in[0].mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, in, sizeof(INPUT));
}

// Эмуляция нажатия/отпускания клавиши или кнопки мыши со скан-кодом (для надёжного свапа слотов в играх).
static void SendKeyEvent(int vk, bool keyUp)
{
    if (vk <= 0) return;

    auto sendMouseBtn = [&](DWORD downFlag, DWORD upFlag, DWORD data = 0)
    {
        INPUT in{};
        in.type         = INPUT_MOUSE;
        in.mi.mouseData = data;
        in.mi.dwFlags   = keyUp ? upFlag : downFlag;
        SendInput(1, &in, sizeof(INPUT));
    };

    switch (vk)
    {
    case VK_LBUTTON:  sendMouseBtn(MOUSEEVENTF_LEFTDOWN,   MOUSEEVENTF_LEFTUP);   return;
    case VK_RBUTTON:  sendMouseBtn(MOUSEEVENTF_RIGHTDOWN,  MOUSEEVENTF_RIGHTUP);  return;
    case VK_MBUTTON:  sendMouseBtn(MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP); return;
    case VK_XBUTTON1: sendMouseBtn(MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON1); return;
    case VK_XBUTTON2: sendMouseBtn(MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON2); return;
    default: break;
    }

    INPUT in{};
    in.type     = INPUT_KEYBOARD;
    UINT scan   = MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
    in.ki.wScan = static_cast<WORD>(scan);
    in.ki.wVk   = (scan != 0) ? 0 : static_cast<WORD>(vk);
    DWORD flags = (scan != 0) ? KEYEVENTF_SCANCODE : 0;
    if (keyUp) flags |= KEYEVENTF_KEYUP;

    switch (vk)
    {
    case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END:
    case VK_PRIOR:  case VK_NEXT:
    case VK_LEFT:   case VK_UP: case VK_RIGHT: case VK_DOWN:
    case VK_RMENU:  case VK_RCONTROL: case VK_DIVIDE:
        flags |= KEYEVENTF_EXTENDEDKEY;
        break;
    default: break;
    }
    in.ki.dwFlags = flags;
    SendInput(1, &in, sizeof(INPUT));
}

// --- трекер: подавление ложных срабатываний временной стабилизацией ---
constexpr float TRACK_IOU = 0.25f;
constexpr int   MIN_AGE   = 2;
constexpr int   MAX_GAP   = 2;   // ~16 мс анти-мерцания, затем быстрый автосвап при смерти цели

struct Track
{
    float x = 0, y = 0, w = 0, h = 0, conf = 0;
    int age = 0;
    int gap = 0;
    int id  = 0;
};

static int NextTrackId() { static int n = 0; return ++n; }

static float BoxIoU(float ax, float ay, float aw, float ah,
                    float bx, float by, float bw, float bh)
{
    float ix1 = std::max(ax, bx), iy1 = std::max(ay, by);
    float ix2 = std::min(ax + aw, bx + bw), iy2 = std::min(ay + ah, by + bh);
    float inter = std::max(0.f, ix2 - ix1) * std::max(0.f, iy2 - iy1);
    float un = (aw * ah) + (bw * bh) - inter;
    return un > 0.f ? inter / un : 0.f;
}

static void ApplyDetections(const std::vector<Detection>& last,
                            std::vector<Track>& tracks,
                            std::vector<Detection>& stable,
                            std::vector<int>& stableIds,
                            float ema,
                            int classId = 0,
                            int minAge  = MIN_AGE,
                            int maxGap  = MAX_GAP)
{
    for (auto& t : tracks) ++t.gap;

    const size_t nDet = last.size();
    const size_t nTrk = tracks.size();
    std::vector<uint8_t> detUsed(nDet, 0);
    std::vector<uint8_t> trkUsed(nTrk, 0);

    auto updateTrack = [&](Track& trk, const Detection& d)
    {
        trk.x = trk.x * (1.f - ema) + d.x * ema;
        trk.y = trk.y * (1.f - ema) + d.y * ema;
        trk.w = trk.w * (1.f - ema) + d.w * ema;
        trk.h = trk.h * (1.f - ema) + d.h * ema;
        trk.conf = d.confidence;
        ++trk.age;
        trk.gap = 0;
    };

    // Этап 1: 1-к-1 сопоставление по IoU (исключает слипание двух врагов в один трек).
    for (size_t di = 0; di < nDet; ++di)
    {
        const auto& d = last[di];
        int   bestTi  = -1;
        float bestIoU = TRACK_IOU;
        for (size_t ti = 0; ti < nTrk; ++ti)
        {
            if (trkUsed[ti]) continue;
            float iou = BoxIoU(tracks[ti].x, tracks[ti].y, tracks[ti].w, tracks[ti].h,
                               d.x, d.y, d.w, d.h);
            if (iou > bestIoU) { bestIoU = iou; bestTi = static_cast<int>(ti); }
        }
        if (bestTi >= 0)
        {
            updateTrack(tracks[bestTi], d);
            detUsed[di] = 1;
            trkUsed[bestTi] = 1;
        }
    }

    // Этап 2: fallback по дистанции центров для оставшихся пар — при резком движении
    // камеры/мыши бокс может сместиться на 40-90 px (IoU=0), но ID цели не должен теряться.
    for (size_t di = 0; di < nDet; ++di)
    {
        if (detUsed[di]) continue;
        const auto& d = last[di];
        const float dcx = d.x + d.w * 0.5f;
        const float dcy = d.y + d.h * 0.5f;

        int   bestTi   = -1;
        float bestDist = 1e9f;
        for (size_t ti = 0; ti < nTrk; ++ti)
        {
            if (trkUsed[ti]) continue;
            const auto& t = tracks[ti];
            float maxShift = std::max(85.f, std::max(t.w, t.h) * 1.80f);
            float tcx = t.x + t.w * 0.5f;
            float tcy = t.y + t.h * 0.5f;
            float dx  = dcx - tcx;
            float dy  = dcy - tcy;
            float dist2 = dx * dx + dy * dy;
            if (dist2 <= maxShift * maxShift && dist2 < bestDist)
            {
                bestDist = dist2;
                bestTi   = static_cast<int>(ti);
            }
        }
        if (bestTi >= 0)
        {
            updateTrack(tracks[bestTi], d);
            detUsed[di] = 1;
            trkUsed[bestTi] = 1;
        }
        else
        {
            tracks.push_back({ d.x, d.y, d.w, d.h, d.confidence, 1, 0, NextTrackId() });
        }
    }

    tracks.erase(
        std::remove_if(tracks.begin(), tracks.end(),
                       [maxGap](const Track& t) { return t.gap > maxGap; }),
        tracks.end());

    // В stable отдаём ТОЛЬКО треки, подтверждённые на текущем кадре (gap == 0),
    // чтобы аим никогда не тянул прицел к старым «призрачным» координатам.
    stable.clear();
    stableIds.clear();
    for (const auto& t : tracks)
    {
        if (t.gap == 0 && t.age >= minAge)
        {
            stable.push_back({ t.x, t.y, t.w, t.h, t.conf, classId });
            stableIds.push_back(t.id);
        }
    }
}

// Канал «кадр»: zero-copy swap из потока захвата в поток инференса.
struct FrameChannel
{
    std::mutex                            mtx;
    std::condition_variable               cv;
    std::vector<uint8_t>                  buf;
    uint32_t                              w = 0, h = 0;
    size_t                                stride = 0;
    uint64_t                              stamp = 0;
    std::chrono::steady_clock::time_point capTime{};
};

// Снапшот целей и точки наведения для отрисовки в main.
struct RenderSnapshot
{
    std::vector<Detection> stable;
    std::vector<Detection> stableHeads;
    int   targetIdx     = -1;
    int   lockedHeadIdx = -1;
    float aimPx         = 320.f;
    float aimPy         = 320.f;
    bool  aimIsHead     = false;
    float maxConf       = 0.f;
};

struct DetChannel
{
    std::mutex     mtx;
    RenderSnapshot snap;
    uint64_t       stamp = 0;
};

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // 1-2) Экран лоадера с OCULUS 3D Eye: софт не стартует до инициализации через него.
    std::wstring onnxPath = GetOnnxPath();
    YoloDetector det;
    std::unique_ptr<ScreenCapture> capPtr;
    LoaderOptions loaderOpts;
    loaderOpts.useGpu           = !FORCE_CPU;
    loaderOpts.openMenuOnLaunch = true;
    loaderOpts.onnxPath         = onnxPath;

    if (!Loader::Run(hInst, onnxPath, det, capPtr, loaderOpts) || !capPtr)
        return 0;

    ScreenCapture& cap = *capPtr;

    // 3) Оверлей (Direct2D + DirectComposition)
    RECT desk = cap.DesktopRect();
    Overlay overlay;
    if (!overlay.Create(hInst, desk, L"aim"))
    {
        Fatal(L"Не удалось создать оверлей.");
        return 1;
    }

    // 4) Меню (ImGui + DX11)
    Menu menu;
    if (!menu.Create(hInst, desk))
    {
        Fatal(L"Не удалось создать меню.");
        return 1;
    }

    AimSettings s;
    LoadConfig(s);
    if (loaderOpts.openMenuOnLaunch)
        menu.SetVisible(true, s.grabFocus);
    SyncParamsFromSettings(s, menu.IsVisible());

    const float fovCx = cap.FovWidth()  * 0.5f;
    const float fovCy = cap.FovHeight() * 0.5f;

    // --- 5) потоковая модель ---
    FrameChannel fc;
    DetChannel   dc;
    std::atomic<bool>  running{ true };
    std::atomic<float> gCapFps{ 0.f };
    std::atomic<float> gDetFps{ 0.f };
    std::atomic<float> gInfMs { 0.f };

    // Поток захвата: крутит DDA и делает O(1) swap кадра без лишней memcpy.
    // Лимит DET FPS применяется в infThread, чтобы не было биения фаз двух таймеров.
    std::thread capThread([&]()
    {
        std::vector<uint8_t> stageBuf;
        auto capT = std::chrono::steady_clock::now();
        int capCnt = 0;

        while (running.load(std::memory_order_relaxed))
        {
            bool gotFrame = false;
            try
            {
                gotFrame = cap.Capture();
            }
            catch (...)
            {
                Sleep(50);
                continue;
            }

            if (gotFrame)
            {
                const auto capStampTime = std::chrono::steady_clock::now();
                const auto& f = cap.GetFrame();
                const uint32_t fw     = f.width;
                const uint32_t fh     = f.height;
                const size_t   fstr   = f.stride;
                cap.SwapFrameBuffer(stageBuf);

                {
                    std::lock_guard<std::mutex> lk(fc.mtx);
                    fc.buf.swap(stageBuf);
                    fc.w       = fw;
                    fc.h       = fh;
                    fc.stride  = fstr;
                    fc.capTime = capStampTime;
                    ++fc.stamp;
                }
                fc.cv.notify_one();

                ++capCnt;
                auto now = std::chrono::steady_clock::now();
                double dt = std::chrono::duration<double>(now - capT).count();
                if (dt >= 1.0)
                {
                    gCapFps.store(static_cast<float>(capCnt / dt), std::memory_order_relaxed);
                    capCnt = 0;
                    capT = now;
                }
            }
        }
        fc.cv.notify_all();
    });

    // Поток инференса: YOLO + трекинг + мгновенный aim (с лимитом DET FPS, чтобы не душить GPU игры).
    std::thread infThread([&]()
    {
        HANDLE infTimer = CreateWaitableTimerExW(
            nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        std::vector<uint8_t> priv;
        uint64_t seen = 0;
        uint32_t w = 0, h = 0;
        size_t   stride = 0;

        std::vector<Track>     tracks, headTracks;
        std::vector<Detection> stable, stableHeads;
        std::vector<int>       stableIds, headIds;
        std::vector<Detection> players, heads;
        int   selectedId   = -1;
        int   prevLockedId = -1;
        bool  prevAimHeld  = false;
        float prevDx       = 0.0f;
        float prevDy       = 0.0f;
        bool  waitPostMove = false;
        std::chrono::steady_clock::time_point lastMoveTime{};
        std::chrono::steady_clock::time_point frameCapTime{};

        auto   detT      = std::chrono::steady_clock::now();
        auto   nextInf   = detT;
        int    detCnt    = 0;
        double infSumMs  = 0.0;

        while (true)
        {
            {
                std::unique_lock<std::mutex> lk(fc.mtx);
                // После MoveMouse ждём свежий кадр, снятый ПОСЛЕ поворота камеры игрой (~8..22 мс),
                // чтобы инференс не стрелял второй раз по старому до-поворотному буферу.
                if (waitPostMove)
                {
                    const auto minFresh = lastMoveTime + std::chrono::milliseconds(8);
                    const auto deadline = lastMoveTime + std::chrono::milliseconds(22);
                    fc.cv.wait_until(lk, deadline, [&]()
                    {
                        return !running.load(std::memory_order_relaxed) ||
                               (fc.stamp != seen && fc.capTime >= minFresh);
                    });
                    waitPostMove = false;
                }
                fc.cv.wait(lk, [&]()
                {
                    return !running.load(std::memory_order_relaxed) || fc.stamp != seen;
                });
                if (!running.load(std::memory_order_relaxed))
                    break;

                seen         = fc.stamp;
                w            = fc.w;
                h            = fc.h;
                stride       = fc.stride;
                frameCapTime = fc.capTime;
                priv.swap(fc.buf);
            }

            if (priv.empty() || w == 0 || h == 0)
                continue;

            const bool  aimEn       = gParams.aimEnabled.load(std::memory_order_relaxed);
            const bool  alwaysOn    = gParams.alwaysOn.load(std::memory_order_relaxed);
            const bool  stickyLock  = gParams.stickyLock.load(std::memory_order_relaxed);
            const int   headMode    = gParams.headMode.load(std::memory_order_relaxed);
            const float confThresh  = gParams.confThresh.load(std::memory_order_relaxed);
            const float iouThresh   = gParams.iouThresh.load(std::memory_order_relaxed);
            const float headFrac    = gParams.headFrac.load(std::memory_order_relaxed);
            const float headConf    = gParams.headConf.load(std::memory_order_relaxed);
            const float smoothness  = gParams.smoothness.load(std::memory_order_relaxed);
            const float aimStrength = gParams.aimStrength.load(std::memory_order_relaxed);
            const float aimDeadzone = gParams.aimDeadzone.load(std::memory_order_relaxed);
            const float aimMaxStep  = gParams.aimMaxStep.load(std::memory_order_relaxed);
            const int   aimFov      = gParams.aimFov.load(std::memory_order_relaxed);
            const int   key1        = gParams.aimKey1.load(std::memory_order_relaxed);
            const int   key2        = gParams.aimKey2.load(std::memory_order_relaxed);
            const bool  showHeads   = gParams.showHeadBoxes.load(std::memory_order_relaxed);
            const bool  menuOpen    = gParams.menuVisible.load(std::memory_order_relaxed);

            // Порог детекции для YOLO — минимум из player/head, если головы нужны для аима или ESP.
            const bool  needHeads   = (headMode != 2) || showHeads;
            const float detConf     = needHeads ? std::min(confThresh, headConf) : confThresh;

            auto t0 = std::chrono::steady_clock::now();
            cv::Mat frame(static_cast<int>(h), static_cast<int>(w), CV_8UC4,
                          priv.data(), stride);
            std::vector<Detection> last;
            try
            {
                last = det.Detect(frame, detConf, iouThresh);
            }
            catch (...)
            {
                Sleep(50);
                continue;
            }
            auto t1 = std::chrono::steady_clock::now();
            infSumMs += std::chrono::duration<double, std::milli>(t1 - t0).count();

            // Разделяем: 0 = player (>= confThresh), 1 = head (>= headConf).
            players.clear();
            heads.clear();
            for (const auto& d : last)
            {
                if (d.classId == 0 && d.confidence >= confThresh)
                    players.push_back(d);
                else if (d.classId == 1 && d.confidence >= headConf && needHeads)
                    heads.push_back(d);
            }

            // Мгновенный отклик боксов без фазового отставания (при малом smoothness ~0.98).
            const float playerEma = std::clamp(1.0f - smoothness * 0.35f, 0.65f, 0.98f);
            const float headEma   = std::max(playerEma, 0.90f);
            ApplyDetections(players, tracks,     stable,      stableIds, playerEma, 0, MIN_AGE, MAX_GAP);
            ApplyDetections(heads,   headTracks, stableHeads, headIds,   headEma,   1, 1,       2);

            const bool holdDown = IsBindDown(key1) || IsBindDown(key2);
            const bool aimHeld  = aimEn && !menuOpen && (alwaysOn || holdDown);

            // При отключении наведения сразу сбрасываем прошлый лок и историю ошибки.
            if (prevAimHeld && !aimHeld)
            {
                selectedId   = -1;
                prevLockedId = -1;
                prevDx = prevDy = 0.0f;
                waitPostMove = false;
                lastMoveTime = {};
            }
            prevAimHeld = aimHeld;

            // --- выбор цели: жёсткий лок при удержании клавиши аима ---
            auto sqDist = [&](const Detection& d)
            {
                float dx = (d.x + d.w * 0.5f) - fovCx;
                float dy = (d.y + d.h * 0.5f) - fovCy;
                return dx * dx + dy * dy;
            };

            const float aimHalf = aimFov * 0.5f;
            auto inZone = [&](const Detection& d)
            {
                float cx = d.x + d.w * 0.5f;
                float cy = d.y + d.h * 0.5f;
                return std::abs(cx - fovCx) <= aimHalf &&
                       std::abs(cy - fovCy) <= aimHalf;
            };

            int   candIdx  = -1;
            float candDist = 1e9f;
            for (size_t i = 0; i < stable.size(); ++i)
            {
                if (!inZone(stable[i])) continue;
                float d = sqDist(stable[i]);
                if (d < candDist) { candDist = d; candIdx = static_cast<int>(i); }
            }

            int selIdx = -1;
            for (size_t i = 0; i < stable.size(); ++i)
                if (stableIds[i] == selectedId) { selIdx = static_cast<int>(i); break; }

            // Вышел ли выбранный трек за пределы aimFov (тогда свапаем сразу, не ждём).
            bool selOutOfZone = false;
            if (selIdx >= 0 && !inZone(stable[selIdx]))
            {
                selIdx       = -1;
                selOutOfZone = true;
            }

            // Жив ли выбранный трек в памяти трекера (1-2 кадра мерцания, пока он не умер).
            bool selAliveInTracks = false;
            if (selectedId > 0 && !selOutOfZone)
            {
                for (const auto& t : tracks)
                {
                    if (t.id == selectedId)
                    {
                        // Если трек в tracks, но сам бокс ушёл из зоны FOV — не блокируем автосвап.
                        selAliveInTracks =
                            std::abs((t.x + t.w * 0.5f) - fovCx) <= aimHalf &&
                            std::abs((t.y + t.h * 0.5f) - fovCy) <= aimHalf;
                        break;
                    }
                }
            }

            int targetIdx = -1;
            if (aimHeld)
            {
                if (selIdx >= 0)
                {
                    if (!stickyLock && candIdx >= 0 &&
                        candDist < sqDist(stable[selIdx]) * (AIM_SWITCH_HYST * AIM_SWITCH_HYST))
                    {
                        targetIdx  = candIdx;
                        selectedId = stableIds[candIdx];
                    }
                    else
                    {
                        targetIdx = selIdx;   // цель жива и в FOV — держим жёстко, не прыгаем на других
                    }
                }
                else if (stickyLock && selAliveInTracks)
                {
                    // Короткое ожидание (<= 2 кадра) на случай мерцания, пока цель ещё жива.
                    targetIdx = -1;
                }
                else if (candIdx >= 0)
                {
                    // Цель умерла или вышла из FOV — автосвапаем на ближайшую без отпускания кнопки.
                    targetIdx  = candIdx;
                    selectedId = stableIds[candIdx];
                }
                else
                {
                    targetIdx  = -1;
                    selectedId = -1;
                }
            }
            else
            {
                if (selIdx >= 0)
                {
                    float selDist = sqDist(stable[selIdx]);
                    if (candIdx >= 0 && candDist < selDist * 0.55f)
                    {
                        targetIdx  = candIdx;
                        selectedId = stableIds[candIdx];
                    }
                    else
                    {
                        targetIdx = selIdx;
                    }
                }
                else if (candIdx >= 0)
                {
                    targetIdx  = candIdx;
                    selectedId = stableIds[candIdx];
                }
                else
                {
                    targetIdx  = -1;
                    selectedId = -1;
                }
            }

            // Головы учитываются ТОЛЬКО строго внутри модельки персонажа (верхние 65% бокса).
            auto headInsidePlayer = [](const Detection& hd, const Detection& pl)
            {
                float hcx = hd.x + hd.w * 0.5f;
                float hcy = hd.y + hd.h * 0.5f;
                return hcx >= pl.x && hcx <= pl.x + pl.w &&
                       hcy >= pl.y && hcy <= pl.y + pl.h * 0.65f;
            };

            std::vector<Detection> validHeads;
            validHeads.reserve(stableHeads.size());
            for (const auto& hd : stableHeads)
            {
                for (const auto& pl : stable)
                {
                    if (headInsidePlayer(hd, pl))
                    {
                        validHeads.push_back(hd);
                        break;
                    }
                }
            }

            float aimPx         = fovCx;
            float aimPy         = fovCy;
            bool  aimIsHead     = false;
            bool  hasLock       = false;
            int   lockedHeadIdx = -1;

            if (targetIdx >= 0)
            {
                const Detection& t = stable[targetIdx];
                if (headMode != 2)
                {
                    float bestScore = -1.0f;
                    for (size_t hi = 0; hi < validHeads.size(); ++hi)
                    {
                        const auto& hd = validHeads[hi];
                        if (headInsidePlayer(hd, t) && hd.confidence > bestScore)
                        {
                            bestScore     = hd.confidence;
                            lockedHeadIdx = static_cast<int>(hi);
                        }
                    }
                }

                if (lockedHeadIdx >= 0)
                {
                    const auto& hd = validHeads[lockedHeadIdx];
                    aimPx     = hd.x + hd.w * 0.5f;
                    aimPy     = hd.y + hd.h * 0.5f;
                    aimIsHead = true;
                    hasLock   = true;
                }
                else if (headMode != 1)
                {
                    aimPx     = t.x + t.w * 0.5f;
                    aimPy     = t.y + t.h * headFrac;
                    aimIsHead = false;
                    hasLock   = true;
                }
            }

            if (hasLock && aimHeld)
            {
                if (selectedId != prevLockedId)
                {
                    prevDx = prevDy = 0.0f;
                    prevLockedId = selectedId;
                }

                // Не двигаем мышь повторно по устаревшему кадру, снятому до завершения прошлого MoveMouse.
                const bool frameIsPostMove =
                    (lastMoveTime.time_since_epoch().count() == 0) ||
                    (frameCapTime >= lastMoveTime + std::chrono::milliseconds(4));

                float dx   = aimPx - fovCx;
                float dy   = aimPy - fovCy;
                float dist = std::sqrt(dx * dx + dy * dy);
                if (frameIsPostMove && dist > aimDeadzone && dist > 0.001f)
                {
                    // Резкая пропорциональная доводка (как в классике, без вычитания deadzone).
                    const float gain = aimStrength * (1.0f - smoothness * 0.65f);
                    float step       = std::min(dist * gain, aimMaxStep);

                    // Гасим только явный пинг-понг перелётом при высокой сенсе игры.
                    float dampX = 1.0f, dampY = 1.0f;
                    if (dx * prevDx < 0.0f && std::abs(dx) >= std::abs(prevDx) * 0.70f)
                        dampX = 0.50f;
                    if (dy * prevDy < 0.0f && std::abs(dy) >= std::abs(prevDy) * 0.70f)
                        dampY = 0.50f;
                    prevDx = dx;
                    prevDy = dy;

                    int moveX = static_cast<int>(std::lround((dx / dist) * step * dampX));
                    int moveY = static_cast<int>(std::lround((dy / dist) * step * dampY));
                    if (moveX != 0 || moveY != 0)
                    {
                        MoveMouse(moveX, moveY);
                        lastMoveTime = std::chrono::steady_clock::now();
                        waitPostMove = true;
                    }
                }
                else
                {
                    prevDx = dx;
                    prevDy = dy;
                }
            }
            else
            {
                prevDx = prevDy = 0.0f;
                prevLockedId = -1;
            }

            // Публикуем снапшот для оверлея
            {
                std::lock_guard<std::mutex> lk(dc.mtx);
                dc.snap.stable        = stable;
                dc.snap.stableHeads   = std::move(validHeads);
                dc.snap.targetIdx     = targetIdx;
                dc.snap.lockedHeadIdx = lockedHeadIdx;
                dc.snap.aimPx         = aimPx;
                dc.snap.aimPy         = aimPy;
                dc.snap.aimIsHead     = aimIsHead;
                dc.snap.maxConf       = det.LastMaxConf();
                ++dc.stamp;
            }

            ++detCnt;
            auto now = std::chrono::steady_clock::now();
            double dt = std::chrono::duration<double>(now - detT).count();
            if (dt >= 1.0)
            {
                gDetFps.store(static_cast<float>(detCnt / dt), std::memory_order_relaxed);
                gInfMs.store(static_cast<float>(infSumMs / detCnt), std::memory_order_relaxed);
                detCnt   = 0;
                infSumMs = 0.0;
                detT     = now;
            }

            // Пауза между инференсами по лимиту detMaxFps, чтобы GPU успевала рендерить игру.
            const int detLim = gParams.detMaxFps.load(std::memory_order_relaxed);
            if (detLim < AimSettings::DETFPS_MAX)
            {
                const auto period = std::chrono::microseconds(1'000'000 / std::max(30, detLim));
                nextInf += period;
                if (now - nextInf > period * 2)
                    nextInf = now;
                WaitMicroseconds(infTimer, std::chrono::duration_cast<std::chrono::microseconds>(nextInf - now));
            }
        }
        if (infTimer) CloseHandle(infTimer);
    });

    // Высокоточный таймер Windows 10/11 для точного 144/240 FPS пейсинга без лишнего CPU-спина.
    HANDLE waitTimer = CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);

    RenderSnapshot snap;
    uint64_t lastDetStamp      = 0;
    bool     menuNPrev         = false;
    bool     prevAlwaysKeyDown = false;
    bool     prevQuickSwapDown = false;
    bool     prevSlot1Down     = false;
    bool     prevSlot2Down     = false;
    bool     swapUseSecond     = false; // false -> на следующем Q жмём слот 2 (6), true -> слот 1 (5)
    int      swapPendingVk     = 0;
    std::chrono::steady_clock::time_point swapReleaseAt{};
    bool     prevMenuVis       = menu.IsVisible();
    bool     prevAimActiveUi   = false;
    bool     prevAlwaysOnUi    = s.alwaysOn;
    bool     firstOverlay      = true;

    double uiFps = 0.0;
    auto   fpsT  = std::chrono::steady_clock::now();
    auto   hudT  = fpsT;
    int    uiCnt = 0;

    auto nextFrame = std::chrono::steady_clock::now();

    while (true)
    {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (GetAsyncKeyState(VK_F8) & 0x8000)
            break;

        const bool listening = menu.IsListening();

        bool nDown = ((GetAsyncKeyState('N') & 0x8000) != 0) ||
                     ((GetAsyncKeyState(VK_INSERT) & 0x8000) != 0);
        if (!listening && nDown && !menuNPrev)
            menu.Toggle(s.grabFocus);
        menuNPrev = nDown || listening;

        // Боковая кнопка мыши (по умолчанию X1 / VK_XBUTTON1) — мгновенный тумблер Always On (только в игре, при закрытом меню).
        bool curMenuVisOpen = menu.IsVisible();
        bool rawAlwaysDown  = IsBindDown(s.alwaysOnKey);
        if (!curMenuVisOpen && !listening && rawAlwaysDown && !prevAlwaysKeyDown)
        {
            s.alwaysOn = !s.alwaysOn;
            SyncParamsFromSettings(s, curMenuVisOpen);
        }
        prevAlwaysKeyDown = rawAlwaysDown || listening || curMenuVisOpen;

        // Быстрый свап двух ганов (например Q -> 5 <-> 6) без блокировки UI-потока.
        {
            const auto nowSwap = std::chrono::steady_clock::now();
            int releasedThisTick = 0;
            if (swapPendingVk != 0 && nowSwap >= swapReleaseAt)
            {
                releasedThisTick = swapPendingVk;
                SendKeyEvent(swapPendingVk, true);
                swapPendingVk = 0;
            }

            const bool qsActive = s.quickSwapEnabled && !curMenuVisOpen && !listening &&
                                  s.quickSwapKey > 0 && s.swapSlot1 > 0 && s.swapSlot2 > 0;
            const bool slot1Down = IsBindDown(s.swapSlot1);
            const bool slot2Down = IsBindDown(s.swapSlot2);
            const bool qDown     = IsBindDown(s.quickSwapKey);

            // Синхронизируем фазу, если игрок вручную переключился на слот 1 или слот 2.
            if (qsActive)
            {
                if (slot1Down && !prevSlot1Down &&
                    swapPendingVk != s.swapSlot1 && releasedThisTick != s.swapSlot1)
                    swapUseSecond = false;
                if (slot2Down && !prevSlot2Down &&
                    swapPendingVk != s.swapSlot2 && releasedThisTick != s.swapSlot2)
                    swapUseSecond = true;

                if (qDown && !prevQuickSwapDown)
                {
                    if (swapPendingVk != 0)
                    {
                        SendKeyEvent(swapPendingVk, true);
                        swapPendingVk = 0;
                    }
                    const int targetVk = swapUseSecond ? s.swapSlot1 : s.swapSlot2;
                    swapUseSecond = !swapUseSecond;
                    SendKeyEvent(targetVk, false);
                    swapPendingVk = targetVk;
                    swapReleaseAt = nowSwap + std::chrono::milliseconds(20);
                }
            }
            prevSlot1Down     = slot1Down || listening || curMenuVisOpen;
            prevSlot2Down     = slot2Down || listening || curMenuVisOpen;
            prevQuickSwapDown = qDown     || listening || curMenuVisOpen;
        }

        // Если меню только что закрыли (N/Insert или крестик) — автосохранение конфига.
        bool curMenuVis  = menu.IsVisible();
        bool menuActive  = menu.IsOpenOrAnimating();
        bool menuToggled = (prevMenuVis != curMenuVis);
        if (prevMenuVis && !curMenuVis)
            SaveConfig(s);
        prevMenuVis = curMenuVis;

        const bool holdDownUi     = IsBindDown(s.aimKey1) || IsBindDown(s.aimKey2);
        const bool alwaysActiveUi = s.aimEnabled && !curMenuVis && s.alwaysOn;
        const bool holdActiveUi   = s.aimEnabled && !curMenuVis && holdDownUi;
        const bool aimActiveUi    = alwaysActiveUi || holdActiveUi;

        // Забираем свежий снапшот от потока инференса (если обновился)
        bool freshDet = false;
        {
            std::lock_guard<std::mutex> lk(dc.mtx);
            if (dc.stamp != lastDetStamp)
            {
                lastDetStamp = dc.stamp;
                snap = dc.snap;
                freshDet = true;
            }
        }

        const auto nowLoop = std::chrono::steady_clock::now();
        const bool hudTick = (nowLoop - hudT) >= std::chrono::milliseconds(500);
        const bool overlayDirty = firstOverlay || freshDet || menuToggled ||
                                  menuActive || (aimActiveUi != prevAimActiveUi) ||
                                  (s.alwaysOn != prevAlwaysOnUi) || hudTick;
        prevAimActiveUi = aimActiveUi;
        prevAlwaysOnUi  = s.alwaysOn;
        if (hudTick) hudT = nowLoop;
        firstOverlay = false;

        const Detection* target =
            (snap.targetIdx >= 0 && snap.targetIdx < static_cast<int>(snap.stable.size()))
                ? &snap.stable[snap.targetIdx] : nullptr;
        const bool hasHeadLock =
            (snap.lockedHeadIdx >= 0 && snap.lockedHeadIdx < static_cast<int>(snap.stableHeads.size()));
        const bool hasLock = (target != nullptr && s.headMode != 1) || hasHeadLock;

        const float capFps = gCapFps.load(std::memory_order_relaxed);
        const float detFps = gDetFps.load(std::memory_order_relaxed);
        const float infMs  = gInfMs.load(std::memory_order_relaxed);

        // --- отрисовка оверлея (OCULUS // NEURAL TARGETING — Gothic Crimson-Monochrome) ---
        if (overlayDirty)
        {
            constexpr COLORREF kColVoid      = RGB(7, 5, 7);
            constexpr COLORREF kColDarkCrim  = RGB(78, 9, 18);
            constexpr COLORREF kColMidCrim   = RGB(176, 22, 40);
            constexpr COLORREF kColVividCrim = RGB(255, 28, 50);
            constexpr COLORREF kColRose      = RGB(232, 76, 94);
            constexpr COLORREF kColBone      = RGB(238, 230, 234);
            constexpr COLORREF kColAsh       = RGB(152, 142, 148);

            overlay.BeginDraw();

            const int crossX = cap.CropRect().left + static_cast<int>(fovCx);
            const int crossY = cap.CropRect().top  + static_cast<int>(fovCy);

            // 1) Рамка зоны наводки (FOV) — тонкий контур запекшейся крови + алые угловые скобы + засечки осей
            if (s.showFov)
            {
                const int half = s.aimFov / 2;
                const int fx   = crossX - half;
                const int fy   = crossY - half;
                const int cLen = std::clamp(s.aimFov / 14, 10, 26);

                overlay.DrawRect(fx, fy, s.aimFov, s.aimFov, kColDarkCrim, 1, aimActiveUi ? 125 : 85);
                overlay.DrawCornerBox(fx, fy, s.aimFov, s.aimFov, cLen,
                                      aimActiveUi ? kColVividCrim : kColMidCrim,
                                      2, aimActiveUi ? 245 : 195);

                const COLORREF tickCol = aimActiveUi ? kColVividCrim : kColDarkCrim;
                const uint8_t  tickA   = aimActiveUi ? 210 : 140;
                overlay.DrawLine(crossX, fy - 3, crossX, fy + 4, tickCol, 1, tickA);
                overlay.DrawLine(crossX, fy + s.aimFov - 4, crossX, fy + s.aimFov + 3, tickCol, 1, tickA);
                overlay.DrawLine(fx - 3, crossY, fx + 4, crossY, tickCol, 1, tickA);
                overlay.DrawLine(fx + s.aimFov - 4, crossY, fx + s.aimFov + 3, crossY, tickCol, 1, tickA);

                if (alwaysActiveUi)
                {
                    overlay.DrawDiamond(fx, fy, 3, kColVividCrim, true, 1, 240);
                    overlay.DrawText(fx + 8, fy - 15, L"OCULUS // ALWAYS ON", 11, kColVividCrim, true, 235, true);
                }
            }

            // 2) Боксы персонажей — готические угловые скобы + статус-плашка захваченной цели
            if (s.showBoxes)
            {
                for (size_t i = 0; i < snap.stable.size(); ++i)
                {
                    const auto& d = snap.stable[i];
                    const int x = cap.CropRect().left + static_cast<int>(d.x);
                    const int y = cap.CropRect().top  + static_cast<int>(d.y);
                    const int w = static_cast<int>(d.w);
                    const int h = static_cast<int>(d.h);
                    if (w <= 2 || h <= 2) continue;

                    const bool isTarget = (static_cast<int>(i) == snap.targetIdx);
                    const int  pct      = std::clamp(static_cast<int>(std::lround(d.confidence * 100.0f)), 0, 99);

                    if (isTarget)
                    {
                        const int cLen = std::clamp(std::min(w, h) / 3, 7, 18);
                        overlay.DrawFilledRect(x, y, w, h, RGB(145, 10, 24), 22);
                        overlay.DrawRect(x, y, w, h, kColDarkCrim, 1, 175);
                        overlay.DrawCornerBox(x, y, w, h, cLen, kColVividCrim, 2, 255);
                        if (w >= 22 && h >= 22)
                            overlay.DrawCornerBox(x + 3, y + 3, w - 6, h - 6,
                                                  std::min(5, (std::min(w, h) - 6) / 2),
                                                  kColBone, 1, 175, false);

                        wchar_t lbl[48];
                        swprintf(lbl, 48, L"LOCK // %s %d%%",
                                 snap.aimIsHead ? L"HEAD" : L"BODY", pct);
                        const int tagY = (y > 20) ? (y - 18) : (y + 2);
                        const int tagW = 114;
                        overlay.DrawFilledRect(x, tagY, tagW, 15, kColVoid, 220);
                        overlay.DrawRect(x, tagY, tagW, 15, kColDarkCrim, 1, 225);
                        overlay.DrawFilledRect(x, tagY, 2, 15, kColVividCrim, 255);
                        overlay.DrawText(x + 6, tagY + 1, lbl, 11, kColBone, true, 250, true);
                    }
                    else
                    {
                        const int cLen = std::clamp(std::min(w, h) / 4, 5, 14);
                        overlay.DrawRect(x, y, w, h, kColDarkCrim, 1, 105);
                        overlay.DrawCornerBox(x, y, w, h, cLen, kColMidCrim, 2, 215);

                        wchar_t lbl[24];
                        swprintf(lbl, 24, L"%d%%", pct);
                        const int tagY = (y > 16) ? (y - 15) : (y + 2);
                        overlay.DrawText(x + 1, tagY, lbl, 11, kColAsh, true, 220, true);
                    }
                }
            }

            // 3) Боксы головы — костяные скобы на захваченной голове, багровые на остальных
            if (s.showHeadBoxes)
            {
                for (size_t i = 0; i < snap.stableHeads.size(); ++i)
                {
                    const auto& hd = snap.stableHeads[i];
                    const int x = cap.CropRect().left + static_cast<int>(hd.x);
                    const int y = cap.CropRect().top  + static_cast<int>(hd.y);
                    const int w = static_cast<int>(hd.w);
                    const int h = static_cast<int>(hd.h);
                    if (w <= 2 || h <= 2) continue;

                    const bool isLockedHead = (static_cast<int>(i) == snap.lockedHeadIdx);
                    const int  cLen         = std::clamp(std::min(w, h) / 3, 3, 8);
                    if (isLockedHead)
                    {
                        overlay.DrawRect(x, y, w, h, kColVividCrim, 1, 185);
                        overlay.DrawCornerBox(x, y, w, h, cLen, kColBone, 2, 255);
                    }
                    else
                    {
                        overlay.DrawCornerBox(x, y, w, h, cLen, kColRose, 1, 195);
                    }
                }
            }

            // 4) Вектор наведения и ромбовидный маркер точки захвата
            if (hasLock && s.showLine)
            {
                const int tx = cap.CropRect().left + static_cast<int>(std::lround(snap.aimPx));
                const int ty = cap.CropRect().top  + static_cast<int>(std::lround(snap.aimPy));
                const COLORREF vecCol = snap.aimIsHead ? kColVividCrim : kColRose;

                overlay.DrawLine(crossX, crossY, tx, ty, RGB(0, 0, 0), 3, 150);
                overlay.DrawLine(crossX, crossY, tx, ty, vecCol, 2, 225);
                overlay.DrawDiamond(tx, ty, 6, kColBone, false, 1, 225);
                overlay.DrawDiamond(tx, ty, 3, kColVividCrim, true, 1, 255);
            }

            // 5) Прицел OCULUS — тонкое готическое перекрестие с разрывом и алым ромбом-зрачком
            if (s.showCrosshair)
            {
                const int gap = hasLock ? 3 : 4;
                const int arm = 7;

                // Тёмная подложка для читаемости на снегу/небе/вспышках
                overlay.DrawLine(crossX - gap - arm, crossY, crossX - gap, crossY, RGB(0, 0, 0), 3, 175);
                overlay.DrawLine(crossX + gap, crossY, crossX + gap + arm, crossY, RGB(0, 0, 0), 3, 175);
                overlay.DrawLine(crossX, crossY - gap - arm, crossX, crossY - gap, RGB(0, 0, 0), 3, 175);
                overlay.DrawLine(crossX, crossY + gap, crossX, crossY + gap + arm, RGB(0, 0, 0), 3, 175);

                const COLORREF armCol = hasLock ? kColVividCrim : kColBone;
                overlay.DrawLine(crossX - gap - arm, crossY, crossX - gap, crossY, armCol, 1, 240);
                overlay.DrawLine(crossX + gap, crossY, crossX + gap + arm, crossY, armCol, 1, 240);
                overlay.DrawLine(crossX, crossY - gap - arm, crossX, crossY - gap, armCol, 1, 240);
                overlay.DrawLine(crossX, crossY + gap, crossX, crossY + gap + arm, armCol, 1, 240);

                if (hasLock || aimActiveUi)
                    overlay.DrawDiamond(crossX, crossY, hasLock ? 2 : 1,
                                        hasLock ? kColBone : kColVividCrim, true, 1, 250);
                else
                    overlay.DrawFilledRect(crossX, crossY, 1, 1, kColBone, 210);
            }

            // 6) Верхняя правая панель телеметрии в стиле OCULUS // NEURAL TARGETING
            if (s.showLog)
            {
                const int panelW = 258, panelH = 156;
                const int px = overlay.Width() - panelW - 14, py = 14;

                overlay.DrawFilledRect(px, py, panelW, panelH, kColVoid, 232);
                overlay.DrawRect(px, py, panelW, panelH, RGB(0, 0, 0), 1, 255);
                overlay.DrawRect(px + 1, py + 1, panelW - 2, panelH - 2, kColDarkCrim, 1, 255);
                overlay.DrawFilledRect(px + 2, py + 2, panelW - 4, 2,
                                       aimActiveUi ? kColVividCrim : kColMidCrim, 240);
                overlay.DrawCornerBox(px + 1, py + 1, panelW - 2, panelH - 2, 7,
                                      kColVividCrim, 1, 235, false);

                overlay.DrawDiamond(px + 13, py + 15, 4,
                                    aimActiveUi ? kColVividCrim : kColMidCrim, true, 1, 255);
                overlay.DrawText(px + 23, py + 8, L"OCULUS // HUD", 13, kColBone, true, 255, true);

                const wchar_t* stBadge = alwaysActiveUi ? L"[ALWAYS]"
                                       : (holdActiveUi  ? L"[ACTIVE]" : L"[IDLE]");
                overlay.DrawText(px + panelW - 74, py + 8, stBadge, 12,
                                 aimActiveUi ? kColVividCrim : kColAsh, true, 245, true);
                overlay.DrawLine(px + 8, py + 27, px + panelW - 8, py + 27, kColDarkCrim, 1, 230);

                wchar_t line[128];
                swprintf(line, 128, L"TARGETS : %zu  (HEAD: %zu)",
                         snap.stable.size(), snap.stableHeads.size());
                overlay.DrawText(px + 10, py + 34, line, 12,
                                 snap.stable.size() > 0 ? kColVividCrim : kColAsh, true, 245, true);

                swprintf(line, 128, L"ENGINE  : %s  (%.1f ms)",
                         det.UseGpu() ? L"DML" : L"CPU", infMs);
                overlay.DrawText(px + 10, py + 54, line, 12, kColBone, false, 235, true);

                const wchar_t* modeTxt = alwaysActiveUi ? L"ALWAYS"
                                       : (holdActiveUi  ? L"HOLD" : L"OFF");
                const wchar_t* partTxt = snap.aimIsHead ? L"HEAD" : L"BODY";
                swprintf(line, 128, L"AIM     : %s [%s] s%.2f",
                         modeTxt, hasLock ? partTxt : L"-", s.smoothness);
                overlay.DrawText(px + 10, py + 74, line, 12,
                                 aimActiveUi ? kColVividCrim : kColAsh, true, 245, true);

                swprintf(line, 128, L"STREAM  : CAP %.0f | DET %.0f", capFps, detFps);
                overlay.DrawText(px + 10, py + 94, line, 12, kColBone, false, 230, true);

                swprintf(line, 128, L"OVERLAY : %.0f FPS", uiFps);
                overlay.DrawText(px + 10, py + 114, line, 12, kColAsh, false, 225, true);

                if (hasLock)
                    swprintf(line, 128, L"VECTOR  : %+.0f, %+.0f px",
                             snap.aimPx - fovCx, snap.aimPy - fovCy);
                else
                    swprintf(line, 128, L"VECTOR  : NO LOCK");
                overlay.DrawText(px + 10, py + 134, line, 12,
                                 hasLock ? kColRose : kColAsh, false, 235, true);
            }

            overlay.EndDraw();
        } // end if (overlayDirty)

        // --- рендер меню (ImGui + DX11), если открыто ---
        {
            RuntimeInfo ri;
            ri.targets  = static_cast<int>(snap.stable.size());
            ri.aimHeld  = holdActiveUi;
            ri.alwaysOn = alwaysActiveUi;
            ri.gpu      = det.UseGpu();
            ri.capFps   = capFps;
            ri.detFps   = detFps;
            ri.infMs    = infMs;
            ri.uiFps    = static_cast<float>(uiFps);
            ri.maxConf  = snap.maxConf;

            Menu::Action act = menu.Render(s, gParams.confThresh, gParams.iouThresh, ri);
            if (act == Menu::Action::Save)
                SaveConfig(s);
            else if (act == Menu::Action::Load)
                LoadConfig(s);
            SyncParamsFromSettings(s, menu.IsVisible());
            if (act == Menu::Action::Unload)
                break;
        }

        // --- FPS-замеры (окно 1 сек) ---
        ++uiCnt;
        {
            auto now = std::chrono::steady_clock::now();
            double dt = std::chrono::duration<double>(now - fpsT).count();
            if (dt >= 1.0)
            {
                uiFps = uiCnt / dt;
                uiCnt = 0;
                fpsT  = now;
            }
        }

        // --- точный frame pacer ---
        {
            const int uiLim = std::clamp(s.uiMaxFps, AimSettings::UIFPS_MIN, AimSettings::UIFPS_MAX);
            if (uiLim < AimSettings::UIFPS_MAX)
            {
                const auto period = std::chrono::microseconds(1'000'000 / uiLim);
                nextFrame += period;
                auto now = std::chrono::steady_clock::now();
                if (now - nextFrame > period * 2)
                    nextFrame = now;
                WaitMicroseconds(waitTimer, std::chrono::duration_cast<std::chrono::microseconds>(nextFrame - now));
            }
            else
            {
                nextFrame = std::chrono::steady_clock::now();
                SwitchToThread();
            }
        }
    }

    if (waitTimer) CloseHandle(waitTimer);
    if (swapPendingVk != 0)
    {
        SendKeyEvent(swapPendingVk, true);
        swapPendingVk = 0;
    }

    running.store(false);
    fc.cv.notify_all();
    if (capThread.joinable()) capThread.join();
    if (infThread.joinable()) infThread.join();

    menu.Destroy();
    overlay.Destroy();
    SaveConfig(s);
    return 0;
}
