#include "Menu.h"
#include "oculus_eye.hpp"

#include <imgui.h>
#include <imgui_impl_win32.h>
#include <imgui_impl_dx11.h>

#include <d3d11.h>
#include <d3dcompiler.h>

#include <string>
#include <cstdio>
#include <cmath>
#include <algorithm>
#include <unordered_map>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace
{
    const wchar_t* kMenuClass = L"OculusAimMenuClass";

    constexpr int kMiniEyeCols = 34;
    constexpr int kMiniEyeRows = 16;
    constexpr int kMiniEyeW    = kMiniEyeCols * oculus::Engine::kCellW; // 272
    constexpr int kMiniEyeH    = kMiniEyeRows * oculus::Engine::kCellH; // 192

    ImFont* g_iconFont  = nullptr;
    ImFont* g_boldFont  = nullptr;
    ImFont* g_smallBold = nullptr;
    ImFont* g_monoFont  = nullptr;
    ImFont* g_monoBold  = nullptr;

    constexpr const char* ICON_AIM    = "\xEF\x81\x9B";  // crosshairs  U+F05B
    constexpr const char* ICON_VISUAL = "\xEF\x81\xAE";  // eye         U+F06E
    constexpr const char* ICON_GEARS  = "\xEF\x82\x85";  // gears       U+F085
    constexpr const char* ICON_USER   = "\xEF\x80\x87";  // user        U+F007

    static const ImWchar kIconRanges[] =
    {
        0xF007, 0xF007,
        0xF05B, 0xF05B,
        0xF06E, 0xF06E,
        0xF085, 0xF085,
        0,
    };

    inline float SmoothExp(float cur, float target, float speed, float dt)
    {
        float k = 1.0f - std::exp(-speed * std::clamp(dt, 0.0f, 0.1f));
        return cur + (target - cur) * k;
    }

    inline ImU32 LerpCol(ImU32 a, ImU32 b, float t)
    {
        t = std::clamp(t, 0.0f, 1.0f);
        int ar = (a >>  0) & 0xFF, ag = (a >>  8) & 0xFF, ab = (a >> 16) & 0xFF, aa = (a >> 24) & 0xFF;
        int br = (b >>  0) & 0xFF, bg = (b >>  8) & 0xFF, bb = (b >> 16) & 0xFF, ba = (b >> 24) & 0xFF;
        int r  = ar + static_cast<int>((br - ar) * t);
        int g  = ag + static_cast<int>((bg - ag) * t);
        int bl = ab + static_cast<int>((bb - ab) * t);
        int al = aa + static_cast<int>((ba - aa) * t);
        return IM_COL32(r, g, bl, al);
    }

    inline ImU32 WithAlpha(ImU32 col, float a)
    {
        uint32_t baseA = (col >> 24) & 0xFFu;
        uint32_t outA  = static_cast<uint32_t>(std::clamp(baseA * a, 0.0f, 255.0f));
        return (col & 0x00FFFFFFu) | (outA << 24);
    }

    static std::unordered_map<ImGuiID, float> g_animState;
    inline float AnimVal(const char* idStr, float target, float speed = 16.0f)
    {
        ImGuiID id = ImGui::GetID(idStr);
        auto it = g_animState.find(id);
        float cur = (it == g_animState.end()) ? target : it->second;
        cur = SmoothExp(cur, target, speed, ImGui::GetIO().DeltaTime);
        if (std::abs(cur - target) < 0.001f) cur = target;
        g_animState[id] = cur;
        return cur;
    }

    static std::string ExeDir()
    {
        char buf[MAX_PATH];
        DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
        if (n == 0 || n >= MAX_PATH)
            return std::string();
        std::string s(buf, n);
        size_t pos = s.find_last_of("\\/");
        if (pos == std::string::npos)
            return std::string();
        return s.substr(0, pos + 1);
    }

    struct GroupBoxState
    {
        ImVec2      p0{};
        float       width  = 270.0f;
        float       innerW = 242.0f;
        const char* title  = "";
    };
    static GroupBoxState g_box;

    void BeginGroupBox(const char* title, float width)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->ChannelsSplit(2);
        dl->ChannelsSetCurrent(1);

        g_box.p0     = ImGui::GetCursorScreenPos();
        g_box.width  = width;
        g_box.innerW = width - 28.0f;
        g_box.title  = title;

        ImGui::BeginGroup();
        ImGui::Indent(14.0f);
        ImGui::PushItemWidth(g_box.innerW);
        ImGui::Dummy(ImVec2(g_box.innerW, 11.0f));
    }

    void EndGroupBox()
    {
        ImGui::Dummy(ImVec2(g_box.innerW, 6.0f));
        ImGui::PopItemWidth();
        ImGui::Unindent(14.0f);
        ImGui::EndGroup();

        float maxY = ImGui::GetItemRectMax().y;
        ImVec2 p0  = g_box.p0;
        ImVec2 p1(p0.x + g_box.width, maxY);

        const float ga = ImGui::GetStyle().Alpha;

        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->ChannelsSetCurrent(0);
        dl->AddRectFilled(p0, p1, WithAlpha(IM_COL32(11, 8, 10, 255), ga));

        dl->ChannelsSetCurrent(1);
        dl->AddRect(p0, p1, WithAlpha(IM_COL32(54, 9, 17, 255), ga));
        dl->AddRect(ImVec2(p0.x + 1.0f, p0.y + 1.0f),
                    ImVec2(p1.x - 1.0f, p1.y - 1.0f),
                    WithAlpha(IM_COL32(18, 12, 15, 255), ga));

        // Gothic crimson corner ticks
        const float tk = 6.0f;
        const ImU32 tkCol = WithAlpha(IM_COL32(220, 22, 42, 230), ga);
        dl->AddLine(ImVec2(p0.x, p0.y), ImVec2(p0.x + tk, p0.y), tkCol);
        dl->AddLine(ImVec2(p0.x, p0.y), ImVec2(p0.x, p0.y + tk), tkCol);
        dl->AddLine(ImVec2(p1.x, p1.y), ImVec2(p1.x - tk, p1.y), tkCol);
        dl->AddLine(ImVec2(p1.x, p1.y), ImVec2(p1.x, p1.y - tk), tkCol);

        // Title pill with crimson // prefix
        if (g_monoBold) ImGui::PushFont(g_monoBold);
        else if (g_smallBold) ImGui::PushFont(g_smallBold);

        const char* prefix = "// ";
        ImVec2 ps = ImGui::CalcTextSize(prefix);
        ImVec2 ts = ImGui::CalcTextSize(g_box.title);
        float totW = ps.x + ts.x;
        float tx = p0.x + 12.0f;
        float ty = p0.y - ts.y * 0.5f;

        dl->AddRectFilled(ImVec2(tx - 5.0f, p0.y - 2.0f),
                          ImVec2(tx + totW + 5.0f, p0.y + 3.0f),
                          WithAlpha(IM_COL32(11, 8, 10, 255), ga));
        dl->AddText(ImVec2(tx, ty), WithAlpha(IM_COL32(232, 20, 40, 255), ga), prefix);
        dl->AddText(ImVec2(tx + ps.x + 1.0f, ty + 1.0f), WithAlpha(IM_COL32(0, 0, 0, 230), ga), g_box.title);
        dl->AddText(ImVec2(tx + ps.x, ty), WithAlpha(IM_COL32(230, 224, 228, 255), ga), g_box.title);

        if (g_monoBold || g_smallBold) ImGui::PopFont();

        dl->ChannelsMerge();
        ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y + 13.0f));
    }

    // Готический чекбокс 10x10 с кроваво-алым свечением при активации.
    bool OculusCheck(const char* id, const char* label, bool* v)
    {
        bool changed = false;
        const float boxSz = 10.0f;
        const float padX  = 10.0f;
        ImVec2 p  = ImGui::GetCursorScreenPos();
        ImVec2 ts = ImGui::CalcTextSize(label);
        float rowH = (ts.y > boxSz) ? ts.y : boxSz;

        ImGui::InvisibleButton(id, ImVec2(boxSz + padX + ts.x, rowH));
        if (ImGui::IsItemClicked()) { *v = !*v; changed = true; }
        bool hovered = ImGui::IsItemHovered();

        const float a = ImGui::GetStyle().Alpha;
        char animKey[96];
        std::snprintf(animKey, sizeof(animKey), "%s_on", id);
        float tOn = AnimVal(animKey, *v ? 1.0f : 0.0f, 18.0f);
        std::snprintf(animKey, sizeof(animKey), "%s_hov", id);
        float tHov = AnimVal(animKey, hovered ? 1.0f : 0.0f, 20.0f);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        float by = p.y + (rowH - boxSz) * 0.5f;
        ImVec2 b0(p.x, by), b1(p.x + boxSz, by + boxSz);

        ImU32 topC = WithAlpha(LerpCol(IM_COL32(24, 18, 21, 255), IM_COL32(235, 22, 42, 255), tOn), a);
        ImU32 botC = WithAlpha(LerpCol(IM_COL32(15, 11, 13, 255), IM_COL32(130, 8, 22, 255), tOn), a);
        dl->AddRectFilledMultiColor(b0, b1, topC, topC, botC, botC);

        // Subtle pure-white catchlight pixel inside active checkbox
        if (tOn > 0.25f)
        {
            dl->AddRectFilled(ImVec2(b0.x + 2.0f, b0.y + 2.0f),
                              ImVec2(b0.x + 4.0f, b0.y + 4.0f),
                              WithAlpha(IM_COL32(255, 236, 240, static_cast<int>(190 * tOn)), a));
        }

        ImU32 brd = WithAlpha(LerpCol(IM_COL32(62, 12, 20, 255), IM_COL32(255, 42, 64, 255), std::max(tHov, tOn * 0.6f)), a);
        dl->AddRect(ImVec2(b0.x - 1.0f, b0.y - 1.0f), ImVec2(b1.x + 1.0f, b1.y + 1.0f), brd);

        ImU32 txtCol = WithAlpha(LerpCol(IM_COL32(156, 150, 156, 255), IM_COL32(232, 226, 230, 255), std::max(tOn, tHov * 0.65f)), a);
        dl->AddText(ImVec2(p.x + boxSz + padX + 1.0f, p.y + 1.0f), WithAlpha(IM_COL32(0, 0, 0, 200), a), label);
        dl->AddText(ImVec2(p.x + boxSz + padX, p.y), txtCol, label);
        return changed;
    }

    bool OculusSliderF(const char* label, const char* id, float* v, float mn, float mx, const char* fmt)
    {
        bool changed = false;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float a = ImGui::GetStyle().Alpha;

        ImVec2 lp = ImGui::GetCursorScreenPos();
        float xOff = lp.x + 16.0f;
        float w    = g_box.innerW - 16.0f;

        dl->AddText(ImVec2(xOff + 1.0f, lp.y + 1.0f), WithAlpha(IM_COL32(0, 0, 0, 200), a), label);
        dl->AddText(ImVec2(xOff, lp.y), WithAlpha(IM_COL32(208, 202, 206, 255), a), label);

        const float labelH = ImGui::GetTextLineHeight();
        const float barY   = lp.y + labelH + 3.0f;
        const float barH   = 7.0f;
        const float hitH   = 14.0f;

        ImGui::SetCursorScreenPos(ImVec2(xOff, barY - 3.0f));
        ImGui::InvisibleButton(id, ImVec2(w, hitH));
        if (ImGui::IsItemActive())
        {
            float f = (ImGui::GetIO().MousePos.x - xOff) / w;
            f = std::clamp(f, 0.0f, 1.0f);
            float nv = mn + f * (mx - mn);
            if (nv != *v) { *v = nv; changed = true; }
        }
        bool hovered = ImGui::IsItemHovered() || ImGui::IsItemActive();

        char animKey[96];
        std::snprintf(animKey, sizeof(animKey), "%s_frac", id);
        float targetFrac = std::clamp((*v - mn) / (mx - mn), 0.0f, 1.0f);
        float visFrac    = ImGui::IsItemActive() ? targetFrac : AnimVal(animKey, targetFrac, 20.0f);
        if (ImGui::IsItemActive()) g_animState[ImGui::GetID(animKey)] = targetFrac;

        std::snprintf(animKey, sizeof(animKey), "%s_hov", id);
        float tHov = AnimVal(animKey, hovered ? 1.0f : 0.0f, 18.0f);

        ImVec2 t0(xOff, barY), t1(xOff + w, barY + barH);
        dl->AddRectFilledMultiColor(t0, t1,
            WithAlpha(IM_COL32(18, 13, 16, 255), a), WithAlpha(IM_COL32(18, 13, 16, 255), a),
            WithAlpha(IM_COL32(28, 19, 23, 255), a), WithAlpha(IM_COL32(28, 19, 23, 255), a));

        float fillX = xOff + visFrac * w;
        if (fillX > xOff + 1.0f)
        {
            dl->AddRectFilledMultiColor(t0, ImVec2(fillX, barY + barH),
                WithAlpha(IM_COL32(140, 10, 24, 255), a), WithAlpha(IM_COL32(242, 24, 44, 255), a),
                WithAlpha(IM_COL32(185, 14, 32, 255), a), WithAlpha(IM_COL32(95, 6, 16, 255), a));
            // White-silver catchlight head matching the 3D iris progress arc
            dl->AddRectFilled(
                ImVec2(std::max(xOff, fillX - 3.0f), barY),
                ImVec2(fillX, barY + barH),
                WithAlpha(IM_COL32(250, 240, 244, 255), a));
        }

        ImU32 brd = WithAlpha(LerpCol(IM_COL32(52, 10, 18, 255), IM_COL32(220, 24, 46, 255), tHov), a);
        dl->AddRect(ImVec2(t0.x - 1.0f, t0.y - 1.0f), ImVec2(t1.x + 1.0f, t1.y + 1.0f), brd);

        dl->AddText(ImVec2(xOff - 8.0f, barY - 4.0f), WithAlpha(IM_COL32(110, 82, 88, 255), a), "-");
        dl->AddText(ImVec2(xOff + w + 3.0f, barY - 4.0f), WithAlpha(IM_COL32(140, 82, 90, 255), a), "+");

        char buf[32];
        std::snprintf(buf, sizeof(buf), fmt, *v);
        if (g_monoFont) ImGui::PushFont(g_monoFont);
        ImVec2 vs = ImGui::CalcTextSize(buf);
        float vx = std::clamp(fillX - vs.x * 0.5f, xOff, xOff + w - vs.x);
        float vy = barY + (barH - vs.y) * 0.5f;
        dl->AddText(ImVec2(vx + 1.0f, vy + 1.0f), WithAlpha(IM_COL32(0, 0, 0, 255), a), buf);
        dl->AddText(ImVec2(vx - 1.0f, vy),        WithAlpha(IM_COL32(0, 0, 0, 220), a), buf);
        dl->AddText(ImVec2(vx, vy),               WithAlpha(IM_COL32(242, 236, 240, 255), a), buf);
        if (g_monoFont) ImGui::PopFont();

        ImGui::SetCursorScreenPos(ImVec2(lp.x, barY + barH + 7.0f));
        return changed;
    }

    bool OculusSliderI(const char* label, const char* id, int* v, int mn, int mx, const char* fmt, const char* maxText = nullptr)
    {
        float fv = static_cast<float>(*v);
        bool changed = false;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float a = ImGui::GetStyle().Alpha;

        ImVec2 lp = ImGui::GetCursorScreenPos();
        float xOff = lp.x + 16.0f;
        float w    = g_box.innerW - 16.0f;

        dl->AddText(ImVec2(xOff + 1.0f, lp.y + 1.0f), WithAlpha(IM_COL32(0, 0, 0, 200), a), label);
        dl->AddText(ImVec2(xOff, lp.y), WithAlpha(IM_COL32(208, 202, 206, 255), a), label);

        const float labelH = ImGui::GetTextLineHeight();
        const float barY   = lp.y + labelH + 3.0f;
        const float barH   = 7.0f;
        const float hitH   = 14.0f;

        ImGui::SetCursorScreenPos(ImVec2(xOff, barY - 3.0f));
        ImGui::InvisibleButton(id, ImVec2(w, hitH));
        if (ImGui::IsItemActive())
        {
            float f = (ImGui::GetIO().MousePos.x - xOff) / w;
            f = std::clamp(f, 0.0f, 1.0f);
            int nv = static_cast<int>(mn + f * (mx - mn) + 0.5f);
            if (nv != *v) { *v = nv; changed = true; }
        }
        bool hovered = ImGui::IsItemHovered() || ImGui::IsItemActive();

        char animKey[96];
        std::snprintf(animKey, sizeof(animKey), "%s_frac", id);
        float targetFrac = std::clamp((fv - mn) / static_cast<float>(mx - mn), 0.0f, 1.0f);
        float visFrac    = ImGui::IsItemActive() ? targetFrac : AnimVal(animKey, targetFrac, 20.0f);
        if (ImGui::IsItemActive()) g_animState[ImGui::GetID(animKey)] = targetFrac;

        std::snprintf(animKey, sizeof(animKey), "%s_hov", id);
        float tHov = AnimVal(animKey, hovered ? 1.0f : 0.0f, 18.0f);

        ImVec2 t0(xOff, barY), t1(xOff + w, barY + barH);
        dl->AddRectFilledMultiColor(t0, t1,
            WithAlpha(IM_COL32(18, 13, 16, 255), a), WithAlpha(IM_COL32(18, 13, 16, 255), a),
            WithAlpha(IM_COL32(28, 19, 23, 255), a), WithAlpha(IM_COL32(28, 19, 23, 255), a));

        float fillX = xOff + visFrac * w;
        if (fillX > xOff + 1.0f)
        {
            dl->AddRectFilledMultiColor(t0, ImVec2(fillX, barY + barH),
                WithAlpha(IM_COL32(140, 10, 24, 255), a), WithAlpha(IM_COL32(242, 24, 44, 255), a),
                WithAlpha(IM_COL32(185, 14, 32, 255), a), WithAlpha(IM_COL32(95, 6, 16, 255), a));
            dl->AddRectFilled(
                ImVec2(std::max(xOff, fillX - 3.0f), barY),
                ImVec2(fillX, barY + barH),
                WithAlpha(IM_COL32(250, 240, 244, 255), a));
        }

        ImU32 brd = WithAlpha(LerpCol(IM_COL32(52, 10, 18, 255), IM_COL32(220, 24, 46, 255), tHov), a);
        dl->AddRect(ImVec2(t0.x - 1.0f, t0.y - 1.0f), ImVec2(t1.x + 1.0f, t1.y + 1.0f), brd);

        dl->AddText(ImVec2(xOff - 8.0f, barY - 4.0f), WithAlpha(IM_COL32(110, 82, 88, 255), a), "-");
        dl->AddText(ImVec2(xOff + w + 3.0f, barY - 4.0f), WithAlpha(IM_COL32(140, 82, 90, 255), a), "+");

        char buf[32];
        if (maxText && *v >= mx)
            std::snprintf(buf, sizeof(buf), "%s", maxText);
        else
            std::snprintf(buf, sizeof(buf), fmt, *v);

        if (g_monoFont) ImGui::PushFont(g_monoFont);
        ImVec2 vs = ImGui::CalcTextSize(buf);
        float vx = std::clamp(fillX - vs.x * 0.5f, xOff, xOff + w - vs.x);
        float vy = barY + (barH - vs.y) * 0.5f;
        dl->AddText(ImVec2(vx + 1.0f, vy + 1.0f), WithAlpha(IM_COL32(0, 0, 0, 255), a), buf);
        dl->AddText(ImVec2(vx - 1.0f, vy),        WithAlpha(IM_COL32(0, 0, 0, 220), a), buf);
        dl->AddText(ImVec2(vx, vy),               WithAlpha(IM_COL32(242, 236, 240, 255), a), buf);
        if (g_monoFont) ImGui::PopFont();

        ImGui::SetCursorScreenPos(ImVec2(lp.x, barY + barH + 7.0f));
        return changed;
    }

    bool OculusButton(const char* label, float height = 24.0f)
    {
        ImVec2 p = ImGui::GetCursorScreenPos();
        float xOff = p.x + 16.0f;
        float w    = g_box.innerW - 16.0f;

        ImGui::SetCursorScreenPos(ImVec2(xOff, p.y));
        bool clicked = ImGui::InvisibleButton(label, ImVec2(w, height));
        bool hovered = ImGui::IsItemHovered();
        bool active  = ImGui::IsItemActive();

        const float a = ImGui::GetStyle().Alpha;
        char animKey[96];
        std::snprintf(animKey, sizeof(animKey), "%s_btn", label);
        float tHov = AnimVal(animKey, active ? 0.1f : (hovered ? 1.0f : 0.0f), 20.0f);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 b0(xOff, p.y), b1(xOff + w, p.y + height);

        ImU32 topC = WithAlpha(LerpCol(IM_COL32(22, 14, 18, 255), IM_COL32(125, 10, 24, 255), tHov), a);
        ImU32 botC = WithAlpha(LerpCol(IM_COL32(13, 9, 11, 255),  IM_COL32(62, 4, 12, 255),   tHov), a);
        dl->AddRectFilledMultiColor(b0, b1, topC, topC, botC, botC);

        ImU32 innerBrd = WithAlpha(LerpCol(IM_COL32(64, 12, 20, 255), IM_COL32(245, 28, 48, 255), tHov), a);
        dl->AddRect(b0, b1, innerBrd);
        dl->AddRect(ImVec2(b0.x - 1.0f, b0.y - 1.0f),
                    ImVec2(b1.x + 1.0f, b1.y + 1.0f),
                    WithAlpha(IM_COL32(0, 0, 0, 255), a));

        if (tHov > 0.15f)
        {
            const float tk = 5.0f;
            ImU32 tkCol = WithAlpha(IM_COL32(245, 228, 232, static_cast<int>(210 * tHov)), a);
            dl->AddLine(b0, ImVec2(b0.x + tk, b0.y), tkCol);
            dl->AddLine(b0, ImVec2(b0.x, b0.y + tk), tkCol);
            dl->AddLine(b1, ImVec2(b1.x - tk, b1.y), tkCol);
            dl->AddLine(b1, ImVec2(b1.x, b1.y - tk), tkCol);
        }

        if (g_smallBold) ImGui::PushFont(g_smallBold);
        ImVec2 ts = ImGui::CalcTextSize(label);
        float tx = xOff + (w - ts.x) * 0.5f;
        float ty = p.y  + (height - ts.y) * 0.5f;
        dl->AddText(ImVec2(tx + 1.0f, ty + 1.0f), WithAlpha(IM_COL32(0, 0, 0, 220), a), label);
        dl->AddText(ImVec2(tx, ty), WithAlpha(LerpCol(IM_COL32(204, 198, 202, 255), IM_COL32(250, 244, 246, 255), tHov), a), label);
        if (g_smallBold) ImGui::PopFont();

        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + height + 6.0f));
        return clicked;
    }

    bool OculusCombo(const char* id, const char* label, int* current, const char* const items[], int count)
    {
        bool changed = false;
        ImVec2 p = ImGui::GetCursorScreenPos();
        float xOff = p.x + 16.0f;
        float w    = g_box.innerW - 16.0f;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float a = ImGui::GetStyle().Alpha;

        if (label && label[0])
        {
            dl->AddText(ImVec2(xOff + 1.0f, p.y + 1.0f), WithAlpha(IM_COL32(0, 0, 0, 190), a), label);
            dl->AddText(ImVec2(xOff, p.y), WithAlpha(IM_COL32(208, 202, 206, 255), a), label);
            p.y += ImGui::GetTextLineHeight() + 3.0f;
        }

        const float h = 21.0f;
        ImGui::SetCursorScreenPos(ImVec2(xOff, p.y));
        if (ImGui::InvisibleButton(id, ImVec2(w, h)))
            ImGui::OpenPopup(id);
        bool hovered = ImGui::IsItemHovered();

        char animKey[96];
        std::snprintf(animKey, sizeof(animKey), "%s_hov", id);
        float tHov = AnimVal(animKey, hovered ? 1.0f : 0.0f, 18.0f);

        ImVec2 b0(xOff, p.y), b1(xOff + w, p.y + h);
        ImU32 topC = WithAlpha(LerpCol(IM_COL32(22, 15, 18, 255), IM_COL32(36, 17, 22, 255), tHov), a);
        ImU32 botC = WithAlpha(IM_COL32(14, 10, 12, 255), a);
        dl->AddRectFilledMultiColor(b0, b1, topC, topC, botC, botC);
        dl->AddRect(b0, b1, WithAlpha(LerpCol(IM_COL32(58, 11, 19, 255), IM_COL32(220, 22, 42, 255), tHov), a));
        dl->AddRect(ImVec2(b0.x - 1.0f, b0.y - 1.0f),
                    ImVec2(b1.x + 1.0f, b1.y + 1.0f),
                    WithAlpha(IM_COL32(0, 0, 0, 255), a));

        const char* curTxt = (*current >= 0 && *current < count) ? items[*current] : "";
        ImVec2 ts = ImGui::CalcTextSize(curTxt);
        dl->AddText(ImVec2(xOff + 8.0f, p.y + (h - ts.y) * 0.5f),
                    WithAlpha(IM_COL32(224, 218, 222, 255), a), curTxt);

        float ax = b1.x - 11.0f, ay = p.y + h * 0.5f - 1.5f;
        dl->AddTriangleFilled(ImVec2(ax - 3.5f, ay),
                              ImVec2(ax + 3.5f, ay),
                              ImVec2(ax, ay + 4.0f),
                              WithAlpha(LerpCol(IM_COL32(155, 24, 38, 255), IM_COL32(255, 42, 62, 255), tHov), a));

        ImGui::SetNextWindowPos(ImVec2(xOff, p.y + h + 1.0f));
        ImGui::SetNextWindowSize(ImVec2(w, 0.0f));
        if (ImGui::BeginPopup(id, ImGuiWindowFlags_NoMove))
        {
            for (int i = 0; i < count; ++i)
            {
                bool sel = (i == *current);
                ImGui::PushStyleColor(ImGuiCol_Text,
                    sel ? ImVec4(0.95f, 0.14f, 0.24f, 1.0f) : ImVec4(0.82f, 0.80f, 0.82f, 1.0f));
                if (ImGui::Selectable(items[i], sel))
                {
                    *current = i;
                    changed = true;
                }
                ImGui::PopStyleColor();
            }
            ImGui::EndPopup();
        }

        ImGui::SetCursorScreenPos(ImVec2(p.x - 16.0f, p.y + h + 7.0f));
        return changed;
    }

    void OculusInfoRow(const char* label, const char* value, ImU32 valCol)
    {
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float a = ImGui::GetStyle().Alpha;

        dl->AddText(ImVec2(p.x + 1.0f, p.y + 1.0f), WithAlpha(IM_COL32(0, 0, 0, 190), a), label);
        dl->AddText(ImVec2(p.x, p.y), WithAlpha(IM_COL32(158, 152, 158, 255), a), label);

        if (g_monoFont) ImGui::PushFont(g_monoFont);
        ImVec2 vs = ImGui::CalcTextSize(value);
        float vx = p.x + g_box.innerW - vs.x;
        dl->AddText(ImVec2(vx + 1.0f, p.y + 1.0f), WithAlpha(IM_COL32(0, 0, 0, 210), a), value);
        dl->AddText(ImVec2(vx, p.y), WithAlpha(valCol, a), value);
        if (g_monoFont) ImGui::PopFont();

        ImGui::Dummy(ImVec2(g_box.innerW, ImGui::GetTextLineHeight() + 2.0f));
    }
}

