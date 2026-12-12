#pragma once
#include <Windows.h>
#include <atomic>
#include <memory>
#include "Settings.h"

struct ID3D11Device;
struct ID3D11DeviceContext;
struct IDXGISwapChain;
struct ID3D11RenderTargetView;
struct ID3D11Texture2D;
struct ID3D11ShaderResourceView;

namespace oculus { class Engine; }

// ============================================================================
//  Menu — OCULUS Gothic Crimson-Monochrome меню на DX11 + ImGui + live ASCII Eye.
//  По умолчанию использует WS_EX_NOACTIVATE + MA_NOACTIVATE: открывается поверх
//  игры (в режиме без рамок / окне), не перехватывая фокус и не сворачивая её.
// ============================================================================
class Menu
{
public:
    enum class Action { None, Save, Load, Unload };

    Menu();
    ~Menu();

    bool Create(HINSTANCE hInst, const RECT& screenRect);

    void Destroy();
    void Toggle(bool grabFocus = false) { SetVisible(!IsVisible(), grabFocus); }
    void SetVisible(bool v, bool grabFocus = false);

    // Во время анимации закрытия IsVisible() уже false (чтобы не блокировать аим),
    // но окно доигрывает короткий fade-out до конца.
    bool IsVisible()         const noexcept { return m_visible && !m_closing; }
    bool IsOpenOrAnimating() const noexcept { return m_visible; }
    bool IsListening()       const noexcept { return m_listening; }
    HWND Handle()            const noexcept { return m_hwnd; }

    Action Render(AimSettings& s,
                  std::atomic<float>& conf,
                  std::atomic<float>& iou,
                  const RuntimeInfo& info);

private:
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    bool CreateDeviceAndSwapChain();
    bool CreateEyeResources();
    void ReleaseDeviceResources();
    bool RecreateDevice();
    void UpdateEye(float dt, const RuntimeInfo& info);
    void SetStyle();
    void KeyBindTag(const char* id, int* key, bool allowClear, AimSettings& s);

    HINSTANCE m_hInst     = nullptr;
    HWND      m_hwnd      = nullptr;
    bool      m_visible   = false;
    bool      m_closing   = false;
    bool      m_grabFocus = false;
    float     m_openAnim  = 0.0f;

    ID3D11Device*             m_device = nullptr;
    ID3D11DeviceContext*      m_ctx    = nullptr;
    IDXGISwapChain*           m_swap   = nullptr;
    ID3D11RenderTargetView*   m_rtv    = nullptr;
    ID3D11Texture2D*          m_eyeTex = nullptr;
    ID3D11ShaderResourceView* m_eyeSrv = nullptr;

    std::unique_ptr<oculus::Engine> m_eye;

    int m_w = 720, m_h = 584;

    ULONGLONG m_lastRetryMs      = 0;
    bool  m_listening        = false;
    int*  m_listenTarget     = nullptr;
    bool  m_listenActive     = false;
    bool  m_waitLmbRelease   = false;
    RECT  m_listenTagRect    = { 0, 0, 0, 0 };
    int   m_snapshot[256]    = { 0 };
};
