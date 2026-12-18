#include "ApplicationGUI.h"

#include "Walnut/UI/UI.h"
#include "Walnut/Core/Log.h"

//
// Adapted from Dear ImGui Vulkan example
//

#include "imgui_internal.h"

#include "backends/imgui_impl_glfw.h"
#include "backends/imgui_impl_vulkan.h"

// imgui_impl_vulkan.cpp 里有两个未导出的设备对象重建函数（无 extern "C"），
// 换字体时必须成对调用：销毁旧字体图集 + 管线，再重建。
bool ImGui_ImplVulkan_CreateDeviceObjects();
void ImGui_ImplVulkan_DestroyDeviceObjects();

#include <stdio.h>          // printf, fprintf
#include <stdlib.h>         // abort
#define GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <vulkan/vulkan.h>
#include <glm/glm.hpp>

#include "ImGui/ImGuiTheme.h"

#include "stb_image.h"

#include <iostream>
#include <cstring>

// ====== 内联 Win32 启动画面（无需额外文件） ======
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "msimg32.lib")

namespace {

constexpr COLORREF kBg      = RGB(20, 21, 26);
constexpr COLORREF kText    = RGB(245, 247, 250);
constexpr COLORREF kTextDim = RGB(138, 145, 158);
constexpr int kWinW = 560, kWinH = 250, kIconSz = 80;
std::wstring g_SplashStatus = L"正在启动…";

struct PrimaryMonInfo
{
    RECT rect{};
    bool found = false;
};

BOOL CALLBACK EnumPrimaryMonitor(HMONITOR mon, HDC, LPRECT, LPARAM lp)
{
    auto* out = (PrimaryMonInfo*)lp;
    MONITORINFO mi = { sizeof(MONITORINFO) };
    if (GetMonitorInfoW(mon, &mi) && (mi.dwFlags & MONITORINFOF_PRIMARY))
    {
        out->rect = mi.rcMonitor;   // 用整块屏幕，不用工作区，避免任务栏把中心推偏
        out->found = true;
        return FALSE;
    }
    return TRUE;
}

RECT PrimaryMonitorRect()
{
    PrimaryMonInfo info;
    EnumDisplayMonitors(NULL, NULL, EnumPrimaryMonitor, (LPARAM)&info);
    if (info.found)
        return info.rect;

    // 兜底：点落在虚拟桌面外，MONITOR_DEFAULTTOPRIMARY 才会稳定返回主屏
    HMONITOR mon = MonitorFromPoint(POINT{ -100000, -100000 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = { sizeof(MONITORINFO) };
    if (mon && GetMonitorInfoW(mon, &mi))
        return mi.rcMonitor;

    return RECT{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
}

RECT SplashMonitorRect()
{
    // 拔插扩展屏后 Windows 的“主屏”标记可能短暂不对；优先跟随鼠标所在屏。
    POINT cursor{};
    if (GetCursorPos(&cursor))
    {
        HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = { sizeof(MONITORINFO) };
        if (mon && GetMonitorInfoW(mon, &mi))
            return mi.rcMonitor;
    }
    return PrimaryMonitorRect();
}

class SplashWindow {
public:
    SplashWindow(const char* iconPath, const wchar_t* title, const wchar_t* version);
    ~SplashWindow();
    void Show();
    void Update();
    void SetStatus(const std::wstring& s) { m_Status = s; if (m_Hwnd) InvalidateRect(m_Hwnd, NULL, FALSE); }
    void SetProgress(float p) { m_TargetProgress = p < 0.0f ? 0.0f : (p > 1.0f ? 1.0f : p); if (m_Hwnd) InvalidateRect(m_Hwnd, NULL, FALSE); }
    void SetTheme(COLORREF top, COLORREF bottom, COLORREF accent, COLORREF text, COLORREF muted)
    {
        m_BgTop = top; m_BgBottom = bottom; m_Accent = accent; m_Text = text; m_Muted = muted;
        BuildGlow();
        if (m_Hwnd) InvalidateRect(m_Hwnd, NULL, FALSE);
    }
private:
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    void OnPaint(), OnTimer();
    void BuildGlow();

    HWND  m_Hwnd = NULL;
    HFONT m_TitleFont = NULL, m_TextFont = NULL;
    HBITMAP m_Icon = NULL;
    HBITMAP m_Glow = NULL;
    int  m_IconW = 0, m_IconH = 0, m_DotCount = 0;
    float m_Shimmer = 0.0f;
    std::wstring m_Title;
    std::wstring m_Version;
    std::wstring m_Status = L"正在启动…";
    float m_Progress = 0.0f;
    float m_TargetProgress = 0.0f;
    COLORREF m_BgTop = RGB(25, 26, 32);
    COLORREF m_BgBottom = RGB(11, 12, 16);
    COLORREF m_Accent = RGB(64, 126, 255);
    COLORREF m_Text = RGB(245, 247, 250);
    COLORREF m_Muted = RGB(138, 145, 158);
};

SplashWindow::SplashWindow(const char* iconPath, const wchar_t* title, const wchar_t* version)
    : m_Title(title), m_Version(version ? version : L"") {
    int ch;
    auto* px = stbi_load(iconPath, &m_IconW, &m_IconH, &ch, 4);
    if (px) {
        // 32bpp BI_RGB，BGRA + 预乘 alpha，AlphaBlend 才能真正透明
        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = m_IconW;
        bmi.bmiHeader.biHeight = -m_IconH;  // 自上而下
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* pBits = nullptr;
        HDC dc = GetDC(NULL);
        m_Icon = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &pBits, NULL, 0);
        if (m_Icon && pBits)
        {
            auto* dst = (unsigned char*)pBits;
            for (int i = 0; i < m_IconW * m_IconH; ++i)
            {
                const unsigned a = px[i * 4 + 3];
                dst[i * 4 + 0] = (unsigned char)(px[i * 4 + 2] * a / 255); // B
                dst[i * 4 + 1] = (unsigned char)(px[i * 4 + 1] * a / 255); // G
                dst[i * 4 + 2] = (unsigned char)(px[i * 4 + 0] * a / 255); // R
                dst[i * 4 + 3] = (unsigned char)a;
            }
        }
        ReleaseDC(NULL, dc);
        stbi_image_free(px);
    }
    HDC dc = GetDC(NULL);
    int dpiY = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(NULL, dc);
    m_TitleFont = CreateFontW(-MulDiv(26, dpiY, 72), 0, 0, 0, FW_SEMIBOLD,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    m_TextFont  = CreateFontW(-MulDiv(12, dpiY, 72), 0, 0, 0, FW_NORMAL,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

    WNDCLASSEXW wc = { sizeof(WNDCLASSEXW), CS_HREDRAW | CS_VREDRAW, WndProc, 0, 0,
        GetModuleHandle(NULL), NULL, NULL, CreateSolidBrush(kBg), NULL,
        L"RobotUISplashClass", NULL };
    RegisterClassExW(&wc);

    m_Hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        L"RobotUISplashClass", L"", WS_POPUP,
        0, 0, kWinW, kWinH, NULL, NULL, GetModuleHandle(NULL), this);
    // 以主显示器工作区居中，而不是用 (0,0) + 主屏宽高：
    // 多屏/拔掉扩展屏后主屏原点不一定是 0,0，否则会偏左上。
    if (m_Hwnd)
    {
        const RECT area = SplashMonitorRect();
        const int x = area.left + ((area.right - area.left) - kWinW) / 2;
        const int y = area.top + ((area.bottom - area.top) - kWinH) / 2;
        SetWindowPos(m_Hwnd, HWND_TOPMOST, x, y, kWinW, kWinH, SWP_NOACTIVATE);
        SetWindowRgn(m_Hwnd, CreateRoundRectRgn(0, 0, kWinW + 1, kWinH + 1, 10, 10), TRUE);
        RECT wr{};
        GetWindowRect(m_Hwnd, &wr);
        WL_INFO_TAG("SPLASH", "monitor=({}, {})-({}, {}) pos=({}, {}) window=({}, {})-({}, {})",
            (long)area.left, (long)area.top, (long)area.right, (long)area.bottom,
            x, y, (long)wr.left, (long)wr.top, (long)wr.right, (long)wr.bottom);
    }
    BuildGlow();
}

void SplashWindow::BuildGlow()
{
    if (m_Glow) { DeleteObject(m_Glow); m_Glow = NULL; }
    const int S = 200;
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = S;
    bmi.bmiHeader.biHeight = -S;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC dc = GetDC(NULL);
    m_Glow = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, dc);
    if (!m_Glow || !bits)
        return;
    auto* p = (unsigned char*)bits;
    const int ar = GetRValue(m_Accent), ag = GetGValue(m_Accent), ab = GetBValue(m_Accent);
    for (int y = 0; y < S; ++y)
    {
        for (int x = 0; x < S; ++x)
        {
            const float dx = (x - S * 0.5f) / (S * 0.5f);
            const float dy = (y - S * 0.5f) / (S * 0.5f);
            float d = dx * dx + dy * dy;
            float a = d >= 1.0f ? 0.0f : (1.0f - d);
            a = a * a * 0.42f;
            const int A = (int)(a * 255.0f);
            const int i = (y * S + x) * 4;
            p[i + 0] = (unsigned char)(ab * A / 255);
            p[i + 1] = (unsigned char)(ag * A / 255);
            p[i + 2] = (unsigned char)(ar * A / 255);
            p[i + 3] = (unsigned char)A;
        }
    }
}

SplashWindow::~SplashWindow() {
    if (m_Hwnd) { KillTimer(m_Hwnd, 1); DestroyWindow(m_Hwnd); }
    if (m_Icon)      DeleteObject(m_Icon);
    if (m_Glow)      DeleteObject(m_Glow);
    if (m_TitleFont) DeleteObject(m_TitleFont);
    if (m_TextFont)  DeleteObject(m_TextFont);
    UnregisterClassW(L"RobotUISplashClass", GetModuleHandle(NULL));
}

void SplashWindow::Show() {
    if (m_Hwnd) { ShowWindow(m_Hwnd, SW_SHOW); UpdateWindow(m_Hwnd); SetTimer(m_Hwnd, 1, 16, NULL); }
}

void SplashWindow::Update() {
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        TranslateMessage(&msg), DispatchMessageW(&msg);
}

LRESULT CALLBACK SplashWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = (SplashWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
            (LONG_PTR)((CREATESTRUCT*)lp)->lpCreateParams); return 0;
    case WM_PAINT: if (self) self->OnPaint(); return 0;
    case WM_TIMER: if (self) self->OnTimer(); return 0;
    case WM_ERASEBKGND: return 1;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void SplashWindow::OnTimer() {
    const float diff = m_TargetProgress - m_Progress;
    bool redraw = false;
    if (diff > 0.001f || diff < -0.001f)
    {
        m_Progress += diff * 0.18f;
        redraw = true;
    }
    else
        m_Progress = m_TargetProgress;
    m_Shimmer += 0.012f;
    if (m_Shimmer > 1.0f) m_Shimmer = 0.0f;
    if (m_Progress > 0.0f && m_Progress < 0.999f)
        redraw = true;
    if (redraw) InvalidateRect(m_Hwnd, NULL, FALSE);
    m_DotCount = (m_DotCount + 1) % 4;
}

void SplashWindow::OnPaint() {
    PAINTSTRUCT ps; HDC hdc = BeginPaint(m_Hwnd, &ps);
    RECT rc; GetClientRect(m_Hwnd, &rc); int w = rc.right, h = rc.bottom;

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HBITMAP oldBmp = (HBITMAP)SelectObject(mem, bmp);

    // 跟随宿主主题的渐变底
    TRIVERTEX v[2] = {
        { 0, 0, (COLOR16)(GetRValue(m_BgTop) << 8), (COLOR16)(GetGValue(m_BgTop) << 8), (COLOR16)(GetBValue(m_BgTop) << 8), 0x0000 },
        { w, h, (COLOR16)(GetRValue(m_BgBottom) << 8), (COLOR16)(GetGValue(m_BgBottom) << 8), (COLOR16)(GetBValue(m_BgBottom) << 8), 0x0000 }
    };
    GRADIENT_RECT gr = { 0, 1 };
    GradientFill(mem, v, 2, &gr, 1, GRADIENT_FILL_RECT_V);

    // 细边框
    {
        HBRUSH border = CreateSolidBrush(RGB(
            (GetRValue(m_BgTop) + 255 * 0.10 > 255 ? 255 : (int)(GetRValue(m_BgTop) + 25)),
            (GetGValue(m_BgTop) + 255 * 0.10 > 255 ? 255 : (int)(GetGValue(m_BgTop) + 25)),
            (GetBValue(m_BgTop) + 255 * 0.10 > 255 ? 255 : (int)(GetBValue(m_BgTop) + 28))));
        FrameRect(mem, &rc, border);
        DeleteObject(border);
    }

    if (m_Icon) {
        const int ix = 44, iy = 62;
        if (m_Glow)
        {
            HDC gc = CreateCompatibleDC(mem);
            HBITMAP oldG = (HBITMAP)SelectObject(gc, m_Glow);
            BLENDFUNCTION gb{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
            AlphaBlend(mem, ix - 60, iy - 60, 200, 200, gc, 0, 0, 200, 200, gb);
            SelectObject(gc, oldG); DeleteDC(gc);
        }
        HDC ic = CreateCompatibleDC(mem);
        HBITMAP oldIc = (HBITMAP)SelectObject(ic, m_Icon);
        BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        AlphaBlend(mem, ix, iy, kIconSz, kIconSz, ic, 0, 0, m_IconW, m_IconH, bf);
        SelectObject(ic, oldIc); DeleteDC(ic);
    }

    SetBkMode(mem, TRANSPARENT);
    HFONT oldFont = (HFONT)SelectObject(mem, m_TitleFont);
    SetTextColor(mem, m_Text);
    TextOutW(mem, 148, 70, m_Title.c_str(), (int)m_Title.size());
    SelectObject(mem, oldFont);

    SelectObject(mem, m_TextFont); SetTextColor(mem, m_Muted);
    const wchar_t* subtitle = L"ROBOT CONTROL STUDIO";
    const int oldExtra = SetTextCharacterExtra(mem, 2);
    TextOutW(mem, 148, 118, subtitle, (int)wcslen(subtitle));
    SetTextCharacterExtra(mem, oldExtra);

    if (!m_Version.empty())
    {
        SIZE vs{};
        GetTextExtentPoint32W(mem, m_Version.c_str(), (int)m_Version.size(), &vs);
        TextOutW(mem, w - 44 - vs.cx, 46, m_Version.c_str(), (int)m_Version.size());
    }

    // 底部状态 + 细进度线
    const std::wstring status = m_Status.empty() ? L"正在启动…" : m_Status;
    {
        HBRUSH dot = CreateSolidBrush(m_Accent);
        HBRUSH old = (HBRUSH)SelectObject(mem, dot);
        Ellipse(mem, 44, h - 45, 50, h - 39);
        SelectObject(mem, old);
        DeleteObject(dot);
    }
    TextOutW(mem, 58, h - 48, status.c_str(), (int)status.size());
    {
        wchar_t pct[16];
        swprintf_s(pct, L"%d%%", (int)(m_Progress * 100.0f));
        SIZE ps{};
        GetTextExtentPoint32W(mem, pct, (int)wcslen(pct), &ps);
        SetTextColor(mem, m_Muted);
        TextOutW(mem, w - 44 - ps.cx, h - 48, pct, (int)wcslen(pct));
    }

    const int barX = 44, barW = w - 88, barY = h - 18, barH = 3;
    HBRUSH track = CreateSolidBrush(RGB(
        (GetRValue(m_BgTop) * 3 + GetRValue(m_BgBottom)) / 4,
        (GetGValue(m_BgTop) * 3 + GetGValue(m_BgBottom)) / 4,
        (GetBValue(m_BgTop) * 3 + GetBValue(m_BgBottom)) / 4));
    RECT tr{ barX, barY, barX + barW, barY + barH };
    FillRect(mem, &tr, track);
    DeleteObject(track);
    const int fill = (int)(barW * m_Progress);
    if (fill > 0)
    {
        HBRUSH fg = CreateSolidBrush(m_Accent);
        RECT fr{ barX, barY, barX + fill, barY + barH };
        FillRect(mem, &fr, fg);
        DeleteObject(fg);

        if (fill > 8 && m_Progress < 0.999f)
        {
            const int band = 72;
            const int sx = barX - band + (int)((barW + band) * m_Shimmer);
            const int sr = (GetRValue(m_Accent) + 255) / 2;
            const int sg = (GetGValue(m_Accent) + 255) / 2;
            const int sb = (GetBValue(m_Accent) + 255) / 2;
            HBRUSH sh = CreateSolidBrush(RGB(sr, sg, sb));
            const int saved = SaveDC(mem);
            IntersectClipRect(mem, barX, barY, barX + fill, barY + barH);
            RECT srf{ sx, barY, sx + band, barY + barH };
            FillRect(mem, &srf, sh);
            RestoreDC(mem, saved);
            DeleteObject(sh);
        }
    }

    SelectObject(mem, oldFont);
    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp); DeleteObject(bmp); DeleteDC(mem);
    EndPaint(m_Hwnd, &ps);
}

static SplashWindow* g_Splash = nullptr;

void Splash_Destroy() { delete g_Splash; g_Splash = nullptr; }

void Splash_Create(const char* iconPath, const char* title, const char* version) {
    Splash_Destroy();
    int len = MultiByteToWideChar(CP_UTF8, 0, title, -1, NULL, 0);
    std::wstring wtitle(len - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, title, -1, &wtitle[0], len);
    int vlen = version ? MultiByteToWideChar(CP_UTF8, 0, version, -1, NULL, 0) : 0;
    std::wstring wver;
    if (vlen > 1)
    {
        wver.resize(vlen - 1);
        MultiByteToWideChar(CP_UTF8, 0, version, -1, &wver[0], vlen);
    }
    g_Splash = new SplashWindow(iconPath, wtitle.c_str(), wver.c_str());
    g_SplashStatus = L"正在启动…";
    g_Splash->SetStatus(g_SplashStatus);
    g_Splash->SetProgress(0.0f);
    g_Splash->Show();
}

void Splash_Update() { if (g_Splash) g_Splash->Update(); }

void Splash_SetStatus(const char* utf8) {
    if (!utf8) return;
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    if (len <= 1) return;
    std::wstring w(len - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, &w[0], len);
    g_SplashStatus = std::move(w);
    if (g_Splash) g_Splash->SetStatus(g_SplashStatus);
}

void Splash_SetProgress(float progress, const char* status) {
    if (status) Splash_SetStatus(status);
    if (g_Splash) g_Splash->SetProgress(progress);
}

void Splash_SetTheme(unsigned top, unsigned bottom, unsigned accent, unsigned text, unsigned muted) {
    if (!g_Splash) return;
    g_Splash->SetTheme(
        RGB((top >> 16) & 0xFF, (top >> 8) & 0xFF, top & 0xFF),
        RGB((bottom >> 16) & 0xFF, (bottom >> 8) & 0xFF, bottom & 0xFF),
        RGB((accent >> 16) & 0xFF, (accent >> 8) & 0xFF, accent & 0xFF),
        RGB((text >> 16) & 0xFF, (text >> 8) & 0xFF, text & 0xFF),
        RGB((muted >> 16) & 0xFF, (muted >> 8) & 0xFF, muted & 0xFF));
}

} // anonymous namespace

// ================================================================

// Emedded font
#include "ImGui/Roboto-Regular.embed"
#include "ImGui/Roboto-Bold.embed"
#include "ImGui/Roboto-Italic.embed"

extern bool g_ApplicationRunning;

// [Win32] Our example includes a copy of glfw3.lib pre-compiled with VS2010 to maximize ease of testing and compatibility with old VS compilers.
// To link with VS2010-era libraries, VS2015+ requires linking with legacy_stdio_definitions.lib, which we do using this pragma.
// Your own project should not be affected, as you are likely to link with a newer binary of GLFW that is adequate for your version of Visual Studio.
#if defined(_MSC_VER) && (_MSC_VER >= 1900) && !defined(IMGUI_DISABLE_WIN32_FUNCTIONS)
#pragma comment(lib, "legacy_stdio_definitions")
#endif

//#define IMGUI_UNLIMITED_FRAME_RATE
#ifdef _DEBUG
#define IMGUI_VULKAN_DEBUG_REPORT
#endif

static VkAllocationCallbacks* g_Allocator = NULL;
static VkInstance               g_Instance = VK_NULL_HANDLE;
static VkPhysicalDevice         g_PhysicalDevice = VK_NULL_HANDLE;
static VkDevice                 g_Device = VK_NULL_HANDLE;
static uint32_t                 g_QueueFamily = (uint32_t)-1;
static VkQueue                  g_Queue = VK_NULL_HANDLE;
static VkDebugReportCallbackEXT g_DebugReport = VK_NULL_HANDLE;
static VkPipelineCache          g_PipelineCache = VK_NULL_HANDLE;
static VkDescriptorPool         g_DescriptorPool = VK_NULL_HANDLE;

static ImGui_ImplVulkanH_Window g_MainWindowData;
static int                      g_MinImageCount = 2;
static bool                     g_SwapChainRebuild = false;

// Per-frame-in-flight
static std::vector<std::vector<VkCommandBuffer>> s_AllocatedCommandBuffers;
static std::vector<std::vector<std::function<void()>>> s_ResourceFreeQueue;

static VkCommandBuffer s_ActiveCommandBuffer = nullptr;

// Unlike g_MainWindowData.FrameIndex, this is not the the swapchain image index
// and is always guaranteed to increase (eg. 0, 1, 2, 0, 1, 2)
static uint32_t s_CurrentFrameIndex = 0;

static std::unordered_map<std::string, ImFont*> s_Fonts;

static Walnut::Application* s_Instance = nullptr;

// ---- 字体图集重载（插件换字体用） ----
static bool        s_FontReloadPending = false;
static std::string s_PendingFontPath;
static float       s_PendingFontSize = 0.0f;

// 启动时的默认字体规格（用于换回系统默认）
static const void* s_DefaultFontData = nullptr;
static size_t      s_DefaultFontSize = 0;
static std::string s_DefaultCjkPath;
static float       s_DefaultCjkSize = 18.0f;

void check_vk_result(VkResult err)
{
	if (err == 0)
		return;
	fprintf(stderr, "[vulkan] Error: VkResult = %d\n", err);
	if (err < 0)
		abort();
}

#ifdef IMGUI_VULKAN_DEBUG_REPORT
static VKAPI_ATTR VkBool32 VKAPI_CALL debug_report(VkDebugReportFlagsEXT flags, VkDebugReportObjectTypeEXT objectType, uint64_t object, size_t location, int32_t messageCode, const char* pLayerPrefix, const char* pMessage, void* pUserData)
{
	(void)flags; (void)object; (void)location; (void)messageCode; (void)pUserData; (void)pLayerPrefix; // Unused arguments
//	fprintf(stderr, "[vulkan] Debug report from ObjectType: %i\nMessage: %s\n\n", objectType, pMessage);
	return VK_FALSE;
}
#endif // IMGUI_VULKAN_DEBUG_REPORT

static int VulkanDevicePriority(VkPhysicalDevice device)
{
	VkPhysicalDeviceProperties properties{};
	vkGetPhysicalDeviceProperties(device, &properties);
	switch (properties.deviceType)
	{
	case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return 4;
	case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 3;
	case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return 2;
	case VK_PHYSICAL_DEVICE_TYPE_OTHER:          return 1;
	default:                                     return 0;
	}
}

static bool VulkanDeviceHasExtension(VkPhysicalDevice device, const char* wanted)
{
	uint32_t count = 0;
	if (vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr) != VK_SUCCESS ||
		count == 0)
		return false;
	std::vector<VkExtensionProperties> extensions(count);
	vkEnumerateDeviceExtensionProperties(device, nullptr, &count, extensions.data());
	for (const VkExtensionProperties& extension : extensions)
		if (std::strcmp(extension.extensionName, wanted) == 0)
			return true;
	return false;
}

static bool VulkanDeviceSupportsPresent(VkPhysicalDevice device, VkSurfaceKHR surface,
	uint32_t& outQueueFamily)
{
	uint32_t count = 0;
	vkGetPhysicalDeviceQueueFamilyProperties(device, &count, nullptr);
	if (count == 0)
		return false;
	std::vector<VkQueueFamilyProperties> queues(count);
	vkGetPhysicalDeviceQueueFamilyProperties(device, &count, queues.data());
	for (uint32_t i = 0; i < count; ++i)
	{
		if ((queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0)
			continue;
		VkBool32 present = VK_FALSE;
		if (vkGetPhysicalDeviceSurfaceSupportKHR(device, i, surface, &present) == VK_SUCCESS &&
			present == VK_TRUE)
		{
			outQueueFamily = i;
			return true;
		}
	}
	return false;
}

static VkResult CreateVulkanContextDevice(VkPhysicalDevice device, uint32_t queueFamily)
{
	const char* deviceExtensions[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
	const float queuePriority[] = { 1.0f };
	VkDeviceQueueCreateInfo queueInfo{};
	queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
	queueInfo.queueFamilyIndex = queueFamily;
	queueInfo.queueCount = 1;
	queueInfo.pQueuePriorities = queuePriority;
	VkDeviceCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	createInfo.queueCreateInfoCount = 1;
	createInfo.pQueueCreateInfos = &queueInfo;
	createInfo.enabledExtensionCount = 1;
	createInfo.ppEnabledExtensionNames = deviceExtensions;

	VkDevice deviceHandle = VK_NULL_HANDLE;
	VkResult result = vkCreateDevice(device, &createInfo, g_Allocator, &deviceHandle);
	if (result != VK_SUCCESS)
		return result;

	g_PhysicalDevice = device;
	g_QueueFamily = queueFamily;
	g_Device = deviceHandle;
	vkGetDeviceQueue(g_Device, g_QueueFamily, 0, &g_Queue);
	return VK_SUCCESS;
}

static bool SelectVulkanDevice(VkSurfaceKHR surface)
{
	uint32_t gpuCount = 0;
	VkResult err = vkEnumeratePhysicalDevices(g_Instance, &gpuCount, nullptr);
	if (err != VK_SUCCESS || gpuCount == 0)
	{
		WL_ERROR_TAG("VULKAN", "vkEnumeratePhysicalDevices found no physical devices (result={})", (int)err);
		return false;
	}
	std::vector<VkPhysicalDevice> devices(gpuCount);
	err = vkEnumeratePhysicalDevices(g_Instance, &gpuCount, devices.data());
	if (err != VK_SUCCESS || gpuCount == 0)
		return false;

	// Try every candidate, best class first. A device is usable only when it
	// has a graphics queue that can present to this window, the swapchain
	// extension, surface formats/present modes, and can actually be created.
	// A discrete GPU that fails a check must not mask a working integrated GPU.
	for (int priority = 4; priority >= 0; --priority)
	{
		for (VkPhysicalDevice device : devices)
		{
			if (VulkanDevicePriority(device) != priority)
				continue;
			VkPhysicalDeviceProperties properties{};
			vkGetPhysicalDeviceProperties(device, &properties);
			const char* name = properties.deviceName;

			if (!VulkanDeviceHasExtension(device, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
			{
				WL_WARN_TAG("VULKAN", "Skipping GPU '{}': VK_KHR_swapchain is missing", name);
				continue;
			}
			uint32_t queueFamily = (uint32_t)-1;
			if (!VulkanDeviceSupportsPresent(device, surface, queueFamily))
			{
				WL_WARN_TAG("VULKAN", "Skipping GPU '{}': no graphics queue can present to this window", name);
				continue;
			}
			uint32_t formatCount = 0;
			uint32_t presentModeCount = 0;
			vkGetPhysicalDeviceSurfaceFormatsKHR(device, surface, &formatCount, nullptr);
			vkGetPhysicalDeviceSurfacePresentModesKHR(device, surface, &presentModeCount, nullptr);
			if (formatCount == 0 || presentModeCount == 0)
			{
				WL_WARN_TAG("VULKAN", "Skipping GPU '{}': no usable surface format or present mode", name);
				continue;
			}
			VkResult result = CreateVulkanContextDevice(device, queueFamily);
			if (result != VK_SUCCESS)
			{
				WL_WARN_TAG("VULKAN", "Skipping GPU '{}': vkCreateDevice failed (result={})", name, (int)result);
				continue;
			}
			WL_INFO_TAG("VULKAN", "Selected GPU '{}' ({}), queue family {}, surface formats {}, present modes {}",
				name, (int)properties.deviceType, queueFamily, formatCount, presentModeCount);
			return true;
		}
	}
	WL_ERROR_TAG("VULKAN", "No usable Vulkan device: graphics+present queue, swapchain extension and vkCreateDevice are all required");
	return false;
}

static void SetupVulkan(const char** extensions, uint32_t extensions_count,
	GLFWwindow* window, VkSurfaceKHR* outSurface)
{
	VkResult err;

	// Create Vulkan Instance
	{
		VkInstanceCreateInfo create_info = {};
		create_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
		create_info.enabledExtensionCount = extensions_count;
		create_info.ppEnabledExtensionNames = extensions;
#ifdef IMGUI_VULKAN_DEBUG_REPORT
		// Enabling validation layers
		const char* layers[] = { "VK_LAYER_KHRONOS_validation" };
		create_info.enabledLayerCount = 1;
		create_info.ppEnabledLayerNames = layers;

		// Enable debug report extension (we need additional storage, so we duplicate the user array to add our new extension to it)
		const char** extensions_ext = (const char**)malloc(sizeof(const char*) * (extensions_count + 1));
		memcpy(extensions_ext, extensions, extensions_count * sizeof(const char*));
		extensions_ext[extensions_count] = "VK_EXT_debug_report";
		create_info.enabledExtensionCount = extensions_count + 1;
		create_info.ppEnabledExtensionNames = extensions_ext;

		// Create Vulkan Instance
		err = vkCreateInstance(&create_info, g_Allocator, &g_Instance);
		check_vk_result(err);
		free(extensions_ext);

		// Get the function pointer (required for any extensions)
		auto vkCreateDebugReportCallbackEXT = (PFN_vkCreateDebugReportCallbackEXT)vkGetInstanceProcAddr(g_Instance, "vkCreateDebugReportCallbackEXT");
		IM_ASSERT(vkCreateDebugReportCallbackEXT != NULL);

		// Setup the debug report callback
		VkDebugReportCallbackCreateInfoEXT debug_report_ci = {};
		debug_report_ci.sType = VK_STRUCTURE_TYPE_DEBUG_REPORT_CALLBACK_CREATE_INFO_EXT;
		debug_report_ci.flags = VK_DEBUG_REPORT_ERROR_BIT_EXT | VK_DEBUG_REPORT_WARNING_BIT_EXT | VK_DEBUG_REPORT_PERFORMANCE_WARNING_BIT_EXT;
		debug_report_ci.pfnCallback = debug_report;
		debug_report_ci.pUserData = NULL;
		err = vkCreateDebugReportCallbackEXT(g_Instance, &debug_report_ci, g_Allocator, &g_DebugReport);
		check_vk_result(err);
#else
		// Create Vulkan Instance without any debug feature
		err = vkCreateInstance(&create_info, g_Allocator, &g_Instance);
		check_vk_result(err);
		IM_UNUSED(g_DebugReport);
#endif
	}

	// Create the presentation surface first. Device selection below validates
	// surface support for each candidate before committing to one.
	VkSurfaceKHR surface = VK_NULL_HANDLE;
	err = glfwCreateWindowSurface(g_Instance, window, g_Allocator, &surface);
	check_vk_result(err);
	*outSurface = surface;

	if (!SelectVulkanDevice(surface))
	{
		MessageBoxW(nullptr,
			L"未找到可用于 Robot-UI 的 Vulkan 显卡设备。\n\n"
			L"请到 AMD / Intel / NVIDIA 官网安装最新显卡驱动；双显卡笔记本请同时更新核显和独显驱动。\n"
			L"远程桌面、虚拟机和 Windows 沙盒通常不支持 Vulkan，请在本地桌面运行。\n"
			L"不需要安装 CUDA。",
			L"Robot-UI — Vulkan 初始化失败", MB_OK | MB_ICONERROR);
		check_vk_result(VK_ERROR_INCOMPATIBLE_DRIVER);
	}
	// Create Descriptor Pool
	{
		VkDescriptorPoolSize pool_sizes[] =
		{
			{ VK_DESCRIPTOR_TYPE_SAMPLER, 1000 },
			{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1000 },
			{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1000 },
			{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1000 },
			{ VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1000 },
			{ VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1000 },
			{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1000 },
			{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1000 },
			{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1000 },
			{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1000 },
			{ VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1000 }
		};
		VkDescriptorPoolCreateInfo pool_info = {};
		pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
		pool_info.maxSets = 1000 * IM_ARRAYSIZE(pool_sizes);
		pool_info.poolSizeCount = (uint32_t)IM_ARRAYSIZE(pool_sizes);
		pool_info.pPoolSizes = pool_sizes;
		err = vkCreateDescriptorPool(g_Device, &pool_info, g_Allocator, &g_DescriptorPool);
		check_vk_result(err);
	}
}

// All the ImGui_ImplVulkanH_XXX structures/functions are optional helpers used by the demo.
// Your real engine/app may not use them.
static void SetupVulkanWindow(ImGui_ImplVulkanH_Window* wd, VkSurfaceKHR surface, int width, int height)
{
	wd->Surface = surface;

	// Check for WSI support
	VkBool32 res;
	vkGetPhysicalDeviceSurfaceSupportKHR(g_PhysicalDevice, g_QueueFamily, wd->Surface, &res);
	if (res != VK_TRUE)
	{
		fprintf(stderr, "Error no WSI support on physical device 0\n");
		exit(-1);
	}

	// Select Surface Format
	const VkFormat requestSurfaceImageFormat[] = { VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8_UNORM, VK_FORMAT_R8G8B8_UNORM };
	const VkColorSpaceKHR requestSurfaceColorSpace = VK_COLORSPACE_SRGB_NONLINEAR_KHR;
	wd->SurfaceFormat = ImGui_ImplVulkanH_SelectSurfaceFormat(g_PhysicalDevice, wd->Surface, requestSurfaceImageFormat, (size_t)IM_ARRAYSIZE(requestSurfaceImageFormat), requestSurfaceColorSpace);

	// Select Present Mode
#ifdef IMGUI_UNLIMITED_FRAME_RATE
	VkPresentModeKHR present_modes[] = { VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_FIFO_KHR };
#else
	VkPresentModeKHR present_modes[] = { VK_PRESENT_MODE_FIFO_KHR };
#endif
	wd->PresentMode = ImGui_ImplVulkanH_SelectPresentMode(g_PhysicalDevice, wd->Surface, &present_modes[0], IM_ARRAYSIZE(present_modes));
	//printf("[vulkan] Selected PresentMode = %d\n", wd->PresentMode);

	// Create SwapChain, RenderPass, Framebuffer, etc.
	IM_ASSERT(g_MinImageCount >= 2);
	ImGui_ImplVulkanH_CreateOrResizeWindow(g_Instance, g_PhysicalDevice, g_Device, wd, g_QueueFamily, g_Allocator, width, height, g_MinImageCount);
}

static void CleanupVulkan()
{
	vkDestroyDescriptorPool(g_Device, g_DescriptorPool, g_Allocator);

#ifdef IMGUI_VULKAN_DEBUG_REPORT
	// Remove the debug report callback
	auto vkDestroyDebugReportCallbackEXT = (PFN_vkDestroyDebugReportCallbackEXT)vkGetInstanceProcAddr(g_Instance, "vkDestroyDebugReportCallbackEXT");
	vkDestroyDebugReportCallbackEXT(g_Instance, g_DebugReport, g_Allocator);
#endif // IMGUI_VULKAN_DEBUG_REPORT

	vkDestroyDevice(g_Device, g_Allocator);
	vkDestroyInstance(g_Instance, g_Allocator);
}

static void CleanupVulkanWindow()
{
	ImGui_ImplVulkanH_DestroyWindow(g_Instance, g_Device, &g_MainWindowData, g_Allocator);
}

static void FrameRender(Walnut::Application* application, ImGui_ImplVulkanH_Window* wd, ImDrawData* draw_data)
{
	VkResult err;

	VkSemaphore image_acquired_semaphore = wd->FrameSemaphores[wd->SemaphoreIndex].ImageAcquiredSemaphore;
	VkSemaphore render_complete_semaphore = wd->FrameSemaphores[wd->SemaphoreIndex].RenderCompleteSemaphore;
	err = vkAcquireNextImageKHR(g_Device, wd->Swapchain, UINT64_MAX, image_acquired_semaphore, VK_NULL_HANDLE, &wd->FrameIndex);
	if (err == VK_ERROR_OUT_OF_DATE_KHR || err == VK_SUBOPTIMAL_KHR)
	{
		g_SwapChainRebuild = true;
		return;
	}
	check_vk_result(err);

	s_CurrentFrameIndex = (s_CurrentFrameIndex + 1) % g_MainWindowData.ImageCount;

	ImGui_ImplVulkanH_Frame* fd = &wd->Frames[wd->FrameIndex];
	{
		err = vkWaitForFences(g_Device, 1, &fd->Fence, VK_TRUE, UINT64_MAX);    // wait indefinitely instead of periodically checking
		check_vk_result(err);

		err = vkResetFences(g_Device, 1, &fd->Fence);
		check_vk_result(err);
	}
	
	{
		// Free resources in queue
		for (auto& func : s_ResourceFreeQueue[s_CurrentFrameIndex])
			func();
		s_ResourceFreeQueue[s_CurrentFrameIndex].clear();
	}
	{
		// Free command buffers allocated by Application::GetCommandBuffer
		// These use g_MainWindowData.FrameIndex and not s_CurrentFrameIndex because they're tied to the swapchain image index
		auto& allocatedCommandBuffers = s_AllocatedCommandBuffers[wd->FrameIndex];
		if (allocatedCommandBuffers.size() > 0)
		{
			vkFreeCommandBuffers(g_Device, fd->CommandPool, (uint32_t)allocatedCommandBuffers.size(), allocatedCommandBuffers.data());
			allocatedCommandBuffers.clear();
		}

		err = vkResetCommandPool(g_Device, fd->CommandPool, 0);
		check_vk_result(err);
		VkCommandBufferBeginInfo info = {};
		info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		info.flags |= VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		err = vkBeginCommandBuffer(fd->CommandBuffer, &info);
		s_ActiveCommandBuffer = fd->CommandBuffer;
		check_vk_result(err);
	}
	{
		VkRenderPassBeginInfo info = {};
		info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
		info.renderPass = wd->RenderPass;
		info.framebuffer = fd->Framebuffer;
		info.renderArea.extent.width = wd->Width;
		info.renderArea.extent.height = wd->Height;
		info.clearValueCount = 1;
		info.pClearValues = &wd->ClearValue;
		vkCmdBeginRenderPass(fd->CommandBuffer, &info, VK_SUBPASS_CONTENTS_INLINE);
	}

	for (auto& layer : application->GetLayerStack())
		layer->OnRender();

	// Record dear imgui primitives into command buffer
	ImGui_ImplVulkan_RenderDrawData(draw_data, fd->CommandBuffer);

	// Submit command buffer
	vkCmdEndRenderPass(fd->CommandBuffer);
	{
		VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		VkSubmitInfo info = {};
		info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		info.waitSemaphoreCount = 1;
		info.pWaitSemaphores = &image_acquired_semaphore;
		info.pWaitDstStageMask = &wait_stage;
		info.commandBufferCount = 1;
		info.pCommandBuffers = &fd->CommandBuffer;
		info.signalSemaphoreCount = 1;
		info.pSignalSemaphores = &render_complete_semaphore;

		err = vkEndCommandBuffer(fd->CommandBuffer);
		s_ActiveCommandBuffer = nullptr;
		check_vk_result(err);
		err = vkQueueSubmit(g_Queue, 1, &info, fd->Fence);
		check_vk_result(err);
	}
}

static void FramePresent(ImGui_ImplVulkanH_Window* wd)
{
	if (g_SwapChainRebuild)
		return;
	VkSemaphore render_complete_semaphore = wd->FrameSemaphores[wd->SemaphoreIndex].RenderCompleteSemaphore;
	VkPresentInfoKHR info = {};
	info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	info.waitSemaphoreCount = 1;
	info.pWaitSemaphores = &render_complete_semaphore;
	info.swapchainCount = 1;
	info.pSwapchains = &wd->Swapchain;
	info.pImageIndices = &wd->FrameIndex;
	VkResult err = vkQueuePresentKHR(g_Queue, &info);
	if (err == VK_ERROR_OUT_OF_DATE_KHR || err == VK_SUBOPTIMAL_KHR)
	{
		g_SwapChainRebuild = true;
		return;
	}
	check_vk_result(err);
	wd->SemaphoreIndex = (wd->SemaphoreIndex + 1) % wd->ImageCount; // Now we can use the next set of semaphores
}

static void glfw_error_callback(int error, const char* description)
{
	fprintf(stderr, "Glfw Error %d: %s\n", error, description);
}

namespace Walnut {

	// 断电/硬卡死也要留下痕迹：每条立即 flush
	static void Heartbeat(const char* phase)
	{
		static const bool enabled = (std::getenv("ROBOTUI_HEARTBEAT") != nullptr);
		if (!enabled)
			return;

		FILE* f = nullptr;
		if (fopen_s(&f, "heartbeat.log", "a") != 0 || !f)
			return;

		SYSTEMTIME st{};
		GetLocalTime(&st);
		std::fprintf(f, "%02d:%02d:%02d.%03d  %s\n",
		             st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, phase);
		std::fflush(f);
		std::fclose(f);
	}

#include "Walnut/Embed/Walnut-Icon.embed"
#include "Walnut/Embed/WindowImages.embed"

	// ------------------------------------------------------------------------
	// 实时窗口缩放
	// ------------------------------------------------------------------------
	// Windows 的默认边框缩放会进入系统模态循环，阻塞 GLFW 的 PollEvents/主循环；
	// 拖拽期间没有新帧，扩大的区域只能显示黑色。这里把边框命中改成客户区点击，
	// 由主循环按鼠标位置调用 SetWindowPos：主循环不停，swapchain 下一帧即可跟随。
	namespace
	{
		struct LiveResizeState
		{
			HWND     hwnd = nullptr;
			WNDPROC  originalProc = nullptr;
			int      edge = 0;             // 1 左 / 2 上 / 4 右 / 8 下
			bool     active = false;
			bool     pending = false;
			RECT     startWindow{};
			POINT    startCursor{};
			RECT     targetWindow{};
			bool     hasTarget = false;
		};
		LiveResizeState g_LiveResize;
		HBRUSH g_WindowBgBrush = nullptr;
		COLORREF g_WindowBgColor = RGB(21, 21, 21);

		void SyncLiveResizeBackground()
		{
			const ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
			const auto channel = [](float v)
			{
				return (int)(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
			};
			const COLORREF color = RGB(channel(bg.x), channel(bg.y), channel(bg.z));
			if (g_WindowBgBrush && color == g_WindowBgColor)
				return;
			if (g_WindowBgBrush)
				DeleteObject(g_WindowBgBrush);
			g_WindowBgColor = color;
			g_WindowBgBrush = CreateSolidBrush(color);
		}

		int LiveResizeEdgeFromHit(LRESULT hit)
		{
			switch (hit)
			{
			case HTLEFT:        return 1;
			case HTTOP:         return 2;
			case HTRIGHT:       return 4;
			case HTBOTTOM:      return 8;
			case HTTOPLEFT:     return 1 | 2;
			case HTTOPRIGHT:    return 2 | 4;
			case HTBOTTOMLEFT:  return 1 | 8;
			case HTBOTTOMRIGHT: return 4 | 8;
			default:            return 0;
			}
		}

		// 与 GLFW 自定义边框的 WM_NCHITTEST 使用同一组边界厚度。
		int LiveResizeEdgeAtClient(HWND hwnd, int x, int y)
		{
			if (!hwnd || IsZoomed(hwnd) || IsIconic(hwnd))
				return 0;
			RECT rc{};
			if (!GetClientRect(hwnd, &rc))
				return 0;
			const int frame = GetSystemMetrics(SM_CYFRAME);
			int hit = 0;
			if (x <= 4)            hit |= 1;
			if (x >= rc.right - 4) hit |= 4;
			if (y <= 4 || y < frame) hit |= 2;
			if (y >= rc.bottom - 4)  hit |= 8;
			return hit;
		}

		HCURSOR LiveResizeCursor(int edge)
		{
			if ((edge == (1 | 2)) || (edge == (4 | 8)))
				return LoadCursorW(nullptr, IDC_SIZENWSE);
			if ((edge == (2 | 4)) || (edge == (1 | 8)))
				return LoadCursorW(nullptr, IDC_SIZENESW);
			if (edge & (1 | 4))
				return LoadCursorW(nullptr, IDC_SIZEWE);
			if (edge & (2 | 8))
				return LoadCursorW(nullptr, IDC_SIZENS);
			return LoadCursorW(nullptr, IDC_ARROW);
		}

		LRESULT CALLBACK LiveResizeWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
		{
			LiveResizeState& s = g_LiveResize;
			switch (msg)
			{
			case WM_ERASEBKGND:
			{
				if (g_WindowBgBrush)
				{
					RECT rc{};
					GetClientRect(hwnd, &rc);
					FillRect((HDC)wp, &rc, g_WindowBgBrush);
					return 1;
				}
				break;
			}
			case WM_NCHITTEST:
			{
				if (!s.originalProc)
					break;
				const LRESULT hit = CallWindowProcW(s.originalProc, hwnd, msg, wp, lp);
				if (!IsZoomed(hwnd) && !IsIconic(hwnd) && LiveResizeEdgeFromHit(hit) != 0)
					return HTCLIENT;   // 不再让 DefWindowProc 进入模态缩放循环
				return hit;
			}
			case WM_SETCURSOR:
			{
				if (s.active)
				{
					SetCursor(LiveResizeCursor(s.edge));
					return TRUE;
				}
				if (LOWORD(lp) == HTCLIENT)
				{
					POINT pt{};
					if (GetCursorPos(&pt))
					{
						ScreenToClient(hwnd, &pt);
						const int edge = LiveResizeEdgeAtClient(hwnd, pt.x, pt.y);
						if (edge)
						{
							SetCursor(LiveResizeCursor(edge));
							return TRUE;
						}
					}
				}
				break;
			}
			case WM_LBUTTONDOWN:
			case WM_LBUTTONDBLCLK:
			{
				if (!s.active)
				{
					const int edge = LiveResizeEdgeAtClient(hwnd,
						(int)(short)LOWORD(lp), (int)(short)HIWORD(lp));
					if (edge)
					{
						s.active = true;
						s.pending = false;
						s.edge = edge;
						GetWindowRect(hwnd, &s.startWindow);
						GetCursorPos(&s.startCursor);
						SetCapture(hwnd);
						SetCursor(LiveResizeCursor(edge));
						return 0;
					}
				}
				break;
			}
			case WM_MOUSEMOVE:
			{
				if (s.active)
				{
					s.pending = true;
					SetCursor(LiveResizeCursor(s.edge));
					return 0;
				}
				break;
			}
			case WM_LBUTTONUP:
			{
				if (s.active)
				{
					s.active = false;
					s.pending = false;
					s.edge = 0;
					if (GetCapture() == hwnd)
						ReleaseCapture();
					return 0;
				}
				break;
			}
			case WM_CAPTURECHANGED:
			{
				if (s.active)
				{
					s.active = false;
					s.pending = false;
					s.edge = 0;
				}
				break;   // 仍然交给 GLFW 维护其 cursor/focus 状态
			}
			case WM_NCDESTROY:
			{
				WNDPROC original = s.originalProc;
				s = LiveResizeState{};
				return original ? CallWindowProcW(original, hwnd, msg, wp, lp)
				                : DefWindowProcW(hwnd, msg, wp, lp);
			}
			}
			return s.originalProc
				? CallWindowProcW(s.originalProc, hwnd, msg, wp, lp)
				: DefWindowProcW(hwnd, msg, wp, lp);
		}

		void InstallLiveResize(GLFWwindow* window)
		{
			if (!window || g_LiveResize.originalProc)
				return;
			HWND hwnd = (HWND)glfwGetWin32Window(window);
			if (!hwnd)
				return;
			g_LiveResize = LiveResizeState{};
			g_LiveResize.hwnd = hwnd;
			g_LiveResize.originalProc = (WNDPROC)SetWindowLongPtrW(
				hwnd, GWLP_WNDPROC, (LONG_PTR)LiveResizeWndProc);
		}

		// 主循环 OnUpdate 之后调用：先只计算本帧目标窗口矩形，不马上改 HWND。
		// outDeltaW/H 是本帧目标客户区相对当前客户区的增量；UI 将按目标尺寸
		// 先完成整帧布局和绘制，然后才把窗口改到目标尺寸。
		bool PrepareLiveResize(int& outDeltaW, int& outDeltaH)
		{
			LiveResizeState& s = g_LiveResize;
			if (!s.active || !s.pending || !s.hwnd || !IsWindow(s.hwnd))
				return false;
			POINT p{};
			if (!GetCursorPos(&p))
				return false;
			s.pending = false;

			const int dx = p.x - s.startCursor.x;
			const int dy = p.y - s.startCursor.y;
			RECT r = s.startWindow;
			if (s.edge & 1) r.left   += dx;
			if (s.edge & 2) r.top    += dy;
			if (s.edge & 4) r.right  += dx;
			if (s.edge & 8) r.bottom += dy;

			const int minW = (std::max)(160, (int)GetSystemMetrics(SM_CXMINTRACK));
			const int minH = (std::max)(120, (int)GetSystemMetrics(SM_CYMINTRACK));
			if (r.right - r.left < minW)
			{
				if (s.edge & 1) r.left = r.right - minW;
				else            r.right = r.left + minW;
			}
			if (r.bottom - r.top < minH)
			{
				if (s.edge & 2) r.top = r.bottom - minH;
				else            r.bottom = r.top + minH;
			}
			RECT current{};
			GetWindowRect(s.hwnd, &current);
			outDeltaW = (r.right - r.left) - (current.right - current.left);
			outDeltaH = (r.bottom - r.top) - (current.bottom - current.top);
			if (outDeltaW == 0 && outDeltaH == 0)
			{
				s.hasTarget = false;
				return false;
			}
			s.targetWindow = r;
			s.hasTarget = true;
			return true;
		}

		// 等到下一次显示器 vblank 的起点（DwmFlush 返回的是合成结束，已经偏晚）。
		void WaitForDwmVBlank()
		{
			DWM_TIMING_INFO timing{};
			timing.cbSize = sizeof(timing);
			if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) &&
				timing.qpcRefreshPeriod > 0 && timing.qpcVBlank > 0)
			{
				LARGE_INTEGER now{};
				QueryPerformanceCounter(&now);
				const long long period = (long long)timing.qpcRefreshPeriod;
				long long next = (long long)timing.qpcVBlank + period;
				if (next <= now.QuadPart)
					next += ((now.QuadPart - next) / period + 1) * period;
				// DwmFlush 返回的是“本轮合成完成”，往往已在 vblank 之后
				// 几毫秒，剩下的时间不足一个周期；直接等到下一次 vblank 的
				// 起点，改窗口尺寸后才有完整 16.7ms 预算。
				for (;;)
				{
					QueryPerformanceCounter(&now);
					if (now.QuadPart >= next)
						break;
					YieldProcessor();
				}
				return;
			}
			BOOL composition = FALSE;
			if (SUCCEEDED(DwmIsCompositionEnabled(&composition)) && composition)
				DwmFlush();
		}

		// 整帧 UI 已经按目标尺寸构建完，最后一步才改 HWND 并立刻重建/送显。
		void ApplyPreparedLiveResize()
		{
			LiveResizeState& s = g_LiveResize;
			if (!s.hasTarget || !s.hwnd || !IsWindow(s.hwnd))
				return;
			s.hasTarget = false;
			// 与新一轮 DWM 合成对齐；此时 UI 布局/绘制数据已全部准备好，
			// 改尺寸后只剩 swapchain 重建和提交，能落在同一个刷新周期内。
			// 注意顺序：先等上一帧 GPU/队列空闲，再对齐 DWM。反过来会在对齐
			// 完成之后才等上一次 Present（FIFO 可能一直等到下一个 vblank），
			// 白白吃掉整个刷新周期，随后 SetWindowPos 又会撞进下一次合成。
			Heartbeat("L: before_gpu_wait");
			if (g_Device)
				vkDeviceWaitIdle(g_Device);
			Heartbeat("L: after_gpu_wait");
			WaitForDwmVBlank();
			Heartbeat("L: after_vblank");
			const RECT& r = s.targetWindow;
			RECT oldClient{};
			GetClientRect(s.hwnd, &oldClient);
			SetWindowPos(s.hwnd, nullptr, r.left, r.top,
				r.right - r.left, r.bottom - r.top,
				SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
			Heartbeat("L: after_setwindowpos");
			// 新露出的条带先填成当前主题的 WindowBg，随后新帧马上覆盖。
			// 即使这一两步之间恰好错过 DWM 合成，看到的也是主题底色而不是黑边。
			if (g_WindowBgBrush)
			{
				RECT nc{};
				GetClientRect(s.hwnd, &nc);
				const int oldW = oldClient.right - oldClient.left;
				const int oldH = oldClient.bottom - oldClient.top;
				const int newW = nc.right - nc.left;
				const int newH = nc.bottom - nc.top;
				if (HDC dc = GetDC(s.hwnd))
				{
					if (newW > oldW)
					{
						RECT strip{ oldW, 0, newW, newH };
						FillRect(dc, &strip, g_WindowBgBrush);
					}
					if (newH > oldH)
					{
						RECT strip{ 0, oldH, (std::min)(oldW, newW), newH };
						FillRect(dc, &strip, g_WindowBgBrush);
					}
					ReleaseDC(s.hwnd, dc);
				}
			}
			Heartbeat("L: after_strips");
		}
	}

	Application::Application(const ApplicationSpecification& specification)
		: m_Specification(specification)
	{
		s_Instance = this;

		Init();
	}

	Application::~Application()
	{
		Shutdown();

		s_Instance = nullptr;
	}

	Application& Application::Get()
	{
		return *s_Instance;
	}

	void Application::Init()
	{
		// Intialize logging
		Log::Init();

		// 独立 Win32 启动窗口：必须在 glfwInit() 之后创建。
		// GLFW 初始化时会设置进程 DPI awareness；先创建 splash 会让窗口
		// 按 DPI-unaware 坐标定位，随后进程切换为 per-monitor aware，
		// 窗口就会偏到左上（高缩放/拔插显示器时特别明显）。
		// Setup GLFW window
		glfwSetErrorCallback(glfw_error_callback);
		if (!glfwInit())
		{
			std::cerr << "Could not initalize GLFW!\n";
			return;
		}
		if (!m_Specification.IconPath.empty())
			Splash_Create(m_Specification.IconPath.string().c_str(), m_Specification.Name.c_str(),
				m_Specification.Version.c_str());

		glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);

		if (m_Specification.CustomTitlebar)
		{
			glfwWindowHint(GLFW_TITLEBAR, false);

			// NOTE(Yan): Undecorated windows are probably
			//            also desired, so make this an option
			// glfwWindowHint(GLFW_DECORATED, false);
		}

		GLFWmonitor* primaryMonitor = glfwGetPrimaryMonitor();
		const GLFWvidmode* videoMode = glfwGetVideoMode(primaryMonitor);

		int monitorX, monitorY;
		glfwGetMonitorPos(primaryMonitor, &monitorX, &monitorY);

		glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

		m_WindowHandle = glfwCreateWindow(m_Specification.Width, m_Specification.Height, m_Specification.Name.c_str(), NULL, NULL);
		if (m_WindowHandle && m_Specification.WindowResizeable)
			InstallLiveResize(m_WindowHandle);

		if (m_Specification.CenterWindow)
		{
			glfwSetWindowPos(m_WindowHandle,
				monitorX + (videoMode->width - m_Specification.Width) / 2,
				monitorY + (videoMode->height - m_Specification.Height) / 2);

			glfwSetWindowAttrib(m_WindowHandle, GLFW_RESIZABLE, m_Specification.WindowResizeable ? GLFW_TRUE : GLFW_FALSE);
		}

		Splash_Update();

		// Setup Vulkan
		if (!glfwVulkanSupported())
		{
			std::cerr << "GLFW: Vulkan not supported!\n";
			return;
		}
		
		// Set icon
		GLFWimage icon;
		int channels;
		if (!m_Specification.IconPath.empty())
		{
			std::string iconPathStr = m_Specification.IconPath.string();
			icon.pixels = stbi_load(iconPathStr.c_str(), &icon.width, &icon.height, &channels, 4);
			glfwSetWindowIcon(m_WindowHandle, 1, &icon);
			stbi_image_free(icon.pixels);
		}

		glfwSetWindowUserPointer(m_WindowHandle, this);
		glfwSetTitlebarHitTestCallback(m_WindowHandle, [](GLFWwindow* window, int x, int y, int* hit)
		{
			Application* app = (Application*)glfwGetWindowUserPointer(window);
			*hit = app->IsTitleBarHovered();
		});

		uint32_t extensions_count = 0;
		const char** extensions = glfwGetRequiredInstanceExtensions(&extensions_count);
		VkSurfaceKHR surface = VK_NULL_HANDLE;
		SetupVulkan(extensions, extensions_count, m_WindowHandle, &surface);

		Splash_Update();

		VkResult err = VK_SUCCESS;

		// Create Framebuffers
		int w, h;
		glfwGetFramebufferSize(m_WindowHandle, &w, &h);
		ImGui_ImplVulkanH_Window* wd = &g_MainWindowData;
		SetupVulkanWindow(wd, surface, w, h);

		s_AllocatedCommandBuffers.resize(wd->ImageCount);
		s_ResourceFreeQueue.resize(wd->ImageCount);

		// Setup Dear ImGui context
		IMGUI_CHECKVERSION();
		ImGui::CreateContext();

		// 布局文件固定写到 exe 所在目录，避免「VS 启动 / 双击 exe」写到不同 CWD
		{
			static char s_IniPath[MAX_PATH] = {};
			if (GetModuleFileNameA(nullptr, s_IniPath, MAX_PATH))
			{
				char* slash = strrchr(s_IniPath, '\\');
				if (slash)
				{
					strcpy_s(slash + 1, MAX_PATH - (slash + 1 - s_IniPath), "imgui.ini");
					ImGui::GetIO().IniFilename = s_IniPath;
				}
			}
		}
		ImGuiIO& io = ImGui::GetIO(); (void)io;
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;       // Enable Keyboard Controls
		//io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;      // Enable Gamepad Controls
		io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;           // Enable Docking
		// 多视口（窗口拖出主窗口 → 独立平台窗口 + 独立 swapchain）在快速缩放下
		// 容易把驱动卡死（实测整机冻结、无 TDR 记录）。默认关闭，
		// 需要时用 ROBOTUI_MULTIVIEWPORT=1 打开。
		if (std::getenv("ROBOTUI_MULTIVIEWPORT"))
			io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
		//io.ConfigViewportsNoAutoMerge = true;
		//io.ConfigViewportsNoTaskBarIcon = true;

		// Theme colors
		UI::SetHazelTheme();

		// Style
		ImGuiStyle& style = ImGui::GetStyle();
		style.WindowPadding = ImVec2(10.0f, 10.0f);
		style.FramePadding = ImVec2(8.0f, 6.0f);
		style.ItemSpacing = ImVec2(6.0f, 6.0f);
		style.ChildRounding = 6.0f;
		style.PopupRounding = 6.0f;
		style.FrameRounding = 6.0f;
		style.WindowTitleAlign = ImVec2(0.5f, 0.5f);

		// When viewports are enabled we tweak WindowRounding/WindowBg so platform windows can look identical to regular ones.
		if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
		{
			style.WindowRounding = 0.0f;
			style.Colors[ImGuiCol_WindowBg].w = 1.0f;
		}

		// Setup Platform/Renderer backends
		ImGui_ImplGlfw_InitForVulkan(m_WindowHandle, true);
		ImGui_ImplVulkan_InitInfo init_info = {};
		init_info.Instance = g_Instance;
		init_info.PhysicalDevice = g_PhysicalDevice;
		init_info.Device = g_Device;
		init_info.QueueFamily = g_QueueFamily;
		init_info.Queue = g_Queue;
		init_info.PipelineCache = g_PipelineCache;
		init_info.DescriptorPool = g_DescriptorPool;
		init_info.Subpass = 0;
		init_info.MinImageCount = g_MinImageCount;
		init_info.ImageCount = wd->ImageCount;
		init_info.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
		init_info.Allocator = g_Allocator;
		init_info.CheckVkResultFn = check_vk_result;
		ImGui_ImplVulkan_Init(&init_info, wd->RenderPass);

		Splash_Update();

		// Load default font
		ImFontConfig fontConfig;
		fontConfig.FontDataOwnedByAtlas = false;
		ImFont* robotoFont = io.Fonts->AddFontFromMemoryTTF((void*)g_RobotoRegular, sizeof(g_RobotoRegular), 20.0f, &fontConfig);
		s_DefaultFontData = g_RobotoRegular;
		s_DefaultFontSize = sizeof(g_RobotoRegular);
		s_Fonts["Default"] = robotoFont;
		s_Fonts["Bold"] = io.Fonts->AddFontFromMemoryTTF((void*)g_RobotoBold, sizeof(g_RobotoBold), 20.0f, &fontConfig);
		s_Fonts["Italic"] = io.Fonts->AddFontFromMemoryTTF((void*)g_RobotoItalic, sizeof(g_RobotoItalic), 20.0f, &fontConfig);
		io.FontDefault = robotoFont;

		// 中文字体：系统里存在则追加并设为默认，供语言包使用。
		// 图集在下面的 Upload Fonts 块里统一上传，因此这里不需要额外重建。
		// ROBOTUI_NO_CJK=1 可跳过（用于排查启动期问题）
		char cjkSkip[8] = {};
		if (GetEnvironmentVariableA("ROBOTUI_NO_CJK", cjkSkip, sizeof(cjkSkip)) > 0)
		{
			// 跳过中文字体加载
		}
		else
		{
			const char* cjkCandidates[] = {
				"C:\\Windows\\Fonts\\msyh.ttc",
				"C:\\Windows\\Fonts\\msyh.ttf",
				"C:\\Windows\\Fonts\\simhei.ttf",
				"C:\\Windows\\Fonts\\simsun.ttc",
			};
			for (const char* path : cjkCandidates)
			{
				if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
					continue;

				// 完整 CJK 范围约 2.1 万字形：oversample 必须降到 1，
				// 否则宽度放不进 4096² 的图集。
				ImFontConfig cjkConfig;
				cjkConfig.OversampleH = 1;
				cjkConfig.OversampleV = 1;
				cjkConfig.PixelSnapH  = true;

				ImFont* cjkFont = io.Fonts->AddFontFromFileTTF(
					path, 18.0f, &cjkConfig,
					io.Fonts->GetGlyphRangesChineseFull());
				if (cjkFont)
				{
					io.FontDefault = cjkFont;
					s_DefaultCjkPath = path;
					s_DefaultCjkSize = 18.0f;
					break;
				}
			}
		}

		// Upload Fonts
		{
			// Use any command queue
			VkCommandPool command_pool = wd->Frames[wd->FrameIndex].CommandPool;
			VkCommandBuffer command_buffer = wd->Frames[wd->FrameIndex].CommandBuffer;

			err = vkResetCommandPool(g_Device, command_pool, 0);
			check_vk_result(err);
			VkCommandBufferBeginInfo begin_info = {};
			begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
			begin_info.flags |= VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
			err = vkBeginCommandBuffer(command_buffer, &begin_info);
			check_vk_result(err);

			ImGui_ImplVulkan_CreateFontsTexture(command_buffer);

			VkSubmitInfo end_info = {};
			end_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
			end_info.commandBufferCount = 1;
			end_info.pCommandBuffers = &command_buffer;
			err = vkEndCommandBuffer(command_buffer);
			check_vk_result(err);
			err = vkQueueSubmit(g_Queue, 1, &end_info, VK_NULL_HANDLE);
			check_vk_result(err);

			err = vkDeviceWaitIdle(g_Device);
			check_vk_result(err);
			ImGui_ImplVulkan_DestroyFontUploadObjects();
		}

		// Load images
		{
			uint32_t w, h;
			void* data = nullptr;
			if (!m_Specification.IconPath.empty())
			{
				std::string pathStr = m_Specification.IconPath.string();
				int channels;
				data = stbi_load(pathStr.c_str(), (int*)&w, (int*)&h, &channels, 4);
				if (!data)
					WL_WARN_TAG("APP", "Failed to load header icon: {0}", pathStr);
			}
			if (!data)
				data = Image::Decode(g_WalnutIcon, sizeof(g_WalnutIcon), w, h);
			m_AppHeaderIcon = std::make_shared<Walnut::Image>(w, h, ImageFormat::RGBA, data);
			if (data) free(data);
		}
		{
			uint32_t w, h;
			void* data = Image::Decode(g_WindowMinimizeIcon, sizeof(g_WindowMinimizeIcon), w, h);
			m_IconMinimize = std::make_shared<Walnut::Image>(w, h, ImageFormat::RGBA, data);
			free(data);
		}
		{
			uint32_t w, h;
			void* data = Image::Decode(g_WindowMaximizeIcon, sizeof(g_WindowMaximizeIcon), w, h);
			m_IconMaximize = std::make_shared<Walnut::Image>(w, h, ImageFormat::RGBA, data);
			free(data);
		}
		{
			uint32_t w, h;
			void* data = Image::Decode(g_WindowRestoreIcon, sizeof(g_WindowRestoreIcon), w, h);
			m_IconRestore = std::make_shared<Walnut::Image>(w, h, ImageFormat::RGBA, data);
			free(data);
		}
		{
			uint32_t w, h;
			void* data = Image::Decode(g_WindowCloseIcon, sizeof(g_WindowCloseIcon), w, h);
			m_IconClose = std::make_shared<Walnut::Image>(w, h, ImageFormat::RGBA, data);
			free(data);
		}

	}

	void Application::Shutdown()
	{
		for (auto& layer : m_LayerStack)
			layer->OnDetach();

		m_LayerStack.clear();

		// 必须在 Vulkan 清理前释放菜单回调中持有的 Layer 引用，
		// 否则 Layer 的 Image 等 Vulkan 资源会延迟到 ~Application() 才析构，
		// 导致 vkDestroyDevice 时报资源泄漏
		m_MenubarCallback = nullptr;
		m_TitlebarIconsCallback = nullptr;

		// 应用层释放 GPU 资源（如工具条图标纹理）：必须在这里，设备仍然有效
		if (m_ShutdownCallback) { m_ShutdownCallback(); m_ShutdownCallback = nullptr; }

		// Release resources
		// NOTE(Yan): to avoid doing this manually, we shouldn't
		//            store resources in this Application class
		m_AppHeaderIcon.reset();
		m_IconClose.reset();
		m_IconMinimize.reset();
		m_IconMaximize.reset();
		m_IconRestore.reset();

		// Cleanup
		VkResult err = vkDeviceWaitIdle(g_Device);
		check_vk_result(err);

		// Free resources in queue
		for (auto& queue : s_ResourceFreeQueue)
		{
			for (auto& func : queue)
				func();
		}
		s_ResourceFreeQueue.clear();

		ImGui_ImplVulkan_Shutdown();
		ImGui_ImplGlfw_Shutdown();
		// 显式写布局文件，确保正常退出一定能保存
		ImGui::SaveIniSettingsToDisk(ImGui::GetIO().IniFilename);
		ImGui::DestroyContext();

		CleanupVulkanWindow();
		CleanupVulkan();

		glfwDestroyWindow(m_WindowHandle);
		glfwTerminate();

		g_ApplicationRunning = false;

		Log::Shutdown();
	}

	void Application::UI_DrawTitlebar(float& outTitlebarHeight)
	{
		const float titlebarHeight = 58.0f;
		// 图标行画在标题栏内部，但底边要留一点空隙：图标悬停高亮向外扩 3px，
		// 若标题栏底边与 dock 区 tab bar 齐平，高亮框会被 tab bar 盖住。
		constexpr float kIconsBottomGap = 6.0f;
		const bool isMaximized = IsMaximized();
		float titlebarVerticalOffset = isMaximized ? -6.0f : 0.0f;
		const ImVec2 windowPadding = ImGui::GetCurrentWindow()->WindowPadding;

		ImGui::SetCursorPos(ImVec2(windowPadding.x, windowPadding.y + titlebarVerticalOffset));
		const ImVec2 titlebarMin = ImGui::GetCursorScreenPos();
		const ImVec2 titlebarMax = { ImGui::GetCursorScreenPos().x + ImGui::GetWindowWidth() - windowPadding.y * 2.0f,
									 ImGui::GetCursorScreenPos().y + titlebarHeight };
		auto* bgDrawList = ImGui::GetBackgroundDrawList();
		auto* fgDrawList = ImGui::GetForegroundDrawList();
		bgDrawList->AddRectFilled(titlebarMin, titlebarMax, UI::Colors::Theme::titlebar);
		// DEBUG TITLEBAR BOUNDS
		// fgDrawList->AddRect(titlebarMin, titlebarMax, UI::Colors::Theme::invalidPrefab);

		// Logo：与「菜单行 + 图标行」这个两行块的垂直中心对齐，
		// 而不是只对齐第一行（否则整块看起来偏上）。高度变化时自动跟随。
		// 注意：titlebarMin 已经包含了 titlebarVerticalOffset（最大化时的 -6），
		// 这里不能再加一次，否则最大化时 logo 会额外上移 6px 被顶部裁掉。
		{
			const int logoWidth = 48;// m_LogoTex->GetWidth();
			const int logoHeight = 48;// m_LogoTex->GetHeight();
			const float blockHeight = titlebarHeight + (m_TitlebarIconsCallback ? kIconsBottomGap : 0.0f);
			const float logoTop = (blockHeight - (float)logoHeight) * 0.5f;
			const ImVec2 logoOffset(16.0f + windowPadding.x, logoTop);
			const ImVec2 logoRectStart = { titlebarMin.x + logoOffset.x, titlebarMin.y + logoOffset.y };
			const ImVec2 logoRectMax = { logoRectStart.x + logoWidth, logoRectStart.y + logoHeight };
			fgDrawList->AddImage(m_AppHeaderIcon->GetDescriptorSet(), logoRectStart, logoRectMax);
		}

		ImGui::BeginHorizontal("Titlebar", { ImGui::GetWindowWidth() - windowPadding.y * 2.0f, ImGui::GetFrameHeightWithSpacing() });

		static float moveOffsetX;
		static float moveOffsetY;
		const float w = ImGui::GetContentRegionAvail().x;
		const float buttonsAreaWidth = 94;

		// Title bar drag area
		// On Windows we hook into the GLFW win32 window internals
		ImGui::SetCursorPos(ImVec2(windowPadding.x, windowPadding.y + titlebarVerticalOffset)); // Reset cursor pos
		// DEBUG DRAG BOUNDS
		// fgDrawList->AddRect(ImGui::GetCursorScreenPos(), ImVec2(ImGui::GetCursorScreenPos().x + w - buttonsAreaWidth, ImGui::GetCursorScreenPos().y + titlebarHeight), UI::Colors::Theme::invalidPrefab);
		ImGui::InvisibleButton("##titleBarDragZone", ImVec2(w - buttonsAreaWidth, titlebarHeight));

		m_TitleBarHovered = ImGui::IsItemHovered();

		if (isMaximized)
		{
			float windowMousePosY = ImGui::GetMousePos().y - ImGui::GetCursorScreenPos().y;
			if (windowMousePosY >= 0.0f && windowMousePosY <= 5.0f)
				m_TitleBarHovered = true; // Account for the top-most pixels which don't register
		}

		// Draw Menubar
		if (m_MenubarCallback)
		{
			ImGui::SuspendLayout();
			{
				ImGui::SetItemAllowOverlap();
				const float logoHorizontalOffset = 16.0f * 2.0f + 48.0f + windowPadding.x;
				ImGui::SetCursorPos(ImVec2(logoHorizontalOffset, 6.0f + titlebarVerticalOffset));
				UI_DrawMenubar();

				if (ImGui::IsItemHovered())
					m_TitleBarHovered = false;
			}

			ImGui::ResumeLayout();
		}

		{
			// Centered Window title
			ImVec2 currentCursorPos = ImGui::GetCursorPos();
			ImVec2 textSize = ImGui::CalcTextSize(m_Specification.Name.c_str());
			ImGui::SetCursorPos(ImVec2(ImGui::GetWindowWidth() * 0.5f - textSize.x * 0.5f, 2.0f + windowPadding.y + 6.0f));
			ImGui::Text("%s", m_Specification.Name.c_str()); // Draw title
			ImGui::SetCursorPos(currentCursorPos);


		}

		// Window buttons
		const ImU32 buttonColN = UI::Colors::ColorWithMultipliedValue(UI::Colors::Theme::text, 0.9f);
		const ImU32 buttonColH = UI::Colors::ColorWithMultipliedValue(UI::Colors::Theme::text, 1.2f);
		const ImU32 buttonColP = UI::Colors::Theme::textDarker;
		const float buttonWidth = 14.0f;
		const float buttonHeight = 14.0f;

		// Minimize Button

		ImGui::Spring();
		UI::ShiftCursorY(8.0f);
		{
			const int iconWidth = m_IconMinimize->GetWidth();
			const int iconHeight = m_IconMinimize->GetHeight();
			const float padY = (buttonHeight - (float)iconHeight) / 2.0f;
			if (ImGui::InvisibleButton("Minimize", ImVec2(buttonWidth, buttonHeight)))
			{
				// TODO: move this stuff to a better place, like Window class
				if (m_WindowHandle)
				{
					Application::Get().QueueEvent([windowHandle = m_WindowHandle]() { glfwIconifyWindow(windowHandle); });
				}
			}

			UI::DrawButtonImage(m_IconMinimize, buttonColN, buttonColH, buttonColP, UI::RectExpanded(UI::GetItemRect(), 0.0f, -padY));
		}


		// Maximize Button
		ImGui::Spring(-1.0f, 17.0f);
		UI::ShiftCursorY(8.0f);
		{
			const int iconWidth = m_IconMaximize->GetWidth();
			const int iconHeight = m_IconMaximize->GetHeight();

			const bool isMaximized = IsMaximized();

			if (ImGui::InvisibleButton("Maximize", ImVec2(buttonWidth, buttonHeight)))
			{
				Application::Get().QueueEvent([isMaximized, windowHandle = m_WindowHandle]()
				{
					if (isMaximized)
						glfwRestoreWindow(windowHandle);
					else
						glfwMaximizeWindow(windowHandle);
				});
			}

			UI::DrawButtonImage(isMaximized ? m_IconRestore : m_IconMaximize, buttonColN, buttonColH, buttonColP);
		}

		// Close Button
		ImGui::Spring(-1.0f, 15.0f);
		UI::ShiftCursorY(8.0f);
		{
			const int iconWidth = m_IconClose->GetWidth();
			const int iconHeight = m_IconClose->GetHeight();
			if (ImGui::InvisibleButton("Close", ImVec2(buttonWidth, buttonHeight)))
				Application::Get().Close();

			UI::DrawButtonImage(m_IconClose, UI::Colors::Theme::text, UI::Colors::ColorWithMultipliedValue(UI::Colors::Theme::text, 1.4f), buttonColP);
		}

		ImGui::Spring(-1.0f, 18.0f);
		ImGui::EndHorizontal();

		// 第二行：工具栏（图标由应用注入）
		// 注意：图标行画在标题栏“内部”（y = titlebarHeight - rowHeight），
		// 它的高度已经算进 titlebarHeight，不能再累加整个 rowHeight，
		// 否则标题栏下方会多出一条 18px 的空带，看起来"上栏偏高"。
		// 只在底部补 kIconsBottomGap（见函数开头的说明）。
		float totalTitlebarHeight = titlebarHeight;
		if (m_TitlebarIconsCallback)
		{
			const float rowHeight = 18.0f;
			ImGui::SuspendLayout();
			ImGui::SetCursorPos(ImVec2(16.0f * 2.0f + 48.0f + windowPadding.x, titlebarHeight - rowHeight));
			ImGui::BeginGroup();
			const bool iconsHovered = m_TitlebarIconsCallback();
			ImGui::EndGroup();
			ImGui::ResumeLayout();
			totalTitlebarHeight += kIconsBottomGap;

			// 图标行是普通客户区控件，不能算标题栏拖动区：
			// 命中测试若返回 HTCAPTION，系统会把点击当成拖动标题栏，
			// ImGui 收不到按下/抬起，图标就永远点不动。
			if (iconsHovered)
				m_TitleBarHovered = false;
		}

		outTitlebarHeight = totalTitlebarHeight;
	}

	void Application::UI_DrawMenubar()
	{
		if (!m_MenubarCallback)
			return;

		if (m_Specification.CustomTitlebar)
		{
			const ImRect menuBarRect = { ImGui::GetCursorPos(), { ImGui::GetContentRegionAvail().x + ImGui::GetCursorScreenPos().x, ImGui::GetFrameHeightWithSpacing() } };

			ImGui::BeginGroup();
			if (UI::BeginMenubar(menuBarRect))
			{
				m_MenubarCallback();
			}

			UI::EndMenubar();
			ImGui::EndGroup();

		}
		else
		{
			if (ImGui::BeginMenuBar())
			{
				m_MenubarCallback();
				ImGui::EndMenuBar();
			}
		}
	}

	void Application::Run()
	{
		m_Running = true;

		// 延迟显示 GLFW 窗口：先渲染第一帧（窗口仍隐藏），渲染完成后再显示
		// 这样 Windows 不会先画个白窗

		ImGui_ImplVulkanH_Window* wd = &g_MainWindowData;
		ImVec4 clear_color = ImVec4(0.082f, 0.082f, 0.082f, 1.00f);  // 匹配主题 WindowBg (21,21,21)
		ImGuiIO& io = ImGui::GetIO();

		bool windowShown = false;

		// Main loop
		while (!glfwWindowShouldClose(m_WindowHandle) && m_Running)
		{
			// Poll and handle events (inputs, window resize, etc.)
			// You can read the io.WantCaptureMouse, io.WantCaptureKeyboard flags to tell if dear imgui wants to use your inputs.
			// - When io.WantCaptureMouse is true, do not dispatch mouse input data to your main application.
			// - When io.WantCaptureKeyboard is true, do not dispatch keyboard input data to your main application.
			// Generally you may always pass all inputs to dear imgui, and hide them from your application based on those two flags.
			glfwPollEvents();

			// 字体换装：在帧开始前重建图集并重新上传，避免打断绘制
			if (Application::HasPendingFontReload())
			{
				ImGui_ImplVulkanH_Window* fontWd = &g_MainWindowData;
				ImGuiIO& fontIo = ImGui::GetIO();

				ImFontConfig cfg;
				cfg.OversampleH = 2;
				cfg.OversampleV = 1;
				cfg.PixelSnapH  = true;
				cfg.FontDataOwnedByAtlas = false;

				fontIo.Fonts->Clear();

				if (!s_PendingFontPath.empty())
				{
					// 主字体：拉丁字符集
					ImFont* font = fontIo.Fonts->AddFontFromFileTTF(
						s_PendingFontPath.c_str(), s_PendingFontSize, &cfg);
					if (font)
						fontIo.FontDefault = font;

					// 合并中文字体：换字体后中文仍要能显示
					if (!s_DefaultCjkPath.empty())
					{
						ImFontConfig mergeCfg;
						mergeCfg.MergeMode     = true;
						mergeCfg.OversampleH   = 1;
						mergeCfg.OversampleV   = 1;
						mergeCfg.PixelSnapH    = true;
						fontIo.Fonts->AddFontFromFileTTF(
							s_DefaultCjkPath.c_str(), s_PendingFontSize, &mergeCfg,
							fontIo.Fonts->GetGlyphRangesChineseFull());
					}
				}
				else
				{
					// 恢复启动时的默认字体（Roboto + 系统中文字体）
					if (s_DefaultFontData && s_DefaultFontSize)
						fontIo.Fonts->AddFontFromMemoryTTF((void*)s_DefaultFontData, (int)s_DefaultFontSize,
						                                   20.0f, &cfg);
					if (!s_DefaultCjkPath.empty())
					{
						ImFont* cjk = fontIo.Fonts->AddFontFromFileTTF(
							s_DefaultCjkPath.c_str(), s_DefaultCjkSize, &cfg,
							fontIo.Fonts->GetGlyphRangesChineseFull());
						if (cjk)
							fontIo.FontDefault = cjk;
					}
				}

				fontIo.Fonts->Build();

				vkDeviceWaitIdle(g_Device);

				// 顺序很重要：先销毁旧图集/管线，再重建管线与采样器，
				// 最后才上传新字体纹理（上传时需要 FontSampler 与描述符布局）。
				ImGui_ImplVulkan_DestroyDeviceObjects();
				ImGui_ImplVulkan_CreateDeviceObjects();

				VkCommandPool   fontPool = fontWd->Frames[fontWd->FrameIndex].CommandPool;
				VkCommandBuffer fontCmd  = fontWd->Frames[fontWd->FrameIndex].CommandBuffer;

				vkResetCommandPool(g_Device, fontPool, 0);
				VkCommandBufferBeginInfo fontBi = {};
				fontBi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
				fontBi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
				vkBeginCommandBuffer(fontCmd, &fontBi);
				ImGui_ImplVulkan_CreateFontsTexture(fontCmd);
				VkSubmitInfo fontSi = {};
				fontSi.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
				fontSi.commandBufferCount = 1;
				fontSi.pCommandBuffers = &fontCmd;
				vkEndCommandBuffer(fontCmd);
				vkQueueSubmit(g_Queue, 1, &fontSi, VK_NULL_HANDLE);
				vkDeviceWaitIdle(g_Device);
				ImGui_ImplVulkan_DestroyFontUploadObjects();

				s_FontReloadPending = false;
				s_PendingFontPath.clear();
				WL_INFO_TAG("APP", "Font atlas reloaded: {}", fontIo.FontDefault ? "custom" : "default");
			}

			{
				std::scoped_lock<std::mutex> lock(m_EventQueueMutex);

				// Process custom event queue
				while (m_EventQueue.size() > 0)
				{
					auto& func = m_EventQueue.front();
					func();
					m_EventQueue.pop();
				}
			}

			for (auto& layer : m_LayerStack)
				layer->OnUpdate(m_TimeStep);

			// 背景色跟随 UI Theme：窗口擦除/调整尺寸时露出的区域不能是系统默认黑色。
			SyncLiveResizeBackground();
			{
				const ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
				clear_color = ImVec4(bg.x, bg.y, bg.z, 1.0f);
			}

			// 自绘边框缩放：这里只计算本帧的目标窗口尺寸。真正的 SetWindowPos
			// 推迟到整帧 UI 已按目标尺寸构建完后，避免在 DWM 合成前留下空白期。
			int liveResizeDW = 0, liveResizeDH = 0;
			const bool liveResizeFrame = PrepareLiveResize(liveResizeDW, liveResizeDH);

			// Start the Dear ImGui frame
			ImGui_ImplVulkan_NewFrame();
			ImGui_ImplGlfw_NewFrame();
			if (liveResizeFrame)
			{
				// GLFW 此刻还看到旧窗口尺寸；UI 已经知道本帧将变成多大，
				// 先按目标尺寸布局并生成 draw data。
				io.DisplaySize.x += (float)liveResizeDW;
				io.DisplaySize.y += (float)liveResizeDH;
			}
			ImGui::NewFrame();

			if (m_Specification.UseDockspace)
			{
				// We are using the ImGuiWindowFlags_NoDocking flag to make the parent window not dockable into,
				// because it would be confusing to have two docking targets within each others.
				ImGuiWindowFlags window_flags = ImGuiWindowFlags_NoDocking;

				ImGuiViewport* viewport = ImGui::GetMainViewport();
				ImGui::SetNextWindowPos(viewport->Pos);
				ImGui::SetNextWindowSize(viewport->Size);
				ImGui::SetNextWindowViewport(viewport->ID);
				ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
				ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
				window_flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
				window_flags |= ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;
				if (!m_Specification.CustomTitlebar && m_MenubarCallback)
					window_flags |= ImGuiWindowFlags_MenuBar;

				const bool isMaximized = IsMaximized();

				ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, isMaximized ? ImVec2(6.0f, 6.0f) : ImVec2(1.0f, 1.0f));
				ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 3.0f);

				ImGui::PushStyleColor(ImGuiCol_MenuBarBg, ImVec4{ 0.0f, 0.0f, 0.0f, 0.0f });

				ImGui::Begin("DockSpaceWindow", nullptr, window_flags);
				ImGui::PopStyleColor(); // MenuBarBg
				ImGui::PopStyleVar(2);

				ImGui::PopStyleVar(2);

				{
					ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(50, 50, 50, 255));
					// Draw window border if the window is not maximized
					if (!isMaximized)
						UI::RenderWindowOuterBorders(ImGui::GetCurrentWindow());

					ImGui::PopStyleColor(); // ImGuiCol_Border
				}
				
				if (m_Specification.CustomTitlebar)
				{
					float titleBarHeight;
					UI_DrawTitlebar(titleBarHeight);
					ImGui::SetCursorPosY(titleBarHeight);

				}

				// Dockspace
				ImGuiIO& io = ImGui::GetIO();
				ImGuiStyle& style = ImGui::GetStyle();
				float minWinSizeX = style.WindowMinSize.x;
				style.WindowMinSize.x = 370.0f;
				{
					// 左侧固定栏占位：只把 dockspace 的内容区右移，
					// 标题栏/菜单栏仍然横跨整个窗口宽度。
					ImGuiID dockRoot = ImGui::GetID("MyDockspace");
					// 空 dock 节点默认用 ImGui 内置的深色 DockingEmptyBg，
					// 换成当前主题的窗口背景色，浅色主题下不会再出现整块深色空区。
					ImGui::PushStyleColor(ImGuiCol_DockingEmptyBg,
						ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
					ImGui::DockSpace(dockRoot);
					ImGui::PopStyleColor();

					// 只做一次：把侧栏切成主布局的左节点（此刻还没有窗口停靠，安全）
					static bool sidebarSplitDone = false;
					if (!sidebarSplitDone)
					{
						if (ImGuiDockNode *node = ImGui::DockBuilderGetNode(dockRoot))
						{
							// 只在根节点还是叶子（没有子节点）时切分，否则断言
							if (node->Windows.Size == 0 && !node->IsSplitNode())
							{
								// 左侧栏
								ImGuiID left = 0;
								ImGui::DockBuilderSplitNode(dockRoot, ImGuiDir_Left, 0.19f, &left, &dockRoot);
								if (left)
									ImGui::DockBuilderDockWindow("Sidebar", left);

								ImGui::DockBuilderFinish(dockRoot);
								sidebarSplitDone = true;
							}
						}
					}
				}
				style.WindowMinSize.x = minWinSizeX;

				if (!m_Specification.CustomTitlebar)
					UI_DrawMenubar();

				for (auto& layer : m_LayerStack)
					layer->OnUIRender();

				// PreEndDump: 主窗口 End 之前若栈里还有多余窗口，打印名字
				if (ImGuiContext *pc = ImGui::GetCurrentContext())
				{
					if (pc->CurrentWindowStack.Size > 2)
					{
						for (int n = 2; n < pc->CurrentWindowStack.Size; ++n)
						{
							ImGuiWindow *pw = pc->CurrentWindowStack[n].Window;
							WL_ERROR_TAG("APP", "PreEndDump: extra '{}' (depth {})",
							             (pw && pw->Name) ? pw->Name : "?", pc->CurrentWindowStack.Size);
						}
					}
				}

				ImGui::End();
			}
			else
			{
				// No dockspace - just render windows
				for (auto& layer : m_LayerStack)
					layer->OnUIRender();
			}

			// HostWindowSafeguard: 主窗口 Begin 没配对 End 时兜底关闭，
			// 否则 ImGui::Render() → EndFrame 会断言
			if (ImGuiContext *ctx = ImGui::GetCurrentContext())
			{
				if (ctx->CurrentWindowStack.Size > 1)
				{
					for (int n = 1; n < ctx->CurrentWindowStack.Size; ++n)
					{
						ImGuiWindow *uw = ctx->CurrentWindowStack[n].Window;
						WL_ERROR_TAG("APP", "HostWindowSafeguard: unclosed '{}' (depth {})",
						             (uw && uw->Name) ? uw->Name : "?", ctx->CurrentWindowStack.Size);
					}
					while (ctx->CurrentWindowStack.Size > 1)
						ImGui::End();
				}
			}

			Heartbeat("A: imgui_draw_done");

			// 实时缩放的收尾：UI 已经按目标尺寸构建完毕，现在把窗口改到新尺寸，
			// 重建对应 swapchain，随即提交同一帧 draw data。DWM 合成前的空白期
			// 只剩重建 + 提交，不再包含 OnUpdate 或整帧 UI 布局/绘制。
			SyncLiveResizeBackground();
			{
				const ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
				clear_color = ImVec4(bg.x, bg.y, bg.z, 1.0f);
			}
			// 先把 draw data 全部生成完；SetWindowPos 之后只剩 swapchain 重建与提交。
			ImGui::Render();
			ImDrawData* main_draw_data = ImGui::GetDrawData();
			ApplyPreparedLiveResize();
			{
				int fbW = 0, fbH = 0;
				glfwGetFramebufferSize(m_WindowHandle, &fbW, &fbH);
				if (fbW > 0 && fbH > 0 &&
					(fbW != g_MainWindowData.Width || fbH != g_MainWindowData.Height))
					g_SwapChainRebuild = true;
			}

			// Resize swap chain?
			if (g_SwapChainRebuild)
			{
				Heartbeat("R: swapchain_rebuild_begin");
				int width, height;
				glfwGetFramebufferSize(m_WindowHandle, &width, &height);
				if (width > 0 && height > 0)
				{
					// 等 GPU 真正空闲再销毁/重建，避免与在途提交竞态
					if (g_Device)
						vkDeviceWaitIdle(g_Device);
					Heartbeat("R: device_idle_ok");

					ImGui_ImplVulkan_SetMinImageCount(g_MinImageCount);
					ImGui_ImplVulkanH_CreateOrResizeWindow(g_Instance, g_PhysicalDevice, g_Device, &g_MainWindowData, g_QueueFamily, g_Allocator, width, height, g_MinImageCount);
					g_MainWindowData.FrameIndex = 0;

					// Clear allocated command buffers from here since entire pool is destroyed
					s_AllocatedCommandBuffers.clear();
					s_AllocatedCommandBuffers.resize(g_MainWindowData.ImageCount);

					g_SwapChainRebuild = false;
					Heartbeat("R: swapchain_rebuild_done");
				}
			}

			// Rendering
			const bool main_is_minimized = (main_draw_data->DisplaySize.x <= 0.0f || main_draw_data->DisplaySize.y <= 0.0f);
			wd->ClearValue.color.float32[0] = clear_color.x * clear_color.w;
			wd->ClearValue.color.float32[1] = clear_color.y * clear_color.w;
			wd->ClearValue.color.float32[2] = clear_color.z * clear_color.w;
			wd->ClearValue.color.float32[3] = clear_color.w;
			Heartbeat("B: before_FrameRender");
			if (!main_is_minimized)
				FrameRender(this, wd, main_draw_data);
			Heartbeat("C: after_FrameRender");

			// Update and Render additional Platform Windows
			if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
			{
				ImGui::UpdatePlatformWindows();
				ImGui::RenderPlatformWindowsDefault();
			}

			// Present Main Platform Window
			Heartbeat("D: before_present");
			if (!main_is_minimized)
			{
				FramePresent(wd);
				Heartbeat("E: after_present");
			}
			else
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}

			// 第一帧渲染+Present完成后才显示窗口 & 关闭启动画面
			if (!windowShown && !main_is_minimized)
			{
				glfwShowWindow(m_WindowHandle);
				Splash_Destroy();
				windowShown = true;
			}

			Heartbeat("--- frame end ---");

			float time = GetTime();
			m_FrameTime = time - m_LastFrameTime;
			m_TimeStep = glm::min<float>(m_FrameTime, 0.0333f);
			m_LastFrameTime = time;
		}

	}

	void Application::SetMenubarCallback(const std::function<void()>& menubarCallback)
	{
		if (!m_Specification.UseDockspace)
			WL_CORE_WARN_TAG("Application", "Application::SetMenubarCallback - ApplicationSpecification::UseDockspace is false to menubar will not be visible.");

		m_MenubarCallback = menubarCallback;
	}

	void Application::SetTitlebarIconsCallback(const std::function<bool()>& cb)
	{
		m_TitlebarIconsCallback = cb;
	}


	void Application::Close()
	{
		Splash_Destroy();
		m_Running = false;
	}

	bool Application::IsMaximized() const
	{
		return (bool)glfwGetWindowAttrib(m_WindowHandle, GLFW_MAXIMIZED);
	}

	float Application::GetTime()
	{
		return (float)glfwGetTime();
	}

	VkInstance Application::GetInstance()
	{
		return g_Instance;
	}

	VkPhysicalDevice Application::GetPhysicalDevice()
	{
		return g_PhysicalDevice;
	}

	VkDevice Application::GetDevice()
	{
		return g_Device;
	}

	namespace
	{
		float g_DockspaceLeftInset = 0.0f;
	}

	void Application::SetDockspaceLeftInset(float inset)
	{
		g_DockspaceLeftInset = inset < 0.0f ? 0.0f : inset;
	}

	void Application::PumpSplash()
	{
		Splash_Update();
	}

	void Application::SetSplashStatus(const char* status)
	{
		Splash_SetStatus(status);
	}

	void Application::SetSplashProgress(float progress, const char* status)
	{
		Splash_SetProgress(progress, status);
	}

	void Application::SetSplashTheme(unsigned bgTop, unsigned bgBottom,
		unsigned accent, unsigned text, unsigned muted)
	{
		Splash_SetTheme(bgTop, bgBottom, accent, text, muted);
	}

	bool Application::HasSplash()
	{
		return g_Splash != nullptr;
	}

	// ---- 字体图集重载 ----
	void Application::RequestFontReload(const char* path, float pixels)
	{
		s_PendingFontPath = (path && *path) ? path : std::string();
		s_PendingFontSize = pixels > 1.0f ? pixels : 18.0f;
		s_FontReloadPending = true;
	}

	bool Application::HasPendingFontReload()
	{
		return s_FontReloadPending;
	}


	float Application::GetDockspaceLeftInset()
	{
		return g_DockspaceLeftInset;
	}

	VkCommandBuffer Application::GetCommandBuffer(bool begin)	{
		ImGui_ImplVulkanH_Window* wd = &g_MainWindowData;

		// Use any command queue
		VkCommandPool command_pool = wd->Frames[wd->FrameIndex].CommandPool;

		VkCommandBufferAllocateInfo cmdBufAllocateInfo = {};
		cmdBufAllocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		cmdBufAllocateInfo.commandPool = command_pool;
		cmdBufAllocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		cmdBufAllocateInfo.commandBufferCount = 1;

		VkCommandBuffer& command_buffer = s_AllocatedCommandBuffers[wd->FrameIndex].emplace_back();
		auto err = vkAllocateCommandBuffers(g_Device, &cmdBufAllocateInfo, &command_buffer);

		VkCommandBufferBeginInfo begin_info = {};
		begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		begin_info.flags |= VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		err = vkBeginCommandBuffer(command_buffer, &begin_info);
		check_vk_result(err);

		return command_buffer;
	}

	void Application::FlushCommandBuffer(VkCommandBuffer commandBuffer)
	{
		const uint64_t DEFAULT_FENCE_TIMEOUT = 100000000000;

		VkSubmitInfo end_info = {};
		end_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		end_info.commandBufferCount = 1;
		end_info.pCommandBuffers = &commandBuffer;
		auto err = vkEndCommandBuffer(commandBuffer);
		check_vk_result(err);

		// Create fence to ensure that the command buffer has finished executing
		VkFenceCreateInfo fenceCreateInfo = {};
		fenceCreateInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
		fenceCreateInfo.flags = 0;
		VkFence fence;
		err = vkCreateFence(g_Device, &fenceCreateInfo, nullptr, &fence);
		check_vk_result(err);

		err = vkQueueSubmit(g_Queue, 1, &end_info, fence);
		check_vk_result(err);

		err = vkWaitForFences(g_Device, 1, &fence, VK_TRUE, DEFAULT_FENCE_TIMEOUT);
		check_vk_result(err);

		vkDestroyFence(g_Device, fence, nullptr);
	}


	void Application::SubmitResourceFree(std::function<void()>&& func)
	{
		s_ResourceFreeQueue[s_CurrentFrameIndex].emplace_back(func);
	}

	ImFont* Application::GetFont(const std::string& name)
	{
		if (!s_Fonts.contains(name))
			return nullptr;

		return s_Fonts.at(name);
	}

	ImGui_ImplVulkanH_Window* Application::GetMainWindowData()
	{
		return &g_MainWindowData;
	}

	VkCommandBuffer Application::GetActiveCommandBuffer()
	{
		return s_ActiveCommandBuffer;
	}

}