static std::string KeyName(int vk)
{
    if (vk <= 0) return "-";
    switch (vk)
    {
    case VK_LBUTTON:  return "LMB";
    case VK_RBUTTON:  return "RMB";
    case VK_MBUTTON:  return "MMB";
    case VK_XBUTTON1: return "X1";
    case VK_XBUTTON2: return "X2";
    case VK_MENU:     return "ALT";
    case VK_LMENU:    return "LALT";
    case VK_RMENU:    return "RALT";
    case VK_SHIFT:    return "SHIFT";
    case VK_LSHIFT:   return "LSHIFT";
    case VK_RSHIFT:   return "RSHIFT";
    case VK_CONTROL:  return "CTRL";
    case VK_LCONTROL: return "LCTRL";
    case VK_RCONTROL: return "RCTRL";
    case VK_SPACE:    return "SPACE";
    case VK_TAB:      return "TAB";
    case VK_RETURN:   return "ENTER";
    case VK_BACK:     return "BACK";
    case VK_DELETE:   return "DEL";
    case VK_INSERT:   return "INS";
    case VK_HOME:     return "HOME";
    case VK_END:      return "END";
    case VK_PRIOR:    return "PGUP";
    case VK_NEXT:     return "PGDN";
    case VK_LEFT:     return "LEFT";
    case VK_RIGHT:    return "RIGHT";
    case VK_UP:       return "UP";
    case VK_DOWN:     return "DOWN";
    case VK_CAPITAL:  return "CAPS";
    case VK_ESCAPE:   return "ESC";
    case VK_MULTIPLY: return "NUM*";
    case VK_ADD:      return "NUM+";
    case VK_SUBTRACT: return "NUM-";
    case VK_DECIMAL:  return "NUM.";
    case VK_DIVIDE:   return "NUM/";
    case VK_OEM_1:    return ";";
    case VK_OEM_PLUS: return "=";
    case VK_OEM_COMMA:return ",";
    case VK_OEM_MINUS:return "-";
    case VK_OEM_PERIOD:return ".";
    case VK_OEM_2:    return "/";
    case VK_OEM_3:    return "`";
    case VK_OEM_4:    return "[";
    case VK_OEM_5:    return "\\";
    case VK_OEM_6:    return "]";
    case VK_OEM_7:    return "'";
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
        return "NUM" + std::to_string(vk - VK_NUMPAD0);
    if (vk >= VK_F1 && vk <= VK_F24)
        return "F" + std::to_string(vk - VK_F1 + 1);
    if (vk >= '0' && vk <= '9')
        return std::string(1, static_cast<char>(vk));
    if (vk >= 'A' && vk <= 'Z')
        return std::string(1, static_cast<char>(vk));
    char b[16];
    std::snprintf(b, sizeof(b), "0x%02X", vk);
    return b;
}

// Строгий белый список реальных физических клавиш (исключает фантомные IME/драйверные VK,
// дубликаты обобщённых VK_SHIFT/CONTROL/MENU и системные хоткеи меню N/INS/F8).
static bool IsBindable(int vk)
{
    if (vk == 'N' || vk == VK_INSERT || vk == VK_F8)
        return false;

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
        return true;
    default:
        break;
    }
    if (vk >= '0' && vk <= '9') return true;
    if (vk >= 'A' && vk <= 'Z') return true;
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return true;
    if (vk >= VK_F1 && vk <= VK_F12) return true;
    return false;
}

