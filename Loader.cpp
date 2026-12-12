#include "Loader.h"
#include "YoloDetector.h"
#include "ScreenCapture.h"
#include "oculus_eye.hpp"

#include <imgui.h>
#include <imgui_impl_win32.h>
#include <imgui_impl_dx11.h>

#include <d3d11.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace
{
    constexpr wchar_t kLoaderClass[] = L"OculusAimLoaderWndClass";
    constexpr int kEyeCols   = 88;
    constexpr int kEyeRows   = 38;
    constexpr int kEyeW      = kEyeCols * oculus::Engine::kCellW; // 704 px (1:1 pixel-perfect)
    constexpr int kEyeH      = kEyeRows * oculus::Engine::kCellH; // 456 px
    constexpr int kBorder    = 3;
    constexpr int kHeaderH   = 34;
    constexpr int kDeckH     = 134;
    constexpr int kWinW      = kEyeW + kBorder * 2;               // 710 px
    constexpr int kWinH      = kBorder * 2 + kHeaderH + kEyeH + kDeckH; // 626 px

    inline float SmoothExp(float cur, float target, float speed, float dt)
    {
        float k = 1.0f - std::exp(-speed * std::clamp(dt, 0.0f, 0.1f));
        return cur + (target - cur) * k;
    }

    inline ImU32 LerpCol(ImU32 a, ImU32 b, float t)
    {
        t = std::clamp(t, 0.0f, 1.0f);
        int ar = (a >> 0) & 0xFF, ag = (a >> 8) & 0xFF, ab = (a >> 16) & 0xFF, aa = (a >> 24) & 0xFF;
        int br = (b >> 0) & 0xFF, bg = (b >> 8) & 0xFF, bb = (b >> 16) & 0xFF, ba = (b >> 24) & 0xFF;
        return IM_COL32(
            ar + static_cast<int>((br - ar) * t),
            ag + static_cast<int>((bg - ag) * t),
            ab + static_cast<int>((bb - ab) * t),
            aa + static_cast<int>((ba - aa) * t));
    }

    std::wstring ExeDirW()
    {
        wchar_t buf[MAX_PATH]{};
        DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return L"";
        std::wstring s(buf, n);
        size_t pos = s.find_last_of(L"\\/");
        return (pos == std::wstring::npos) ? L"" : s.substr(0, pos + 1);
    }

    std::string WideToUtf8(const std::wstring& w)
    {
        if (w.empty()) return {};
        int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (len <= 1) return {};
        std::string out(static_cast<size_t>(len - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, out.data(), len, nullptr, nullptr);
        return out;
    }

    std::wstring Utf8ToWide(const std::string& s)
    {
        if (s.empty()) return {};
        int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
        if (len <= 1) return {};
        std::wstring out(static_cast<size_t>(len - 1), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), len);
        return out;
    }

    bool FileExistsW(const std::wstring& path)
    {
        if (path.empty()) return false;
        DWORD attr = GetFileAttributesW(path.c_str());
        return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
    }

    std::wstring ResolveOnnxPath(const std::wstring& raw)
    {
        if (FileExistsW(raw)) return raw;
        std::wstring inExe = ExeDirW() + raw;
        if (FileExistsW(inExe)) return inExe;
        return raw;
    }

    struct LoaderApp
    {
        HWND                    hwnd      = nullptr;
        ID3D11Device*           device    = nullptr;
        ID3D11DeviceContext*    ctx       = nullptr;
        IDXGISwapChain*         swap      = nullptr;
        ID3D11RenderTargetView* rtv       = nullptr;
        ID3D11Texture2D*        eyeTex    = nullptr;
        ID3D11ShaderResourceView* eyeSrv  = nullptr;

        ImFont* fontUi       = nullptr;
        ImFont* fontUiBold   = nullptr;
        ImFont* fontMono     = nullptr;
        ImFont* fontMonoBold = nullptr;

        oculus::Engine eye{ kEyeCols, kEyeRows };

        bool  running        = true;
        bool  launchApproved = false;
        bool  useGpu         = true;
        bool  openMenu       = true;
        char  onnxBuf[260]{};

        enum class Phase { Idle, Initializing, SuccessHold, Closing, Error };
        Phase phase = Phase::Idle;

        std::atomic<bool>  workerDone    { false };
        std::atomic<bool>  workerOk      { false };
        std::atomic<float> workerTarget  { 0.0f  };
        std::mutex         msgMtx;
        std::string        workerStage   = "ОЖИДАНИЕ ЗАПУСКА";
        std::string        errorText;
        std::thread        workerThread;

        float visProgress   = 0.0f;
        float successTimer  = 0.0f;
        float windowAlpha   = 0.0f;
        float btnHoverAnim  = 0.0f;
        float gpuCheckAnim  = 1.0f;
        float menuCheckAnim = 1.0f;
        bool  closingCancel = false;
        bool  inputActive   = false;
        bool  enterPressed  = false;
        std::string cachedModelQuery;
        bool  cachedModelFound = false;
        ULONGLONG lastModelCheckMs = 0;
    };

    LRESULT CALLBACK LoaderWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp))
            return 0;

        auto* app = reinterpret_cast<LoaderApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        switch (msg)
        {
        case WM_NCHITTEST:
        {
            POINT p{ static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)) };
            RECT r{};
            GetWindowRect(hwnd, &r);
            constexpr int kBtnZone = 60;
            if (p.y >= r.top && p.y <= r.top + kBorder + kHeaderH &&
                p.x >= r.left && p.x <= r.right - kBtnZone)
            {
                return HTCAPTION;
            }
            return HTCLIENT;
        }
        case WM_KEYDOWN:
            if (app && !app->inputActive)
            {
                if (wp == VK_SPACE || wp == 'B')
                    app->eye.TriggerBlink((GetKeyState(VK_SHIFT) & 0x8000) != 0);
                else if (wp == 'G')
                    app->eye.TriggerGlitch(0.95f, 0.35f);
                else if (wp == 'V')
                    app->eye.MutableConfig().enableReticle = !app->eye.GetConfig().enableReticle;
                else if (wp == 'P')
                {
                    auto& c = app->eye.MutableConfig();
                    bool next = !(c.enableScanlines && c.enablePhosphorTrail);
                    c.enableScanlines = next;
                    c.enablePhosphorTrail = next;
                }
                else if (wp == 'M')
                    app->eye.SetAutoGaze(!app->eye.IsAutoGaze());
                else if (wp == VK_RETURN && !(lp & (1 << 30)))
                    app->enterPressed = true;
                else if (wp == VK_ESCAPE && app->phase != LoaderApp::Phase::Initializing)
                    app->closingCancel = true;
            }
            return 0;
        case WM_CLOSE:
            if (app && app->phase != LoaderApp::Phase::Initializing)
                app->closingCancel = true;
            return 0;
        case WM_DESTROY:
            if (app) app->running = false;
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    bool InitDx11(LoaderApp& app)
    {
        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferCount                        = 2;
        sd.BufferDesc.Width                   = kWinW;
        sd.BufferDesc.Height                  = kWinH;
        sd.BufferDesc.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferDesc.RefreshRate.Numerator   = 60;
        sd.BufferDesc.RefreshRate.Denominator = 1;
        sd.BufferUsage                        = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow                       = app.hwnd;
        sd.SampleDesc.Count                   = 1;
        sd.Windowed                           = TRUE;
        sd.SwapEffect                         = DXGI_SWAP_EFFECT_DISCARD;

        const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
        D3D_FEATURE_LEVEL got{};
        if (FAILED(D3D11CreateDeviceAndSwapChain(
                nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                levels, 2, D3D11_SDK_VERSION, &sd,
                &app.swap, &app.device, &got, &app.ctx)))
        {
            return false;
        }

        ID3D11Texture2D* bb = nullptr;
        app.swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb));
        if (!bb) return false;
        HRESULT hr = app.device->CreateRenderTargetView(bb, nullptr, &app.rtv);
        bb->Release();
        if (FAILED(hr) || !app.rtv) return false;

        D3D11_TEXTURE2D_DESC td{};
        td.Width            = kEyeW;
        td.Height           = kEyeH;
        td.MipLevels        = 1;
        td.ArraySize        = 1;
        td.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage            = D3D11_USAGE_DYNAMIC;
        td.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
        td.CPUAccessFlags   = D3D11_CPU_ACCESS_WRITE;

        if (FAILED(app.device->CreateTexture2D(&td, nullptr, &app.eyeTex)))
            return false;

        D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
        srvd.Format                    = td.Format;
        srvd.ViewDimension             = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvd.Texture2D.MipLevels       = 1;
        if (FAILED(app.device->CreateShaderResourceView(app.eyeTex, &srvd, &app.eyeSrv)))
            return false;

        return true;
    }

    void UpdateEyeTexture(LoaderApp& app, const uint32_t* rgba)
    {
        if (!app.ctx || !app.eyeTex || !rgba) return;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(app.ctx->Map(app.eyeTex, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        {
            const uint8_t* src = reinterpret_cast<const uint8_t*>(rgba);
            uint8_t*       dst = static_cast<uint8_t*>(mapped.pData);
            const size_t   rowBytes = static_cast<size_t>(kEyeW) * 4;
            for (int y = 0; y < kEyeH; ++y)
                std::memcpy(dst + static_cast<size_t>(y) * mapped.RowPitch, src + static_cast<size_t>(y) * rowBytes, rowBytes);
            app.ctx->Unmap(app.eyeTex, 0);
        }
    }

    void CleanupLoader(LoaderApp& app)
    {
        if (app.workerThread.joinable())
            app.workerThread.join();

        if (ImGui::GetCurrentContext() != nullptr)
        {
            ImGui_ImplDX11_Shutdown();
            ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext();
        }
        if (app.eyeSrv) { app.eyeSrv->Release(); app.eyeSrv = nullptr; }
        if (app.eyeTex) { app.eyeTex->Release(); app.eyeTex = nullptr; }
        if (app.rtv)    { app.rtv->Release();    app.rtv    = nullptr; }
        if (app.ctx)    { app.ctx->ClearState(); app.ctx->Release(); app.ctx = nullptr; }
        if (app.swap)   { app.swap->Release();   app.swap   = nullptr; }
        if (app.device) { app.device->Release(); app.device = nullptr; }
        if (app.hwnd)   { DestroyWindow(app.hwnd); app.hwnd = nullptr; }
        UnregisterClassW(kLoaderClass, GetModuleHandleW(nullptr));
    }

    bool OculusCheck(const char* id, const char* label, bool* v, float& anim, bool disabled)
    {
        bool changed = false;
        const float boxSz = 10.0f;
        const float padX  = 9.0f;
        ImVec2 p  = ImGui::GetCursorScreenPos();
        ImVec2 ts = ImGui::CalcTextSize(label);
        float rowH = std::max(boxSz, ts.y);

        ImGui::InvisibleButton(id, ImVec2(boxSz + padX + ts.x + 4.0f, rowH));
        bool hovered = !disabled && ImGui::IsItemHovered();
        if (!disabled && ImGui::IsItemClicked())
        {
            *v = !*v;
            changed = true;
        }

        const float dt = ImGui::GetIO().DeltaTime;
        anim = SmoothExp(anim, *v ? 1.0f : 0.0f, 18.0f, dt);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        float by = p.y + (rowH - boxSz) * 0.5f;
        ImVec2 b0(p.x, by), b1(p.x + boxSz, by + boxSz);

        ImU32 fillTop = LerpCol(IM_COL32(18, 13, 15, 255), IM_COL32(232, 20, 40, 255), anim);
        ImU32 fillBot = LerpCol(IM_COL32(11, 8, 10, 255),  IM_COL32(128, 8, 22, 255),  anim);
        dl->AddRectFilledMultiColor(b0, b1, fillTop, fillTop, fillBot, fillBot);

        ImU32 brd = hovered ? IM_COL32(232, 20, 40, 255)
                            : LerpCol(IM_COL32(58, 10, 18, 255), IM_COL32(255, 58, 76, 255), anim);
        dl->AddRect(b0, b1, brd);

        ImU32 txtCol = disabled ? IM_COL32(100, 94, 98, 255)
                                : LerpCol(IM_COL32(158, 154, 158, 255), IM_COL32(228, 224, 228, 255),
                                          std::max(anim, hovered ? 0.65f : 0.0f));
        dl->AddText(ImVec2(p.x + boxSz + padX, p.y), txtCol, label);
        return changed;
    }

    void StartInitWorker(LoaderApp& app,
                         YoloDetector& det,
                         std::unique_ptr<ScreenCapture>& cap)
    {
        if (app.workerThread.joinable())
            app.workerThread.join();

        std::wstring raw = Utf8ToWide(app.onnxBuf);
        if (raw.empty()) raw = L"best.onnx";
        std::wstring resolved = ResolveOnnxPath(raw);

        if (!FileExistsW(resolved))
        {
            app.phase = LoaderApp::Phase::Error;
            {
                std::lock_guard<std::mutex> lk(app.msgMtx);
                app.errorText = "Файл модели не найден: " + WideToUtf8(raw);
                app.workerStage = "ERR // MODEL_NOT_FOUND";
            }
            app.eye.SetLoaderState(oculus::LoaderState::Error);
            return;
        }

        app.phase = LoaderApp::Phase::Initializing;
        app.workerDone.store(false);
        app.workerOk.store(false);
        app.workerTarget.store(0.12f);
        app.visProgress = 0.0f;
        app.eye.SetProgress(0.0f);
        app.eye.SetLoaderState(oculus::LoaderState::Loading);

        {
            std::lock_guard<std::mutex> lk(app.msgMtx);
            app.errorText.clear();
            app.workerStage = "ALLOCATING NEURAL RUNTIME...";
        }

        const bool useGpu = app.useGpu;
        app.workerThread = std::thread([&app, &det, &cap, resolved, useGpu]()
        {
            {
                std::lock_guard<std::mutex> lk(app.msgMtx);
                app.workerStage = useGpu ? "LOADING ONNX WEIGHTS (DIRECTML)..."
                                         : "LOADING ONNX WEIGHTS (CPU)...";
            }
            app.workerTarget.store(0.55f);

            if (!det.Initialize(resolved, useGpu))
            {
                std::lock_guard<std::mutex> lk(app.msgMtx);
                app.errorText = "Не удалось загрузить ONNX модель: " + WideToUtf8(resolved);
                app.workerStage = "ERR // ONNX_INIT_FAILED";
                app.workerOk.store(false);
                app.workerDone.store(true);
                return;
            }

            {
                std::lock_guard<std::mutex> lk(app.msgMtx);
                app.workerStage = "BINDING DXGI DESKTOP DUPLICATION...";
            }
            app.workerTarget.store(0.88f);

            ScreenCapture::Config cfg;
            cfg.fovWidth       = static_cast<UINT>(det.InputSize());
            cfg.fovHeight      = static_cast<UINT>(det.InputSize());
            cfg.frameTimeoutMs = 4;
            cfg.convertToBGR   = false;

            auto newCap = std::make_unique<ScreenCapture>(cfg);
            try
            {
                newCap->Initialize();
            }
            catch (const std::exception& e)
            {
                std::lock_guard<std::mutex> lk(app.msgMtx);
                app.errorText = std::string("Ошибка DXGI захвата: ") + e.what();
                app.workerStage = "ERR // DXGI_CAPTURE_FAILED";
                app.workerOk.store(false);
                app.workerDone.store(true);
                return;
            }

            cap = std::move(newCap);
            {
                std::lock_guard<std::mutex> lk(app.msgMtx);
                app.workerStage = "CALIBRATING OCULAR OVERLAY...";
            }
            app.workerTarget.store(1.0f);
            app.workerOk.store(true);
            app.workerDone.store(true);
        });
    }
}

bool Loader::Run(HINSTANCE hInst,
                 const std::wstring& initialOnnxPath,
                 YoloDetector& det,
                 std::unique_ptr<ScreenCapture>& cap,
                 LoaderOptions& outOpts)
{
    LoaderApp app{};
    app.useGpu   = outOpts.useGpu;
    app.openMenu = outOpts.openMenuOnLaunch;
    std::string initUtf8 = WideToUtf8(initialOnnxPath.empty() ? L"best.onnx" : initialOnnxPath);
    std::snprintf(app.onnxBuf, sizeof(app.onnxBuf), "%s", initUtf8.c_str());

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = LoaderWndProc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = kLoaderClass;
    RegisterClassExW(&wc);

    const int scrW = GetSystemMetrics(SM_CXSCREEN);
    const int scrH = GetSystemMetrics(SM_CYSCREEN);
    const int posX = std::max(0, (scrW - kWinW) / 2);
    const int posY = std::max(0, (scrH - kWinH) / 2 - 16);

    app.hwnd = CreateWindowExW(
        WS_EX_LAYERED,
        kLoaderClass, L"OCULUS // LOADER",
        WS_POPUP | WS_MINIMIZEBOX | WS_VISIBLE,
        posX, posY, kWinW, kWinH,
        nullptr, nullptr, hInst, nullptr);

    if (!app.hwnd)
        return false;

    SetWindowLongPtrW(app.hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&app));
    SetLayeredWindowAttributes(app.hwnd, 0, 5, LWA_ALPHA);

    if (!InitDx11(app))
    {
        CleanupLoader(app);
        return false;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui_ImplWin32_Init(app.hwnd);
    ImGui_ImplDX11_Init(app.device, app.ctx);

    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;

    static const ImWchar ranges[] = {
        0x0020, 0x00FF,
        0x0400, 0x052F,
        0x2010, 0x205E,
        0x25A0, 0x25FF,
        0,
    };
    io.Fonts->Clear();
    app.fontUi       = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 14.5f, nullptr, ranges);
    app.fontUiBold   = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeuib.ttf", 14.5f, nullptr, ranges);
    app.fontMono     = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\consola.ttf", 12.5f, nullptr, ranges);
    app.fontMonoBold = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\consolab.ttf", 13.0f, nullptr, ranges);
    if (app.fontUi) io.FontDefault = app.fontUi;

    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding   = 0.0f;
    st.FrameRounding    = 0.0f;
    st.WindowBorderSize = 0.0f;
    st.FrameBorderSize  = 1.0f;
    st.WindowPadding    = ImVec2(0, 0);
    st.FramePadding     = ImVec2(8, 5);
    st.Colors[ImGuiCol_WindowBg]         = ImVec4(0.020f, 0.016f, 0.020f, 1.0f);
    st.Colors[ImGuiCol_FrameBg]          = ImVec4(0.055f, 0.039f, 0.047f, 1.0f);
    st.Colors[ImGuiCol_FrameBgHovered]   = ImVec4(0.086f, 0.047f, 0.059f, 1.0f);
    st.Colors[ImGuiCol_FrameBgActive]    = ImVec4(0.110f, 0.050f, 0.065f, 1.0f);
    st.Colors[ImGuiCol_Border]           = ImVec4(0.280f, 0.024f, 0.059f, 1.0f);
    st.Colors[ImGuiCol_Text]             = ImVec4(0.878f, 0.863f, 0.878f, 1.0f);
    st.Colors[ImGuiCol_TextSelectedBg]   = ImVec4(0.910f, 0.078f, 0.157f, 0.45f);

    auto prevTick = std::chrono::steady_clock::now();
    float timeAcc = 0.0f;

    while (app.running)
    {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                app.running = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!app.running) break;

        auto now = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(now - prevTick).count();
        prevTick = now;
        dt = std::clamp(dt, 0.001f, 0.05f);
        timeAcc += dt;

        // Smooth fade-in / fade-out
        float targetAlpha = (app.phase == LoaderApp::Phase::Closing || app.closingCancel) ? 0.0f : 1.0f;
        app.windowAlpha = SmoothExp(app.windowAlpha, targetAlpha, (app.phase == LoaderApp::Phase::Closing) ? 14.0f : 12.0f, dt);
        SetLayeredWindowAttributes(app.hwnd, 0, static_cast<BYTE>(std::clamp(app.windowAlpha * 255.0f, 2.0f, 255.0f)), LWA_ALPHA);

        if (app.closingCancel && app.windowAlpha <= 0.04f)
        {
            app.launchApproved = false;
            break;
        }
        if (app.phase == LoaderApp::Phase::Closing && app.windowAlpha <= 0.04f)
        {
            app.launchApproved = true;
            break;
        }

        // Progress & phase state machine
        if (app.phase == LoaderApp::Phase::Initializing)
        {
            float tgt = app.workerTarget.load();
            float speed = app.workerDone.load() ? 4.2f : 1.35f;
            app.visProgress = std::min(tgt, app.visProgress + dt * speed);
            app.eye.SetProgress(app.visProgress);

            if (app.workerDone.load())
            {
                if (!app.workerOk.load())
                {
                    if (app.workerThread.joinable()) app.workerThread.join();
                    app.phase = LoaderApp::Phase::Error;
                    app.eye.SetLoaderState(oculus::LoaderState::Error);
                }
                else if (app.visProgress >= 0.995f)
                {
                    if (app.workerThread.joinable()) app.workerThread.join();
                    app.eye.SetProgress(1.0f);
                    app.eye.SetLoaderState(oculus::LoaderState::Success);
                    app.phase = LoaderApp::Phase::SuccessHold;
                    app.successTimer = 1.05f;
                }
            }
        }
        else if (app.phase == LoaderApp::Phase::SuccessHold)
        {
            app.successTimer -= dt;
            if (app.successTimer <= 0.0f)
                app.phase = LoaderApp::Phase::Closing;
        }

        // Global mouse tracking relative to eye viewport center
        POINT curPt{};
        GetCursorPos(&curPt);
        POINT eyeCenter{ kBorder + kEyeW / 2, kBorder + kHeaderH + kEyeH / 2 };
        ClientToScreen(app.hwnd, &eyeCenter);
        float dxPx = static_cast<float>(curPt.x - eyeCenter.x);
        float dyPx = static_cast<float>(curPt.y - eyeCenter.y);

        app.eye.Update(dt, dxPx, dyPx, 520.0f);
        UpdateEyeTexture(app, app.eye.RenderPixelsRGBA());

        // Start ImGui frame
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(static_cast<float>(kWinW), static_cast<float>(kWinH)));
        constexpr ImGuiWindowFlags kFlags =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;

        ImGui::Begin("##oculus_loader", nullptr, kFlags);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float W = static_cast<float>(kWinW);
        const float H = static_cast<float>(kWinH);

        // 1. Gothic triple hairline frame
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(5, 4, 5, 255));
        dl->AddRect(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, 255));
        dl->AddRect(ImVec2(1, 1), ImVec2(W - 1, H - 1), IM_COL32(68, 6, 14, 255));
        dl->AddRect(ImVec2(2, 2), ImVec2(W - 2, H - 2), IM_COL32(16, 10, 14, 255));

        // 2. Top Header Bar
        const float hdrY0 = static_cast<float>(kBorder);
        const float hdrY1 = hdrY0 + static_cast<float>(kHeaderH);
        dl->AddRectFilled(ImVec2(kBorder, hdrY0), ImVec2(W - kBorder, hdrY1), IM_COL32(7, 5, 7, 255));
        dl->AddLine(ImVec2(kBorder, hdrY1), ImVec2(W - kBorder, hdrY1), IM_COL32(72, 6, 15, 255));

        // Animated crimson scan pulse along header bottom border
        {
            float pulseX = kBorder + std::fmod(timeAcc * 0.42f, 1.0f) * (W - kBorder * 2.0f);
            float span   = 90.0f;
            dl->AddRectFilledMultiColor(
                ImVec2(std::max<float>(kBorder, pulseX - span), hdrY1 - 1.0f),
                ImVec2(std::min<float>(W - kBorder, pulseX), hdrY1 + 1.0f),
                IM_COL32(72, 6, 15, 0), IM_COL32(255, 28, 50, 230),
                IM_COL32(255, 28, 50, 230), IM_COL32(72, 6, 15, 0));
            dl->AddRectFilledMultiColor(
                ImVec2(std::max<float>(kBorder, pulseX), hdrY1 - 1.0f),
                ImVec2(std::min<float>(W - kBorder, pulseX + span * 0.45f), hdrY1 + 1.0f),
                IM_COL32(255, 28, 50, 230), IM_COL32(72, 6, 15, 0),
                IM_COL32(72, 6, 15, 0), IM_COL32(255, 28, 50, 230));
        }

        // Header emblem + title
        {
            float cx = 18.0f, cy = hdrY0 + kHeaderH * 0.5f;
            dl->AddQuadFilled(
                ImVec2(cx, cy - 5.0f), ImVec2(cx + 5.0f, cy),
                ImVec2(cx, cy + 5.0f), ImVec2(cx - 5.0f, cy),
                IM_COL32(232, 20, 40, 255));

            if (app.fontMonoBold) ImGui::PushFont(app.fontMonoBold);
            dl->AddText(ImVec2(32.0f, hdrY0 + 10.0f), IM_COL32(224, 220, 224, 255), "OCULUS // NEURAL TARGETING LOADER");
            if (app.fontMonoBold) ImGui::PopFont();
        }

        // Minimize & Close buttons
        {
            const float bsz = 22.0f;
            const float by  = hdrY0 + (kHeaderH - bsz) * 0.5f;

            // Minimize
            ImVec2 mp(W - kBorder - bsz * 2.0f - 10.0f, by);
            ImGui::SetCursorScreenPos(mp);
            ImGui::InvisibleButton("##ldr_min", ImVec2(bsz, bsz));
            bool mh = ImGui::IsItemHovered();
            dl->AddText(ImVec2(mp.x + 7.0f, mp.y + 3.0f),
                        mh ? IM_COL32(232, 20, 40, 255) : IM_COL32(130, 124, 130, 255), "-");
            if (ImGui::IsItemClicked())
                ShowWindow(app.hwnd, SW_MINIMIZE);

            // Close
            ImVec2 cp(W - kBorder - bsz - 6.0f, by);
            ImGui::SetCursorScreenPos(cp);
            ImGui::InvisibleButton("##ldr_close", ImVec2(bsz, bsz));
            bool ch = ImGui::IsItemHovered();
            if (ch)
                dl->AddRectFilled(cp, ImVec2(cp.x + bsz, cp.y + bsz), IM_COL32(140, 12, 24, 90));
            dl->AddText(ImVec2(cp.x + 7.0f, cp.y + 3.0f),
                        ch ? IM_COL32(255, 40, 60, 255) : IM_COL32(150, 144, 150, 255), "×");
            if (ImGui::IsItemClicked() && app.phase != LoaderApp::Phase::Initializing)
                app.closingCancel = true;
        }

        // 3. Eye Viewport (exact 1:1 704x456)
        const float eyeX = static_cast<float>(kBorder);
        const float eyeY = hdrY1 + 1.0f;
        ImGui::SetCursorScreenPos(ImVec2(eyeX, eyeY));
        ImGui::Image(reinterpret_cast<ImTextureID>(app.eyeSrv),
                     ImVec2(static_cast<float>(kEyeW), static_cast<float>(kEyeH)));

        if (ImGui::IsItemHovered())
        {
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                app.eye.TriggerThreatSpike(0.58f, 0.82f);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
            {
                app.eye.TriggerThreatSpike(0.95f, 1.0f);
                app.eye.TriggerBlink(false);
            }
        }

        // Corner gothic brackets + subtle telemetry inside Eye Viewport
        {
            const float x0 = eyeX + 8.0f, y0 = eyeY + 8.0f;
            const float x1 = eyeX + kEyeW - 8.0f, y1 = eyeY + kEyeH - 8.0f;
            const float bLen = 12.0f;
            const ImU32 brkCol = IM_COL32(155, 10, 24, 180);
            dl->AddLine(ImVec2(x0, y0), ImVec2(x0 + bLen, y0), brkCol);
            dl->AddLine(ImVec2(x0, y0), ImVec2(x0, y0 + bLen), brkCol);
            dl->AddLine(ImVec2(x1, y0), ImVec2(x1 - bLen, y0), brkCol);
            dl->AddLine(ImVec2(x1, y0), ImVec2(x1, y0 + bLen), brkCol);
            dl->AddLine(ImVec2(x0, y1), ImVec2(x0 + bLen, y1), brkCol);
            dl->AddLine(ImVec2(x0, y1), ImVec2(x0, y1 - bLen), brkCol);
            dl->AddLine(ImVec2(x1, y1), ImVec2(x1 - bLen, y1), brkCol);
            dl->AddLine(ImVec2(x1, y1), ImVec2(x1, y1 - bLen), brkCol);

            const auto& t = app.eye.GetTelemetry();
            if (app.fontMono) ImGui::PushFont(app.fontMono);
            char buf[96];
            std::snprintf(buf, sizeof(buf), "YAW:%+4.0f  PITCH:%+4.0f  |  PUPIL:%4.2fx",
                          t.yawDeg, t.pitchDeg, t.pupilScale);
            dl->AddText(ImVec2(x0 + 6.0f, y0 + 4.0f), IM_COL32(128, 120, 126, 200), buf);

            std::snprintf(buf, sizeof(buf), "%3.0f BPM  |  THREAT:%3.0f%%",
                          t.heartbeatBpm, t.threat * 100.0f);
            ImVec2 rs = ImGui::CalcTextSize(buf);
            dl->AddText(ImVec2(x1 - rs.x - 6.0f, y0 + 4.0f),
                        (t.threat > 0.45f) ? IM_COL32(232, 20, 40, 230) : IM_COL32(128, 120, 126, 200), buf);

            const char* badge = "[CALM]";
            ImU32 badgeCol = IM_COL32(158, 154, 158, 220);
            if (t.loaderState == oculus::LoaderState::Loading)         { badge = "[INITIALIZING]"; badgeCol = IM_COL32(240, 220, 224, 240); }
            else if (t.loaderState == oculus::LoaderState::Success)    { badge = "[ACCESS_OK]";    badgeCol = IM_COL32(255, 255, 255, 255); }
            else if (t.loaderState == oculus::LoaderState::Error)      { badge = "[ERR_FAULT]";    badgeCol = IM_COL32(255, 28, 50, 255); }
            else if (t.loaderState == oculus::LoaderState::PrivacySquint) { badge = "[PRIVACY]";   badgeCol = IM_COL32(190, 145, 154, 220); }
            else if (t.loaderState == oculus::LoaderState::AuthFocus)  { badge = "[READY_LOCK]";   badgeCol = IM_COL32(232, 70, 90, 235); }
            else if (t.threat >= 0.70f || t.glitchIntensity > 0.50f)   { badge = "[OVERDRIVE]";    badgeCol = IM_COL32(255, 28, 50, 255); }

            dl->AddText(ImVec2(x0 + 6.0f, y1 - 16.0f), badgeCol, badge);

            const char* hint = "[SPACE] BLINK  [V] VISOR  [P] CRT  [M] AUTO";
            ImVec2 hs = ImGui::CalcTextSize(hint);
            dl->AddText(ImVec2(x1 - hs.x - 6.0f, y1 - 16.0f), IM_COL32(92, 84, 88, 190), hint);
            if (app.fontMono) ImGui::PopFont();
        }

        // 4. Bottom Control Deck
        const float deckY = eyeY + kEyeH;
        dl->AddRectFilled(ImVec2(kBorder, deckY), ImVec2(W - kBorder, H - kBorder), IM_COL32(8, 6, 8, 255));
        dl->AddLine(ImVec2(kBorder, deckY), ImVec2(W - kBorder, deckY), IM_COL32(72, 6, 15, 255));

        const float padX   = 18.0f;
        const float leftW  = 436.0f;
        const float rightX = padX + leftW + 18.0f;
        const float rightW = W - kBorder - rightX - 16.0f;
        const bool  busy   = (app.phase == LoaderApp::Phase::Initializing ||
                              app.phase == LoaderApp::Phase::SuccessHold ||
                              app.phase == LoaderApp::Phase::Closing);

        // Left column: Model path + Toggles + Status/Progress
        ImGui::SetCursorScreenPos(ImVec2(padX, deckY + 12.0f));
        if (app.fontMono) ImGui::PushFont(app.fontMono);
        ImGui::TextColored(ImVec4(0.62f, 0.60f, 0.62f, 1.0f), "ONNX MODEL");
        if (app.fontMono) ImGui::PopFont();

        // Model existence badge (кэшируем проверку диска: при изменении строки или раз в 500 мс)
        const ULONGLONG nowCheckMs = GetTickCount64();
        if (app.cachedModelQuery != app.onnxBuf || (nowCheckMs - app.lastModelCheckMs) >= 500)
        {
            app.cachedModelQuery = app.onnxBuf;
            app.lastModelCheckMs = nowCheckMs;
            std::wstring curModelW = Utf8ToWide(app.cachedModelQuery);
            app.cachedModelFound = FileExistsW(ResolveOnnxPath(curModelW.empty() ? L"best.onnx" : curModelW));
        }
        bool modelFound = app.cachedModelFound;
        {
            const char* stLbl = modelFound ? "[FOUND]" : "[MISSING]";
            ImU32 stCol = modelFound ? IM_COL32(210, 206, 210, 220) : IM_COL32(255, 28, 50, 255);
            if (app.fontMono) ImGui::PushFont(app.fontMono);
            ImVec2 ss = ImGui::CalcTextSize(stLbl);
            dl->AddText(ImVec2(padX + leftW - ss.x, deckY + 12.0f), stCol, stLbl);
            if (app.fontMono) ImGui::PopFont();
        }

        ImGui::SetCursorScreenPos(ImVec2(padX, deckY + 28.0f));
        ImGui::PushItemWidth(leftW);
        if (busy) ImGui::BeginDisabled();
        ImGui::InputText("##onnx_path", app.onnxBuf, sizeof(app.onnxBuf));
        app.inputActive = ImGui::IsItemActive();
        if (busy) ImGui::EndDisabled();
        ImGui::PopItemWidth();

        // Checkboxes row
        ImGui::SetCursorScreenPos(ImVec2(padX, deckY + 61.0f));
        OculusCheck("##use_gpu", "DirectML (GPU)", &app.useGpu, app.gpuCheckAnim, busy);
        ImGui::SetCursorScreenPos(ImVec2(padX + 160.0f, deckY + 61.0f));
        OculusCheck("##open_menu", "Открыть меню при запуске", &app.openMenu, app.menuCheckAnim, busy);

        // Progress bar + status text
        {
            const float barY = deckY + 90.0f;
            const float barH = 6.0f;
            dl->AddRectFilled(ImVec2(padX, barY), ImVec2(padX + leftW, barY + barH), IM_COL32(18, 13, 16, 255));
            dl->AddRect(ImVec2(padX, barY), ImVec2(padX + leftW, barY + barH), IM_COL32(58, 8, 16, 255));

            float frac = (app.phase == LoaderApp::Phase::SuccessHold || app.phase == LoaderApp::Phase::Closing)
                             ? 1.0f
                             : (app.phase == LoaderApp::Phase::Initializing ? app.visProgress : 0.0f);
            if (frac > 0.005f)
            {
                float fx = padX + frac * leftW;
                dl->AddRectFilledMultiColor(
                    ImVec2(padX + 1.0f, barY + 1.0f), ImVec2(fx, barY + barH - 1.0f),
                    IM_COL32(130, 8, 22, 255), IM_COL32(245, 22, 42, 255),
                    IM_COL32(245, 22, 42, 255), IM_COL32(130, 8, 22, 255));
                dl->AddRectFilled(
                    ImVec2(std::max(padX + 1.0f, fx - 4.0f), barY + 1.0f),
                    ImVec2(fx, barY + barH - 1.0f),
                    IM_COL32(255, 245, 250, 255));
            }

            std::string statusLine;
            ImU32 statusCol = IM_COL32(142, 136, 142, 255);
            {
                std::lock_guard<std::mutex> lk(app.msgMtx);
                if (app.phase == LoaderApp::Phase::Error)
                {
                    statusLine = app.errorText.empty() ? app.workerStage : app.errorText;
                    statusCol  = IM_COL32(255, 38, 60, 255);
                }
                else if (app.phase == LoaderApp::Phase::Initializing)
                {
                    char pbuf[128];
                    std::snprintf(pbuf, sizeof(pbuf), "%d%% // %s",
                                  static_cast<int>(frac * 100.0f + 0.5f), app.workerStage.c_str());
                    statusLine = pbuf;
                    statusCol  = IM_COL32(236, 224, 226, 255);
                }
                else if (app.phase == LoaderApp::Phase::SuccessHold || app.phase == LoaderApp::Phase::Closing)
                {
                    statusLine = "ACCESS GRANTED // ЗАПУСК ОСНОВНОГО МОДУЛЯ...";
                    statusCol  = IM_COL32(255, 255, 255, 255);
                }
                else
                {
                    statusLine = "После запуска: [N / INSERT] — меню, [F8] — выгрузить";
                }
            }
            if (app.fontMono) ImGui::PushFont(app.fontMono);
            dl->AddText(ImVec2(padX, barY + 12.0f), statusCol, statusLine.c_str());
            if (app.fontMono) ImGui::PopFont();
        }

        // Right column: Gothic Crimson LAUNCH Button
        bool launchHovered = false;
        bool triggerLaunch = false;
        {
            const float btnX = rightX;
            const float btnY = deckY + 26.0f;
            const float btnH = 56.0f;
            ImGui::SetCursorScreenPos(ImVec2(btnX, btnY));
            if (busy) ImGui::BeginDisabled();
            if (ImGui::InvisibleButton("##launch_btn", ImVec2(rightW, btnH)))
                triggerLaunch = true;
            launchHovered = !busy && ImGui::IsItemHovered();
            bool active   = !busy && ImGui::IsItemActive();
            if (busy) ImGui::EndDisabled();

            app.btnHoverAnim = SmoothExp(app.btnHoverAnim,
                                         busy ? 0.65f : (active ? 0.25f : (launchHovered ? 1.0f : 0.0f)),
                                         16.0f, dt);

            ImU32 topC = LerpCol(IM_COL32(26, 7, 11, 255), IM_COL32(155, 10, 24, 255), app.btnHoverAnim);
            ImU32 botC = LerpCol(IM_COL32(14, 5, 7, 255),  IM_COL32(78, 4, 14, 255),  app.btnHoverAnim);
            dl->AddRectFilledMultiColor(ImVec2(btnX, btnY), ImVec2(btnX + rightW, btnY + btnH),
                                        topC, topC, botC, botC);

            ImU32 brdC = LerpCol(IM_COL32(95, 12, 22, 255), IM_COL32(255, 28, 50, 255), app.btnHoverAnim);
            dl->AddRect(ImVec2(btnX, btnY), ImVec2(btnX + rightW, btnY + btnH), brdC);
            dl->AddRect(ImVec2(btnX - 1.0f, btnY - 1.0f), ImVec2(btnX + rightW + 1.0f, btnY + btnH + 1.0f),
                        IM_COL32(0, 0, 0, 255));

            // Corner ticks
            const float tk = 7.0f;
            const ImU32 tkCol = IM_COL32(236, 224, 226, static_cast<int>(110 + 145 * app.btnHoverAnim));
            dl->AddLine(ImVec2(btnX, btnY), ImVec2(btnX + tk, btnY), tkCol);
            dl->AddLine(ImVec2(btnX, btnY), ImVec2(btnX, btnY + tk), tkCol);
            dl->AddLine(ImVec2(btnX + rightW, btnY + btnH), ImVec2(btnX + rightW - tk, btnY + btnH), tkCol);
            dl->AddLine(ImVec2(btnX + rightW, btnY + btnH), ImVec2(btnX + rightW, btnY + btnH - tk), tkCol);

            const char* bTxt = busy ? "INITIALIZING..."
                                    : (app.phase == LoaderApp::Phase::Error ? "ПОВТОРИТЬ" : "ЗАПУСТИТЬ");
            if (app.fontUiBold) ImGui::PushFont(app.fontUiBold);
            ImVec2 ts = ImGui::CalcTextSize(bTxt);
            float tx = btnX + (rightW - ts.x) * 0.5f;
            float ty = btnY + (btnH - ts.y) * 0.5f;
            dl->AddText(ImVec2(tx + 1.0f, ty + 1.0f), IM_COL32(0, 0, 0, 220), bTxt);
            dl->AddText(ImVec2(tx, ty), IM_COL32(242, 236, 240, 255), bTxt);
            if (app.fontUiBold) ImGui::PopFont();

            if (app.fontMono) ImGui::PushFont(app.fontMono);
            const char* sub = "[ENTER] LAUNCH   [ESC] EXIT";
            ImVec2 ss = ImGui::CalcTextSize(sub);
            dl->AddText(ImVec2(btnX + (rightW - ss.x) * 0.5f, btnY + btnH + 10.0f),
                        IM_COL32(96, 90, 94, 220), sub);
            if (app.fontMono) ImGui::PopFont();
        }

        // Bind eye interactive states when idle/error
        if (app.phase == LoaderApp::Phase::Idle || app.phase == LoaderApp::Phase::Error)
        {
            if (app.inputActive)
                app.eye.SetLoaderState(oculus::LoaderState::PrivacySquint);
            else if (launchHovered)
                app.eye.SetLoaderState(oculus::LoaderState::AuthFocus);
            else if (app.phase == LoaderApp::Phase::Idle)
                app.eye.SetLoaderState(oculus::LoaderState::Idle);
        }

        if (!busy && !app.inputActive &&
            (app.enterPressed || (GetForegroundWindow() == app.hwnd && ImGui::IsKeyPressed(ImGuiKey_Enter, false))))
        {
            triggerLaunch = true;
        }
        app.enterPressed = false;

        if (triggerLaunch && !busy)
            StartInitWorker(app, det, cap);

        ImGui::End();
        ImGui::Render();

        D3D11_VIEWPORT vp{};
        vp.Width    = static_cast<float>(kWinW);
        vp.Height   = static_cast<float>(kWinH);
        vp.MaxDepth = 1.0f;
        app.ctx->RSSetViewports(1, &vp);
        app.ctx->OMSetRenderTargets(1, &app.rtv, nullptr);
        const float clr[4] = { 0.02f, 0.016f, 0.02f, 1.0f };
        app.ctx->ClearRenderTargetView(app.rtv, clr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        app.swap->Present(1, 0); // VSync 60 Hz pacing
    }

    outOpts.useGpu           = app.useGpu;
    outOpts.openMenuOnLaunch = app.openMenu;
    outOpts.onnxPath         = ResolveOnnxPath(Utf8ToWide(app.onnxBuf));

    const bool ok = app.launchApproved;
    CleanupLoader(app);
    return ok;
}