Menu::Menu() = default;

Menu::~Menu()
{
    Destroy();
}

LRESULT CALLBACK Menu::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp))
        return 0;

    Menu* self = reinterpret_cast<Menu*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg)
    {
    case WM_MOUSEACTIVATE:
        if (!self || !self->m_grabFocus)
            return MA_NOACTIVATE;
        return MA_ACTIVATE;

    case WM_NCHITTEST:
    {
        POINT p{ static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)) };
        RECT r;
        GetWindowRect(hwnd, &r);
        constexpr int kTitleH  = 38;
        constexpr int kBtnZone = 42;
        if (p.y >= r.top && p.y <= r.top + kTitleH &&
            p.x >= r.left && p.x <= r.right - kBtnZone)
            return HTCAPTION;
        return HTCLIENT;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool Menu::Create(HINSTANCE hInst, const RECT& screenRect)
{
    m_hInst = hInst;

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = kMenuClass;
    RegisterClassExW(&wc);

    const int screenW = screenRect.right  - screenRect.left;
    const int screenH = screenRect.bottom - screenRect.top;
    int x = screenRect.left + (screenW - m_w) / 2;
    int y = screenRect.top  + (screenH - m_h) / 2 - 20;

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        kMenuClass, L"OCULUS // MENU", WS_POPUP,
        x, y, m_w, m_h,
        nullptr, nullptr, hInst, nullptr);

    if (!m_hwnd)
        return false;

    SetLayeredWindowAttributes(m_hwnd, 0, 255, LWA_ALPHA);
    SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

    if (!CreateDeviceAndSwapChain())
        return false;

    if (!CreateEyeResources())
        return false;

    oculus::Config eyeCfg{};
    eyeCfg.wakeUpOnStart        = true;
    eyeCfg.enableScanlines      = false; // Clean downscaled crispness in mini-eye
    eyeCfg.enablePhosphorTrail  = true;
    eyeCfg.enableReticle        = true;
    eyeCfg.enableSlitPupil      = true;
    eyeCfg.enableVignette       = true;
    eyeCfg.enablePeripheralMatrix = false;
    m_eye = std::make_unique<oculus::Engine>(kMiniEyeCols, kMiniEyeRows, eyeCfg);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGui_ImplWin32_Init(m_hwnd);
    ImGui_ImplDX11_Init(m_device, m_ctx);

    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;

    static const ImWchar ranges[] =
    {
        0x0020, 0x00FF,
        0x0400, 0x052F,
        0x2010, 0x205E,
        0x25A0, 0x25FF,
        0,
    };
    io.Fonts->Clear();
    io.FontDefault = io.Fonts->AddFontFromFileTTF(
        "C:\\Windows\\Fonts\\segoeui.ttf", 14.5f, nullptr, ranges);
    g_smallBold = io.Fonts->AddFontFromFileTTF(
        "C:\\Windows\\Fonts\\segoeuib.ttf", 14.0f, nullptr, ranges);
    g_boldFont = io.Fonts->AddFontFromFileTTF(
        "C:\\Windows\\Fonts\\segoeuib.ttf", 17.5f, nullptr, ranges);
    g_monoFont = io.Fonts->AddFontFromFileTTF(
        "C:\\Windows\\Fonts\\consola.ttf", 12.5f, nullptr, ranges);
    g_monoBold = io.Fonts->AddFontFromFileTTF(
        "C:\\Windows\\Fonts\\consolab.ttf", 12.5f, nullptr, ranges);

    std::string faPath = ExeDir() + "fa-solid-900.ttf";
    g_iconFont = io.Fonts->AddFontFromFileTTF(faPath.c_str(), 18.0f, nullptr, kIconRanges);
    if (!g_iconFont)
    {
        std::string faSub = ExeDir() + "fonts\\fa-solid-900.ttf";
        g_iconFont = io.Fonts->AddFontFromFileTTF(faSub.c_str(), 18.0f, nullptr, kIconRanges);
    }
    if (!g_iconFont)
        g_iconFont = io.Fonts->AddFontFromFileTTF("fonts\\fa-solid-900.ttf", 18.0f, nullptr, kIconRanges);

    SetStyle();
    return true;
}

void Menu::SetStyle()
{
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding    = 0.0f;
    st.ChildRounding     = 0.0f;
    st.FrameRounding     = 0.0f;
    st.PopupRounding     = 0.0f;
    st.GrabRounding      = 0.0f;
    st.TabRounding       = 0.0f;
    st.ScrollbarRounding = 0.0f;
    st.WindowBorderSize  = 0.0f;
    st.FrameBorderSize   = 1.0f;
    st.WindowPadding     = ImVec2(0, 0);
    st.FramePadding      = ImVec2(6, 4);
    st.ItemSpacing       = ImVec2(8, 5);
    st.ItemInnerSpacing  = ImVec2(6, 4);
    st.ScrollbarSize     = 4.0f;

    ImVec4* c = st.Colors;
    c[ImGuiCol_Text]                 = ImVec4(0.88f, 0.86f, 0.88f, 1.00f);
    c[ImGuiCol_TextDisabled]         = ImVec4(0.42f, 0.39f, 0.41f, 1.00f);
    c[ImGuiCol_WindowBg]             = ImVec4(0.020f, 0.016f, 0.020f, 1.00f);
    c[ImGuiCol_ChildBg]              = ImVec4(0.020f, 0.016f, 0.020f, 0.00f);
    c[ImGuiCol_PopupBg]              = ImVec4(0.055f, 0.039f, 0.047f, 1.00f);
    c[ImGuiCol_Border]               = ImVec4(0.280f, 0.035f, 0.070f, 1.00f);
    c[ImGuiCol_FrameBg]              = ImVec4(0.067f, 0.047f, 0.055f, 1.00f);
    c[ImGuiCol_FrameBgHovered]       = ImVec4(0.110f, 0.055f, 0.070f, 1.00f);
    c[ImGuiCol_FrameBgActive]        = ImVec4(0.160f, 0.060f, 0.080f, 1.00f);
    c[ImGuiCol_Header]               = ImVec4(0.220f, 0.040f, 0.070f, 0.65f);
    c[ImGuiCol_HeaderHovered]        = ImVec4(0.380f, 0.050f, 0.095f, 0.80f);
    c[ImGuiCol_HeaderActive]         = ImVec4(0.550f, 0.060f, 0.120f, 0.90f);
    c[ImGuiCol_ScrollbarBg]          = ImVec4(0.030f, 0.024f, 0.030f, 0.70f);
    c[ImGuiCol_ScrollbarGrab]        = ImVec4(0.320f, 0.055f, 0.090f, 1.00f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.600f, 0.070f, 0.130f, 1.00f);
    c[ImGuiCol_ScrollbarGrabActive]  = ImVec4(0.900f, 0.100f, 0.180f, 1.00f);
}

bool Menu::CreateDeviceAndSwapChain()
{
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount                        = 2;
    sd.BufferDesc.Width                   = 0;
    sd.BufferDesc.Height                  = 0;
    sd.BufferDesc.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator   = 0;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags                              = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage                        = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow                       = m_hwnd;
    sd.SampleDesc.Count                   = 1;
    sd.SampleDesc.Quality                 = 0;
    sd.Windowed                           = TRUE;
    sd.SwapEffect                         = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL got{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        levels, 2, D3D11_SDK_VERSION, &sd,
        &m_swap, &m_device, &got, &m_ctx);
    if (FAILED(hr))
        return false;

    ID3D11Texture2D* bb = nullptr;
    m_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb));
    if (!bb)
        return false;
    m_device->CreateRenderTargetView(bb, nullptr, &m_rtv);
    bb->Release();
    return m_rtv != nullptr;
}

bool Menu::CreateEyeResources()
{
    D3D11_TEXTURE2D_DESC td{};
    td.Width            = kMiniEyeW;
    td.Height           = kMiniEyeH;
    td.MipLevels        = 1;
    td.ArraySize        = 1;
    td.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage            = D3D11_USAGE_DYNAMIC;
    td.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
    td.CPUAccessFlags   = D3D11_CPU_ACCESS_WRITE;

    if (FAILED(m_device->CreateTexture2D(&td, nullptr, &m_eyeTex)))
        return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
    srvd.Format              = td.Format;
    srvd.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvd.Texture2D.MipLevels = 1;
    return SUCCEEDED(m_device->CreateShaderResourceView(m_eyeTex, &srvd, &m_eyeSrv));
}

void Menu::UpdateEye(float dt, const RuntimeInfo& info)
{
    if (!m_eye || !m_ctx || !m_eyeTex) return;

    POINT curPt{};
    GetCursorPos(&curPt);
    // Mini-eye widget center in client coordinates: x ~ 67, y ~ 82
    POINT eyeCenter{ 67, 82 };
    ClientToScreen(m_hwnd, &eyeCenter);
    float dx = static_cast<float>(curPt.x - eyeCenter.x);
    float dy = static_cast<float>(curPt.y - eyeCenter.y);

    if (info.aimHeld || info.alwaysOn)
    {
        m_eye->SetThreatFloor(0.76f);
        m_eye->SetLoaderState(oculus::LoaderState::AuthFocus);
    }
    else if (info.targets > 0)
    {
        m_eye->SetThreatFloor(0.32f);
        m_eye->SetLoaderState(oculus::LoaderState::Idle);
    }
    else
    {
        m_eye->SetThreatFloor(0.0f);
        m_eye->SetLoaderState(m_listening ? oculus::LoaderState::PrivacySquint : oculus::LoaderState::Idle);
    }

    m_eye->Update(dt, dx, dy, 460.0f);
    const uint32_t* rgba = m_eye->RenderPixelsRGBA();

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(m_ctx->Map(m_eyeTex, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
    {
        const uint8_t* src = reinterpret_cast<const uint8_t*>(rgba);
        uint8_t*       dst = static_cast<uint8_t*>(mapped.pData);
        const size_t   rowBytes = static_cast<size_t>(kMiniEyeW) * 4;
        for (int y = 0; y < kMiniEyeH; ++y)
            std::memcpy(dst + static_cast<size_t>(y) * mapped.RowPitch, src + static_cast<size_t>(y) * rowBytes, rowBytes);
        m_ctx->Unmap(m_eyeTex, 0);
    }
}

void Menu::ReleaseDeviceResources()
{
    if (m_eyeSrv) { m_eyeSrv->Release(); m_eyeSrv = nullptr; }
    if (m_eyeTex) { m_eyeTex->Release(); m_eyeTex = nullptr; }
    if (m_rtv)    { m_rtv->Release();    m_rtv    = nullptr; }
    if (m_ctx)    { m_ctx->ClearState(); m_ctx->Release(); m_ctx = nullptr; }
    if (m_swap)   { m_swap->Release();   m_swap   = nullptr; }
    if (m_device) { m_device->Release(); m_device = nullptr; }
}

bool Menu::RecreateDevice()
{
    if (!m_hwnd) return false;
    if (ImGui::GetCurrentContext() != nullptr && m_device)
        ImGui_ImplDX11_Shutdown();
    ReleaseDeviceResources();

    if (!CreateDeviceAndSwapChain() || !CreateEyeResources())
    {
        ReleaseDeviceResources();
        return false;
    }
    if (ImGui::GetCurrentContext() != nullptr)
        ImGui_ImplDX11_Init(m_device, m_ctx);
    return true;
}

void Menu::Destroy()
{
    m_eye.reset();
    if (ImGui::GetCurrentContext() != nullptr)
    {
        if (m_device)
            ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }

    ReleaseDeviceResources();
    if (m_hwnd)   { DestroyWindow(m_hwnd); m_hwnd = nullptr; }
}

void Menu::SetVisible(bool v, bool grabFocus)
{
    m_grabFocus = grabFocus;

    if (v)
    {
        const bool wasClosed = !m_visible || m_closing;
        m_visible = true;
        m_closing = false;
        if (wasClosed && m_eye)
            m_eye->TriggerWakeUp();
        if (!m_hwnd) return;

        ClipCursor(nullptr);
        SetLayeredWindowAttributes(m_hwnd, 0, static_cast<BYTE>(std::clamp(m_openAnim, 0.05f, 1.0f) * 255.0f), LWA_ALPHA);

        if (grabFocus)
        {
            SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
            ShowWindow(m_hwnd, SW_SHOW);
            SetForegroundWindow(m_hwnd);
        }
        else
        {
            SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
        }
    }
    else
    {
        m_listening      = false;
        m_listenTarget   = nullptr;
        m_listenActive   = false;
        m_waitLmbRelease = false;
        if (m_visible)
            m_closing = true;
    }
}

void Menu::KeyBindTag(const char* id, int* key, bool allowClear, AimSettings& s)
{
    (void)s;
    char tag[32];
    const bool isThisListening = (m_listening && m_listenTarget == key);
    if (isThisListening)
        std::snprintf(tag, sizeof(tag), "[...]");
    else
        std::snprintf(tag, sizeof(tag), "[%s]", KeyName(*key).c_str());

    if (g_monoFont) ImGui::PushFont(g_monoFont);
    ImVec2 ts = ImGui::CalcTextSize(tag);
    ImVec2 cur = ImGui::GetCursorScreenPos();
    ImVec2 itemMin = ImGui::GetItemRectMin();
    ImVec2 itemMax = ImGui::GetItemRectMax();
    float tagX = g_box.p0.x + 14.0f + g_box.innerW - ts.x;
    float tagY = itemMin.y;
    float hitW = ts.x + 4.0f;
    float hitH = std::max(14.0f, itemMax.y - itemMin.y);

    ImGui::SetCursorScreenPos(ImVec2(tagX, tagY));
    ImGui::InvisibleButton(id, ImVec2(hitW, hitH));
    bool hovered = ImGui::IsItemHovered();

    if (isThisListening)
    {
        m_listenTagRect.left   = static_cast<LONG>(tagX - 4.0f);
        m_listenTagRect.top    = static_cast<LONG>(tagY - 2.0f);
        m_listenTagRect.right  = static_cast<LONG>(tagX + hitW + 4.0f);
        m_listenTagRect.bottom = static_cast<LONG>(tagY + hitH + 2.0f);
    }

    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !isThisListening)
    {
        m_listening      = true;
        m_listenTarget   = key;
        m_listenActive   = false;
        m_waitLmbRelease = true;
        m_listenTagRect  = {
            static_cast<LONG>(tagX - 4.0f),
            static_cast<LONG>(tagY - 2.0f),
            static_cast<LONG>(tagX + hitW + 4.0f),
            static_cast<LONG>(tagY + hitH + 2.0f)
        };
    }
    if (allowClear && ImGui::IsItemClicked(ImGuiMouseButton_Right))
    {
        *key = 0;
        if (m_listenTarget == key)
        {
            m_listening      = false;
            m_listenTarget   = nullptr;
            m_listenActive   = false;
            m_waitLmbRelease = false;
        }
    }
    if (hovered)
        ImGui::SetTooltip(allowClear
            ? "ЛКМ — бинд (повторный ЛКМ по [...] назначит LMB)\nПКМ / DEL — отключить, ESC — отмена"
            : "ЛКМ — переназначить, ESC — отмена");

    const float a = ImGui::GetStyle().Alpha;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 col = isThisListening ? IM_COL32(255, 28, 50, 255)
              : hovered         ? IM_COL32(236, 224, 226, 255)
                                : IM_COL32(142, 128, 134, 255);
    dl->AddText(ImVec2(tagX + 1.0f, tagY + 1.0f), WithAlpha(IM_COL32(0, 0, 0, 200), a), tag);
    dl->AddText(ImVec2(tagX, tagY), WithAlpha(col, a), tag);
    if (g_monoFont) ImGui::PopFont();

    ImGui::SetCursorScreenPos(cur);
}

Menu::Action Menu::Render(AimSettings& s,
                          std::atomic<float>& conf,
                          std::atomic<float>& iou,
                          const RuntimeInfo& info)
{
    Action action = Action::None;
    if (!m_visible)
        return action;
    if (!m_device || !m_swap || !m_rtv)
    {
        const ULONGLONG now = GetTickCount64();
        if (now - m_lastRetryMs < 500) return action;
        m_lastRetryMs = now;
        if (!RecreateDevice()) return action;
    }

    m_grabFocus = s.grabFocus;

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.001f, 0.05f);
    m_openAnim = SmoothExp(m_openAnim, m_closing ? 0.0f : 1.0f, 18.0f, dt);

    if (m_closing && m_openAnim <= 0.02f)
    {
        m_openAnim = 0.0f;
        m_closing  = false;
        m_visible  = false;
        if (m_hwnd)
            ShowWindow(m_hwnd, SW_HIDE);
        ImGui::EndFrame();
        return action;
    }

    if (m_hwnd)
    {
        BYTE winAlpha = static_cast<BYTE>(std::clamp(m_openAnim * 255.0f, 5.0f, 255.0f));
        SetLayeredWindowAttributes(m_hwnd, 0, winAlpha, LWA_ALPHA);
    }

    UpdateEye(dt, info);

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(static_cast<float>(m_w), static_cast<float>(m_h)));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoBringToFrontOnFocus;

    ImGui::Begin("##oculusmenu", nullptr, kFlags);

    ImDrawList* winDl = ImGui::GetWindowDrawList();
    const float W = static_cast<float>(m_w);
    const float H = static_cast<float>(m_h);

    static float animTime = 0.0f;
    animTime += dt;

    // 1) Тройная готическая рамка окна (void black + coagulated crimson + bevel)
    winDl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(5, 4, 5, 255));
    winDl->AddRect(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, 255));
    winDl->AddRect(ImVec2(1, 1), ImVec2(W - 1, H - 1), IM_COL32(72, 6, 15, 255));
    winDl->AddRect(ImVec2(2, 2), ImVec2(W - 2, H - 2), IM_COL32(18, 11, 14, 255));

    // Едва заметные CRT-сканлайны по всему фону
    for (int sy = 4; sy < m_h - 4; sy += 3)
        winDl->AddLine(ImVec2(3.0f, static_cast<float>(sy)), ImVec2(W - 3.0f, static_cast<float>(sy)),
                       IM_COL32(0, 0, 0, 28));

    // 2) Верхний готический хедер + бегущий алый скан-импульс
    constexpr float kHeaderH = 36.0f;
    const float hdrY0 = 3.0f;
    const float hdrY1 = hdrY0 + kHeaderH;
    winDl->AddRectFilled(ImVec2(3.0f, hdrY0), ImVec2(W - 3.0f, hdrY1), IM_COL32(8, 5, 7, 255));
    winDl->AddLine(ImVec2(3.0f, hdrY1), ImVec2(W - 3.0f, hdrY1), IM_COL32(68, 6, 14, 255));

    {
        float pulseX = 3.0f + std::fmod(animTime * 0.36f, 1.0f) * (W - 6.0f);
        float span   = 110.0f;
        winDl->AddRectFilledMultiColor(
            ImVec2(std::max(3.0f, pulseX - span), hdrY1 - 1.0f),
            ImVec2(std::min(W - 3.0f, pulseX), hdrY1 + 1.0f),
            IM_COL32(68, 6, 14, 0), IM_COL32(255, 28, 50, 235),
            IM_COL32(255, 28, 50, 235), IM_COL32(68, 6, 14, 0));
        winDl->AddRectFilledMultiColor(
            ImVec2(std::max(3.0f, pulseX), hdrY1 - 1.0f),
            ImVec2(std::min(W - 3.0f, pulseX + span * 0.4f), hdrY1 + 1.0f),
            IM_COL32(255, 28, 50, 235), IM_COL32(68, 6, 14, 0),
            IM_COL32(68, 6, 14, 0), IM_COL32(255, 28, 50, 235));
    }

    // Заголовок и live-статус в хедере
    {
        float cx = 18.0f, cy = hdrY0 + kHeaderH * 0.5f;
        winDl->AddQuadFilled(
            ImVec2(cx, cy - 5.0f), ImVec2(cx + 5.0f, cy),
            ImVec2(cx, cy + 5.0f), ImVec2(cx - 5.0f, cy),
            info.aimHeld ? IM_COL32(255, 28, 50, 255) : IM_COL32(210, 18, 36, 255));

        if (g_monoBold) ImGui::PushFont(g_monoBold);
        const char* title = "OCULUS // NEURAL TARGETING";
        winDl->AddText(ImVec2(32.0f, hdrY0 + 11.0f), IM_COL32(228, 222, 226, 255), title);
        ImVec2 ts = ImGui::CalcTextSize(title);

        const char* badge = info.alwaysOn ? "[ALWAYS ON]"
                          : (info.aimHeld ? "[OVERDRIVE]" : (info.targets > 0 ? "[TRACKING]" : "[STANDBY]"));
        ImU32 badgeCol    = (info.alwaysOn || info.aimHeld) ? IM_COL32(255, 28, 50, 255)
                          : (info.targets > 0 ? IM_COL32(232, 42, 62, 255) : IM_COL32(138, 132, 138, 220));
        winDl->AddText(ImVec2(32.0f + ts.x + 12.0f, hdrY0 + 11.0f), badgeCol, badge);
        if (g_monoBold) ImGui::PopFont();

        if (g_monoFont) ImGui::PushFont(g_monoFont);
        char rtBuf[64];
        std::snprintf(rtBuf, sizeof(rtBuf), "%s | DET:%.0f | TGT:%d",
                      info.gpu ? "DML" : "CPU", info.detFps, info.targets);
        ImVec2 rs = ImGui::CalcTextSize(rtBuf);
        winDl->AddText(ImVec2(W - rs.x - 42.0f, hdrY0 + 11.0f), IM_COL32(138, 130, 136, 220), rtBuf);
        if (g_monoFont) ImGui::PopFont();
    }

    // Кнопка закрытия '×'
    {
        float bsz = 22.0f;
        ImVec2 cp(W - bsz - 8.0f, hdrY0 + (kHeaderH - bsz) * 0.5f);
        ImGui::SetCursorScreenPos(cp);
        ImGui::InvisibleButton("##close", ImVec2(bsz, bsz));
        bool ch = ImGui::IsItemHovered();
        float tClose = AnimVal("close_hov", ch ? 1.0f : 0.0f, 20.0f);
        if (tClose > 0.02f)
            winDl->AddRectFilled(cp, ImVec2(cp.x + bsz, cp.y + bsz),
                                 IM_COL32(155, 12, 26, static_cast<int>(100 * tClose)));
        ImVec2 xs = ImGui::CalcTextSize("×");
        winDl->AddText(ImVec2(cp.x + (bsz - xs.x) * 0.5f, cp.y + (bsz - xs.y) * 0.5f),
                       LerpCol(IM_COL32(135, 128, 132, 255), IM_COL32(255, 36, 56, 255), tClose), "×");
        if (ImGui::IsItemClicked())
            SetVisible(false, m_grabFocus);
    }

    // 3) Сайдбар слева с живым мини-глазом OCULUS и готическими вкладками
    static int   section      = 0;
    static int   prevSection  = 0;
    static float tabSlideY    = -1.0f;
    static float contentAlpha = 1.0f;
    static float contentSlide = 0.0f;
    static int   presetIdx    = 0;
    static float flashT       = 0.0f;
    static const char* flashMsg = "";

    if (flashT > 0.0f) flashT = (flashT > dt) ? (flashT - dt) : 0.0f;

    if (section != prevSection)
    {
        contentAlpha = 0.0f;
        contentSlide = 10.0f;
        prevSection  = section;
    }
    contentAlpha = SmoothExp(contentAlpha, 1.0f, 16.0f, dt);
    contentSlide = SmoothExp(contentSlide, 0.0f, 16.0f, dt);

    constexpr float kSideW     = 128.0f;
    const float     contentTop = hdrY1 + 1.0f;
    const float     bodyH      = H - contentTop - 3.0f;
    const float     tabStartY  = contentTop + 114.0f;
    const float     tabH       = 56.0f;

    if (tabSlideY < 0.0f) tabSlideY = tabStartY + section * tabH;
    tabSlideY = SmoothExp(tabSlideY, tabStartY + section * tabH, 18.0f, dt);

    // Фон сайдбара + разделитель
    winDl->AddRectFilled(ImVec2(3.0f, contentTop), ImVec2(3.0f + kSideW, H - 3.0f),
                         IM_COL32(8, 6, 8, 255));
    winDl->AddLine(ImVec2(3.0f + kSideW, contentTop), ImVec2(3.0f + kSideW, H - 3.0f),
                   IM_COL32(54, 9, 17, 255));

    // Живой мини-глаз вверху сайдбара
    if (m_eyeSrv)
    {
        constexpr float miniW = 110.0f;
        constexpr float miniH = 78.0f;
        const float mx = 3.0f + (kSideW - miniW) * 0.5f;
        const float my = contentTop + 10.0f;

        winDl->AddRectFilled(ImVec2(mx - 1.0f, my - 1.0f), ImVec2(mx + miniW + 1.0f, my + miniH + 1.0f),
                             IM_COL32(0, 0, 0, 255));
        ImGui::SetCursorScreenPos(ImVec2(mx, my));
        ImGui::Image(reinterpret_cast<ImTextureID>(m_eyeSrv), ImVec2(miniW, miniH));
        if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && m_eye)
        {
            m_eye->TriggerThreatSpike(0.75f, 0.90f);
            m_eye->TriggerBlink(false);
        }
        winDl->AddRect(ImVec2(mx - 1.0f, my - 1.0f), ImVec2(mx + miniW + 1.0f, my + miniH + 1.0f),
                       info.aimHeld ? IM_COL32(232, 20, 40, 220) : IM_COL32(58, 9, 17, 255));

        if (g_monoFont) ImGui::PushFont(g_monoFont);
        const char* eyeTag = "OCULUS.EYE";
        ImVec2 es = ImGui::CalcTextSize(eyeTag);
        winDl->AddText(ImVec2(3.0f + (kSideW - es.x) * 0.5f, my + miniH + 4.0f),
                       IM_COL32(118, 86, 94, 220), eyeTag);
        if (g_monoFont) ImGui::PopFont();
        winDl->AddLine(ImVec2(12.0f, tabStartY - 8.0f), ImVec2(3.0f + kSideW - 9.0f, tabStartY - 8.0f),
                       IM_COL32(42, 8, 14, 255));
    }

    // Скользящий блок активной вкладки
    {
        float ay0 = tabSlideY;
        float ay1 = ay0 + tabH;
        winDl->AddRectFilledMultiColor(
            ImVec2(3.0f, ay0), ImVec2(3.0f + kSideW + 1.0f, ay1),
            IM_COL32(48, 6, 13, 180), IM_COL32(14, 9, 11, 235),
            IM_COL32(14, 9, 11, 235), IM_COL32(48, 6, 13, 180));
        winDl->AddLine(ImVec2(3.0f, ay0), ImVec2(3.0f + kSideW, ay0), IM_COL32(62, 10, 19, 255));
        winDl->AddLine(ImVec2(3.0f, ay1), ImVec2(3.0f + kSideW, ay1), IM_COL32(62, 10, 19, 255));
        // Алый индикатор слева от активной вкладки
        winDl->AddRectFilled(ImVec2(3.0f, ay0 + 8.0f), ImVec2(6.0f, ay1 - 8.0f),
                             IM_COL32(255, 28, 50, 255));
    }

    const char* kTabs[4]  = { "Аимбот", "Визуал", "Настройки", "Инфо" };
    const char* kIcons[4] = { ICON_AIM, ICON_VISUAL, ICON_GEARS, ICON_USER };

    for (int i = 0; i < 4; ++i)
    {
        float ty0 = tabStartY + i * tabH;
        ImGui::SetCursorScreenPos(ImVec2(3.0f, ty0));
        char tid[16];
        std::snprintf(tid, sizeof(tid), "##tab%d", i);
        if (ImGui::InvisibleButton(tid, ImVec2(kSideW, tabH)))
            section = i;
        bool hovered = ImGui::IsItemHovered();
        bool active  = (section == i);

        char animKey[24];
        std::snprintf(animKey, sizeof(animKey), "tab_col_%d", i);
        float tCol = AnimVal(animKey, active ? 1.0f : (hovered ? 0.50f : 0.0f), 16.0f);

        ImU32 iconCol = LerpCol(IM_COL32(105, 86, 92, 255), IM_COL32(245, 26, 48, 255), tCol);
        ImU32 textCol = LerpCol(IM_COL32(126, 120, 124, 255), IM_COL32(236, 228, 232, 255), tCol);

        if (g_iconFont)
        {
            ImGui::PushFont(g_iconFont);
            ImVec2 is = ImGui::CalcTextSize(kIcons[i]);
            float ix = 16.0f;
            float iy = ty0 + (tabH - is.y) * 0.5f;
            winDl->AddText(ImVec2(ix + 1.0f, iy + 1.0f), IM_COL32(0, 0, 0, 220), kIcons[i]);
            winDl->AddText(ImVec2(ix, iy), iconCol, kIcons[i]);
            ImGui::PopFont();
        }

        if (g_smallBold) ImGui::PushFont(g_smallBold);
        ImVec2 ts = ImGui::CalcTextSize(kTabs[i]);
        float tx = 44.0f;
        float ty = ty0 + (tabH - ts.y) * 0.5f;
        winDl->AddText(ImVec2(tx + 1.0f, ty + 1.0f), IM_COL32(0, 0, 0, 220), kTabs[i]);
        winDl->AddText(ImVec2(tx, ty), textCol, kTabs[i]);
        if (g_smallBold) ImGui::PopFont();
    }

    // Нижняя пометка в сайдбаре
    if (g_monoFont) ImGui::PushFont(g_monoFont);
    winDl->AddText(ImVec2(14.0f, H - 36.0f), IM_COL32(92, 78, 84, 220), "[N/INS] HIDE");
    winDl->AddText(ImVec2(14.0f, H - 22.0f), IM_COL32(138, 18, 34, 220), "[F8]    UNLOAD");
    if (g_monoFont) ImGui::PopFont();

    // 4) Контентная область с плавным fade-in + slide при смене вкладки
    const float contentX = 3.0f + kSideW + 16.0f;
    const float contentW = W - contentX - 16.0f;
    const float colGap   = 16.0f;
    const float colW     = (contentW - colGap) * 0.5f;

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, contentAlpha);
    ImGui::SetCursorScreenPos(ImVec2(contentX, contentTop + 14.0f + contentSlide));
    ImGui::BeginChild("##content", ImVec2(contentW + 8.0f, bodyH - 18.0f), false);

    const ImVec2 base   = ImGui::GetCursorScreenPos();
    const float  leftX  = base.x;
    const float  rightX = base.x + colW + colGap;

    switch (section)
    {
    case 0:   // АИМБОТ
    {
        ImGui::SetCursorScreenPos(ImVec2(leftX, base.y + 6.0f));
        BeginGroupBox("Aimbot", colW);
        OculusCheck("##aim_en", "Включить аим", &s.aimEnabled);
        KeyBindTag("##kb_aim1_main", &s.aimKey1, true, s);
        OculusCheck("##aim_ao", "Always On (автонаводка)", &s.alwaysOn);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Постоянное наведение без удержания кнопки.\nПо умолчанию переключается боковой клавишей мыши [X1].");
        KeyBindTag("##kb_ao_main", &s.alwaysOnKey, true, s);
        OculusCheck("##aim_sticky", "Лок на одной цели", &s.stickyLock);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Держит одну цель, пока она жива в FOV (не прыгает на других).\nКогда цель умирает/пропадает — автосвап на следующую без отпускания клавиши.");
        ImGui::Dummy(ImVec2(0, 4));
        OculusSliderI("FOV аима", "##aimFov", &s.aimFov,
                      AimSettings::AIMFOV_MIN, AimSettings::AIMFOV_MAX, "%d px");
        OculusSliderF("Сила доводки", "##strength", &s.aimStrength,
                      AimSettings::ST_MIN, AimSettings::ST_MAX, "%.2f");
        OculusSliderF("Сглаживание", "##smooth", &s.smoothness,
                      AimSettings::SM_MIN, AimSettings::SM_MAX, "%.2f");
        OculusSliderF("Макс. шаг мыши", "##maxStep", &s.aimMaxStep,
                      AimSettings::MS_MIN, AimSettings::MS_MAX, "%.0f px");
        OculusSliderF("Мёртвая зона", "##deadzone", &s.aimDeadzone,
                      AimSettings::DZ_MIN, AimSettings::DZ_MAX, "%.0f px");
        EndGroupBox();

        ImGui::SetCursorScreenPos(ImVec2(rightX, base.y + 6.0f));
        BeginGroupBox("Target & Detection", colW);
        {
            const char* kHeadModes[3] = { "Голова -> тело", "Только голова", "Только тело" };
            OculusCombo("##headMode", "Режим наведения", &s.headMode, kHeadModes, 3);
        }
        OculusSliderF("Высота точки (тело)", "##headFrac", &s.headFrac,
                      AimSettings::HD_MIN, AimSettings::HD_MAX, "%.2f");
        OculusSliderF("Порог головы", "##headConf", &s.headConf,
                      AimSettings::HC_MIN, AimSettings::HC_MAX, "%.2f");
        {
            float c = conf.load();
            if (OculusSliderF("Порог детекции (Conf)", "##conf", &c, 0.05f, 0.95f, "%.2f"))
                conf.store(c);
            float u = iou.load();
            if (OculusSliderF("Порог NMS (IoU)", "##iou", &u, 0.10f, 0.85f, "%.2f"))
                iou.store(u);
        }
        EndGroupBox();

        BeginGroupBox("Keybinds", colW);
        {
            ImVec2 rp = ImGui::GetCursorScreenPos();
            ImGui::TextColored(ImVec4(0.82f, 0.78f, 0.80f, contentAlpha), "Основная клавиша (Hold)");
            KeyBindTag("##kb_bind_1", &s.aimKey1, true, s);
            ImGui::SetCursorScreenPos(ImVec2(rp.x, rp.y + ImGui::GetTextLineHeight() + 6.0f));

            rp = ImGui::GetCursorScreenPos();
            ImGui::TextColored(ImVec4(0.82f, 0.78f, 0.80f, contentAlpha), "Доп. клавиша (Hold)");
            KeyBindTag("##kb_bind_2", &s.aimKey2, true, s);
            ImGui::SetCursorScreenPos(ImVec2(rp.x, rp.y + ImGui::GetTextLineHeight() + 6.0f));

            rp = ImGui::GetCursorScreenPos();
            ImGui::TextColored(ImVec4(0.95f, 0.22f, 0.32f, contentAlpha), "Тумблер Always On");
            KeyBindTag("##kb_bind_ao", &s.alwaysOnKey, true, s);
            ImGui::SetCursorScreenPos(ImVec2(rp.x, rp.y + ImGui::GetTextLineHeight() + 4.0f));
        }
        EndGroupBox();

        BeginGroupBox("Quick Swap", colW);
        {
            OculusCheck("##qs_en", "Свап двух ганов", &s.quickSwapEnabled);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("По нажатию клавиши свапает между двумя выбранными слотами (например 5 <-> 6).");
            KeyBindTag("##kb_qs_key", &s.quickSwapKey, true, s);

            ImVec2 rp = ImGui::GetCursorScreenPos();
            ImGui::TextColored(ImVec4(0.82f, 0.78f, 0.80f, contentAlpha), "Ган 1 (слот A)");
            KeyBindTag("##kb_qs_s1", &s.swapSlot1, true, s);
            ImGui::SetCursorScreenPos(ImVec2(rp.x, rp.y + ImGui::GetTextLineHeight() + 6.0f));

            rp = ImGui::GetCursorScreenPos();
            ImGui::TextColored(ImVec4(0.82f, 0.78f, 0.80f, contentAlpha), "Ган 2 (слот B)");
            KeyBindTag("##kb_qs_s2", &s.swapSlot2, true, s);
            ImGui::SetCursorScreenPos(ImVec2(rp.x, rp.y + ImGui::GetTextLineHeight() + 4.0f));
        }
        EndGroupBox();
        break;
    }

    case 1:   // ВИЗУАЛ
    {
        ImGui::SetCursorScreenPos(ImVec2(leftX, base.y + 6.0f));
        BeginGroupBox("ESP & Overlay", colW);
        OculusCheck("##v_boxes", "Боксы целей", &s.showBoxes);
        OculusCheck("##v_heads", "Боксы голов", &s.showHeadBoxes);
        OculusCheck("##v_line",  "Линия до цели", &s.showLine);
        OculusCheck("##v_cross", "Крестик по центру", &s.showCrosshair);
        OculusCheck("##v_fov",   "Квадрат зоны наводки", &s.showFov);
        OculusCheck("##v_log",   "Панель телеметрии", &s.showLog);
        EndGroupBox();

        ImGui::SetCursorScreenPos(ImVec2(rightX, base.y + 6.0f));
        BeginGroupBox("Performance", colW);
        OculusSliderI("Лимит DET FPS (YOLO)", "##detMaxFps", &s.detMaxFps,
                      AimSettings::DETFPS_MIN, AimSettings::DETFPS_MAX, "%d fps", "Без лимита");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Ограничивает нагрузку DirectML на видеокарту.\n100-120 fps обычно убирают фризы игры без потери плавности аима.");
        OculusSliderI("Лимит UI FPS", "##uiMaxFps", &s.uiMaxFps,
                      AimSettings::UIFPS_MIN, AimSettings::UIFPS_MAX, "%d fps", "Без лимита");
        ImGui::Dummy(ImVec2(0, 2));
        OculusCheck("##v_grab", "Перехват фокуса (для курсора)", &s.grabFocus);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Выкл (по умолч.): меню открывается поверх игры без сворачивания.\nВкл: отдаёт фокус окну меню (если игра жёстко держит мышь).");
        EndGroupBox();
        break;
    }

    case 2:   // НАСТРОЙКИ И ПРЕСЕТЫ
    {
        ImGui::SetCursorScreenPos(ImVec2(leftX, base.y + 6.0f));
        BeginGroupBox("Miscellaneous", colW);
        OculusSliderI("Override FOV", "##m_fov", &s.aimFov,
                      AimSettings::AIMFOV_MIN, AimSettings::AIMFOV_MAX, "%d px");
        OculusCheck("##m_aim",   "Aimbot active", &s.aimEnabled);
        KeyBindTag("##kb_misc_1", &s.aimKey1, true, s);
        OculusCheck("##m_ao",    "Always On toggle", &s.alwaysOn);
        KeyBindTag("##kb_misc_ao", &s.alwaysOnKey, true, s);
        OculusCheck("##m_boxes", "Show player boxes", &s.showBoxes);
        OculusCheck("##m_heads", "Show head boxes", &s.showHeadBoxes);
        OculusCheck("##m_line",  "Show snapline", &s.showLine);
        OculusCheck("##m_fov",   "Show FOV square", &s.showFov);
        OculusCheck("##m_log",   "Show debug HUD", &s.showLog);
        OculusCheck("##m_grab",  "Grab focus on menu open", &s.grabFocus);
        ImGui::Dummy(ImVec2(0, 4));
        if (OculusButton("Apply Legit Preset"))
        {
            s.aimStrength = 0.12f; s.smoothness = 0.22f; s.aimMaxStep = 20.0f;
            s.aimDeadzone = 9.0f;  s.aimFov = 320; s.headFrac = 0.30f; s.headConf = 0.60f;
            presetIdx = 0; flashMsg = "Пресет Legit применён"; flashT = 1.5f;
        }
        if (OculusButton("Apply Fast Preset"))
        {
            s.aimStrength = 0.24f; s.smoothness = 0.10f; s.aimMaxStep = 36.0f;
            s.aimDeadzone = 6.0f;  s.aimFov = 420; s.headFrac = 0.26f; s.headConf = 0.50f;
            presetIdx = 1; flashMsg = "Пресет Fast применён"; flashT = 1.5f;
        }
        EndGroupBox();

        ImGui::SetCursorScreenPos(ImVec2(rightX, base.y + 6.0f));
        BeginGroupBox("Runtime Status", colW);
        {
            char buf[48];
            OculusInfoRow("Статус аима",
                          info.alwaysOn ? "ALWAYS ON" : (info.aimHeld ? "АКТИВЕН" : (s.aimEnabled ? "готов" : "откл")),
                          (info.alwaysOn || info.aimHeld) ? IM_COL32(255, 28, 50, 255) : IM_COL32(180, 174, 178, 255));
            std::snprintf(buf, sizeof(buf), "%s", info.gpu ? "DirectML (GPU)" : "CPU");
            OculusInfoRow("Инференс", buf,
                          info.gpu ? IM_COL32(236, 224, 226, 255) : IM_COL32(232, 80, 90, 255));
            std::snprintf(buf, sizeof(buf), "%.0f / %.0f fps", info.capFps, info.detFps);
            OculusInfoRow("CAP / DET", buf, IM_COL32(215, 208, 212, 255));
            std::snprintf(buf, sizeof(buf), "%.0f fps (%.1f ms)", info.uiFps, info.infMs);
            OculusInfoRow("UI / Время", buf, IM_COL32(185, 176, 182, 255));
        }
        EndGroupBox();

        BeginGroupBox("Presets & Config", colW);
        {
            const char* kPresets[3] = { "Legit", "Fast", "Rage" };
            if (OculusCombo("##preset", nullptr, &presetIdx, kPresets, 3))
            {
                if (presetIdx == 0)
                {
                    s.aimStrength = 0.12f; s.smoothness = 0.22f; s.aimMaxStep = 20.0f;
                    s.aimDeadzone = 9.0f;  s.aimFov = 320; s.headFrac = 0.30f; s.headConf = 0.60f;
                }
                else if (presetIdx == 1)
                {
                    s.aimStrength = 0.24f; s.smoothness = 0.10f; s.aimMaxStep = 36.0f;
                    s.aimDeadzone = 6.0f;  s.aimFov = 420; s.headFrac = 0.26f; s.headConf = 0.50f;
                }
                else
                {
                    s.aimStrength = 0.45f; s.smoothness = 0.00f; s.aimMaxStep = 65.0f;
                    s.aimDeadzone = 2.0f;  s.aimFov = 640; s.headFrac = 0.24f; s.headConf = 0.40f;
                }
                flashMsg = "Пресет применён"; flashT = 1.5f;
            }
            if (OculusButton("Load"))
            {
                action = Action::Load;
                flashMsg = "Загружено из f6.cfg"; flashT = 1.5f;
            }
            if (OculusButton("Save"))
            {
                action = Action::Save;
                flashMsg = "Сохранено в f6.cfg"; flashT = 1.5f;
            }
            if (OculusButton("Reset"))
            {
                s = AimSettings{};
                conf.store(0.30f);
                iou.store(0.45f);
                action = Action::Save;
                flashMsg = "Сброшено по умолчанию"; flashT = 1.5f;
            }
            if (OculusButton("Unload"))
            {
                action = Action::Unload;
            }
            if (flashT > 0.0f)
            {
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 16.0f);
                ImGui::TextColored(ImVec4(0.95f, 0.14f, 0.24f, std::min(1.0f, flashT * 2.0f) * contentAlpha),
                                   "%s", flashMsg);
            }
        }
        EndGroupBox();
        break;
    }

    case 3:   // ИНФО
    {
        char buf[64];
        ImGui::SetCursorScreenPos(ImVec2(leftX, base.y + 6.0f));
        BeginGroupBox("Telemetry", colW);
        OculusInfoRow("Статус", info.alwaysOn ? "ALWAYS ON" : (info.aimHeld ? "OVERDRIVE" : "STANDBY"),
                      (info.alwaysOn || info.aimHeld) ? IM_COL32(255, 28, 50, 255) : IM_COL32(160, 154, 160, 255));
        std::snprintf(buf, sizeof(buf), "%d", info.targets);
        OculusInfoRow("Целей в кадре", buf,
                      info.targets > 0 ? IM_COL32(232, 20, 40, 255) : IM_COL32(200, 194, 198, 255));
        OculusInfoRow("Ускорение", info.gpu ? "DirectML (GPU)" : "CPU",
                      info.gpu ? IM_COL32(236, 224, 226, 255) : IM_COL32(232, 70, 88, 255));
        std::snprintf(buf, sizeof(buf), "%.0f fps", info.capFps);
        OculusInfoRow("Захват (CAP)", buf, IM_COL32(215, 208, 212, 255));
        std::snprintf(buf, sizeof(buf), "%.0f fps", info.detFps);
        OculusInfoRow("Детекция (DET)", buf, IM_COL32(215, 208, 212, 255));
        std::snprintf(buf, sizeof(buf), "%.2f ms", info.infMs);
        OculusInfoRow("Время YOLO", buf, IM_COL32(232, 86, 102, 255));
        std::snprintf(buf, sizeof(buf), "%.0f fps", info.uiFps);
        OculusInfoRow("Оверлей (UI)", buf, IM_COL32(200, 192, 198, 255));
        std::snprintf(buf, sizeof(buf), "%.3f", info.maxConf);
        OculusInfoRow("Max conf", buf, IM_COL32(236, 224, 226, 255));
        EndGroupBox();

        ImGui::SetCursorScreenPos(ImVec2(rightX, base.y + 6.0f));
        BeginGroupBox("Controls & Notes", colW);
        OculusInfoRow("Открыть / скрыть", "N / INSERT", IM_COL32(226, 220, 224, 255));
        OculusInfoRow("Always On (тумблер)", KeyName(s.alwaysOnKey).c_str(), IM_COL32(255, 28, 50, 255));
        {
            char swapLbl[32];
            std::snprintf(swapLbl, sizeof(swapLbl), "%s (%s/%s)",
                          KeyName(s.quickSwapKey).c_str(),
                          KeyName(s.swapSlot1).c_str(),
                          KeyName(s.swapSlot2).c_str());
            OculusInfoRow("Свап ганов", swapLbl, IM_COL32(236, 224, 226, 255));
        }
        OculusInfoRow("Выгрузить софт",   "F8",         IM_COL32(232, 20, 40, 255));
        ImGui::Dummy(ImVec2(0, 6));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + g_box.innerW);
        ImGui::TextColored(ImVec4(0.60f, 0.57f, 0.59f, contentAlpha),
            "Для отображения поверх игры без сворачивания используй в игре режим "
            "\"Без рамок\" (Borderless / Fullscreen Window).");
        ImGui::Dummy(ImVec2(0, 6));
        ImGui::TextColored(ImVec4(0.85f, 0.14f, 0.24f, contentAlpha),
            "OCULUS // GOTHIC 3D ENGINE\nКлик по глазу слева — тест отклика.");
        ImGui::PopTextWrapPos();
        EndGroupBox();
        break;
    }
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::End();

    // Ребинд клавиш (с защитой от фантомных VK, дубликатов и случайного клика LMB мимо тега)
    if (m_listening && m_listenTarget)
    {
        auto stopListen = [&]()
        {
            m_listening      = false;
            m_listenTarget   = nullptr;
            m_listenActive   = false;
            m_waitLmbRelease = false;
        };

        auto assignBind = [&](int vk)
        {
            int prevVal = *m_listenTarget;
            *m_listenTarget = vk;
            // Убираем конфликты между биндами аима, Always On и Quick Swap
            if (vk > 0)
            {
                if (m_listenTarget == &s.alwaysOnKey)
                {
                    if (s.aimKey1 == vk)      s.aimKey1 = 0;
                    if (s.aimKey2 == vk)      s.aimKey2 = 0;
                    if (s.quickSwapKey == vk) s.quickSwapKey = 0;
                    if (s.swapSlot1 == vk)    s.swapSlot1 = 0;
                    if (s.swapSlot2 == vk)    s.swapSlot2 = 0;
                }
                else if (m_listenTarget == &s.aimKey1)
                {
                    if (s.aimKey2 == vk)      s.aimKey2 = 0;
                    if (s.alwaysOnKey == vk)  s.alwaysOnKey = 0;
                    if (s.quickSwapKey == vk) s.quickSwapKey = 0;
                    if (s.swapSlot1 == vk)    s.swapSlot1 = 0;
                    if (s.swapSlot2 == vk)    s.swapSlot2 = 0;
                }
                else if (m_listenTarget == &s.aimKey2)
                {
                    if (s.aimKey1 == vk)      s.aimKey1 = 0;
                    if (s.alwaysOnKey == vk)  s.alwaysOnKey = 0;
                    if (s.quickSwapKey == vk) s.quickSwapKey = 0;
                    if (s.swapSlot1 == vk)    s.swapSlot1 = 0;
                    if (s.swapSlot2 == vk)    s.swapSlot2 = 0;
                }
                else if (m_listenTarget == &s.quickSwapKey)
                {
                    if (s.aimKey1 == vk)     s.aimKey1 = 0;
                    if (s.aimKey2 == vk)     s.aimKey2 = 0;
                    if (s.alwaysOnKey == vk) s.alwaysOnKey = 0;
                    if (s.swapSlot1 == vk)   s.swapSlot1 = 0;
                    if (s.swapSlot2 == vk)   s.swapSlot2 = 0;
                }
                else if (m_listenTarget == &s.swapSlot1)
                {
                    if (s.swapSlot2 == vk)    s.swapSlot2 = (prevVal != vk ? prevVal : 0);
                    if (s.quickSwapKey == vk) s.quickSwapKey = 0;
                    if (s.aimKey1 == vk)      s.aimKey1 = 0;
                    if (s.aimKey2 == vk)      s.aimKey2 = 0;
                    if (s.alwaysOnKey == vk)  s.alwaysOnKey = 0;
                }
                else if (m_listenTarget == &s.swapSlot2)
                {
                    if (s.swapSlot1 == vk)    s.swapSlot1 = (prevVal != vk ? prevVal : 0);
                    if (s.quickSwapKey == vk) s.quickSwapKey = 0;
                    if (s.aimKey1 == vk)      s.aimKey1 = 0;
                    if (s.aimKey2 == vk)      s.aimKey2 = 0;
                    if (s.alwaysOnKey == vk)  s.alwaysOnKey = 0;
                }
            }
            stopListen();
        };

        if (m_waitLmbRelease)
        {
            if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0)
                m_waitLmbRelease = false;
        }

        if (!m_listenActive)
        {
            for (int vk = 1; vk < 256; ++vk)
                m_snapshot[vk] = (GetAsyncKeyState(vk) & 0x8000) ? 1 : 0;
            m_listenActive = true;
        }
        else if ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0)
        {
            stopListen();
        }
        else if (((GetAsyncKeyState(VK_DELETE) & 0x8000) != 0 && !m_snapshot[VK_DELETE]) ||
                 ((GetAsyncKeyState(VK_BACK)   & 0x8000) != 0 && !m_snapshot[VK_BACK]))
        {
            assignBind(0);
        }
        else
        {
            for (int vk = 1; vk < 256; ++vk)
            {
                bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
                if (down && !m_snapshot[vk])
                {
                    if (vk == VK_LBUTTON)
                    {
                        if (!m_waitLmbRelease)
                        {
                            ImVec2 mp = ImGui::GetIO().MousePos;
                            bool insideTag =
                                mp.x >= static_cast<float>(m_listenTagRect.left)  &&
                                mp.x <= static_cast<float>(m_listenTagRect.right) &&
                                mp.y >= static_cast<float>(m_listenTagRect.top)   &&
                                mp.y <= static_cast<float>(m_listenTagRect.bottom);
                            if (insideTag)
                                assignBind(VK_LBUTTON);
                            else
                                stopListen(); // Клик мимо [...] отменяет ребинд, а не вешает LMB
                            break;
                        }
                    }
                    else if (vk == VK_RBUTTON)
                    {
                        ImVec2 mp = ImGui::GetIO().MousePos;
                        bool insideTag =
                            mp.x >= static_cast<float>(m_listenTagRect.left)  &&
                            mp.x <= static_cast<float>(m_listenTagRect.right) &&
                            mp.y >= static_cast<float>(m_listenTagRect.top)   &&
                            mp.y <= static_cast<float>(m_listenTagRect.bottom);
                        if (!insideTag)
                        {
                            assignBind(VK_RBUTTON);
                            break;
                        }
                    }
                    else if (IsBindable(vk))
                    {
                        assignBind(vk);
                        break;
                    }
                }
                m_snapshot[vk] = down ? 1 : 0;
            }
        }
    }

    ImGui::Render();

    D3D11_VIEWPORT vp{};
    vp.Width    = static_cast<float>(m_w);
    vp.Height   = static_cast<float>(m_h);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    m_ctx->RSSetViewports(1, &vp);
    m_ctx->OMSetRenderTargets(1, &m_rtv, nullptr);
    const float clear[4] = { 0.020f, 0.016f, 0.020f, 1.0f };
    m_ctx->ClearRenderTargetView(m_rtv, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    HRESULT hr = m_swap->Present(0, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET)
    {
        if (ImGui::GetCurrentContext() != nullptr && m_device)
            ImGui_ImplDX11_Shutdown();
        ReleaseDeviceResources();
    }
    return action;
}
