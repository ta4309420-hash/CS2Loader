#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include <tlhelp32.h>
#include <string>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dwmapi.lib")

namespace Offsets {
    constexpr uintptr_t dwLocalPlayerPawn = 0x255EAB8;
    constexpr uintptr_t dwEntityList      = 0x27145B0;
    constexpr uintptr_t dwViewMatrix      = 0x25643D0;
    constexpr uintptr_t m_iHealth         = 0x344;
    constexpr uintptr_t m_iTeamNum        = 0x3C8;
    constexpr uintptr_t m_vOldOrigin      = 0x13B0;
    constexpr uintptr_t m_pGameSceneNode  = 0x328;
    constexpr uintptr_t m_modelState      = 0x1A0;
    constexpr uintptr_t m_bDormant        = 0xED;
}

struct Vector3 { float x, y, z; };
struct Vector2 { float x, y; };
struct Matrix4x4 { float m[4][4]; };

HANDLE g_hProcess = nullptr;
uintptr_t g_clientBase = 0;
bool g_showMenu = false;
bool g_espEnabled = true;
bool g_wallhackKey = false;

HWND g_hwnd = nullptr;
ID3D11Device* g_pd3dDevice = nullptr;
ID3D11DeviceContext* g_pd3dDeviceContext = nullptr;
ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;
WNDPROC oWndProc = nullptr;
bool g_imguiInit = false;

typedef HRESULT(__stdcall* Present_t)(IDXGISwapChain*, UINT, UINT);
Present_t oPresent = nullptr;

// Объявления функций
LRESULT CALLBACK HkWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
HRESULT __stdcall hkPresent(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags);
void InitImGui(IDXGISwapChain* pSwapChain);
void RenderESP(HWND hwnd);
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

template<typename T> T Read(uintptr_t addr) {
    T val{}; ReadProcessMemory(g_hProcess, (LPCVOID)addr, &val, sizeof(T), nullptr); return val;
}

bool WorldToScreen(const Vector3& pos, Vector2& screen, const Matrix4x4& matrix, int width, int height) {
    float w = matrix.m[3][0] * pos.x + matrix.m[3][1] * pos.y + matrix.m[3][2] * pos.z + matrix.m[3][3];
    if (w < 0.01f) return false;
    float x = matrix.m[0][0] * pos.x + matrix.m[0][1] * pos.y + matrix.m[0][2] * pos.z + matrix.m[0][3];
    float y = matrix.m[1][0] * pos.x + matrix.m[1][1] * pos.y + matrix.m[1][2] * pos.z + matrix.m[1][3];
    screen.x = (width / 2.0f) * (1.0f + x / w);
    screen.y = (height / 2.0f) * (1.0f - y / w);
    return true;
}

HRESULT __stdcall hkPresent(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags) {
    if (!g_imguiInit) InitImGui(pSwapChain);

    static bool key_pressed = false;
    bool insert_pressed = (GetAsyncKeyState(VK_INSERT) & 0x8000) != 0;
    bool ctrl_pressed = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    
    if (insert_pressed && ctrl_pressed) {
        if (!key_pressed) { g_showMenu = !g_showMenu; key_pressed = true; }
    } else {
        key_pressed = false;
    }

    g_wallhackKey = (GetAsyncKeyState('V') & 0x8000) != 0;

    ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame(); ImGui::NewFrame();

    if (g_showMenu) {
        ImGui::Begin("SL-AI Cheat Menu", &g_showMenu);
        ImGui::TextColored(ImVec4(0.3f, 0.7f, 1.0f, 1.0f), "SL-AI INTERNAL");
        ImGui::Separator(); ImGui::Spacing();
        ImGui::Checkbox("Enable ESP (Hold V)", &g_espEnabled);
        ImGui::TextColored(ImVec4(0.8f, 0.8f, 0.2f, 1.0f), "Menu: Ctrl + INSERT");
        ImGui::End();
    }

    if (g_espEnabled && g_wallhackKey) RenderESP(g_hwnd);

    ImGui::Render();
    g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

    return oPresent(pSwapChain, SyncInterval, Flags);
}

void InitImGui(IDXGISwapChain* pSwapChain) {
    if (SUCCEEDED(pSwapChain->GetDevice(__uuidof(ID3D11Device), (void**)&g_pd3dDevice))) {
        g_pd3dDevice->GetImmediateContext(&g_pd3dDeviceContext);
        DXGI_SWAP_CHAIN_DESC desc; pSwapChain->GetDesc(&desc); g_hwnd = desc.OutputWindow;

        ID3D11Texture2D* backBuffer; pSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&backBuffer);
        g_pd3dDevice->CreateRenderTargetView(backBuffer, nullptr, &g_mainRenderTargetView); backBuffer->Release();

        IMGUI_CHECKVERSION(); ImGui::CreateContext(); ImGui::StyleColorsDark();
        ImGui_ImplWin32_Init(g_hwnd); ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

        ImGuiIO& io = ImGui::GetIO();
        io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 16.0f, nullptr, io.Fonts->GetGlyphRangesCyrillic());

        oWndProc = (WNDPROC)SetWindowLongPtr(g_hwnd, GWLP_WNDPROC, (LONG_PTR)HkWndProc);
        g_imguiInit = true;
    }
}

void RenderESP(HWND hwnd) {
    if (!g_hProcess || !g_clientBase) return;
    RECT rect; GetClientRect(hwnd, &rect);
    int width = rect.right - rect.left; int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) return;

    Matrix4x4 viewMatrix = Read<Matrix4x4>(g_clientBase + Offsets::dwViewMatrix);
    uintptr_t local = Read<uintptr_t>(g_clientBase + Offsets::dwLocalPlayerPawn);
    if (!local) return;
    int myTeam = Read<int>(local + Offsets::m_iTeamNum);
    uintptr_t list = Read<uintptr_t>(g_clientBase + Offsets::dwEntityList);
    if (!list) return;

    ImDrawList* draw = ImGui::GetBackgroundDrawList();

    for (int i = 1; i <= 64; i++) {
        uintptr_t entry = Read<uintptr_t>(list + 0x8 * (i >> 9) + 0x10);
        if (!entry) continue;
        uintptr_t ent = Read<uintptr_t>(entry + 0x78 * (i & 0x1FF));
        if (!ent || ent == local) continue;
        if (Read<bool>(ent + Offsets::m_bDormant)) continue;
        if (Read<int>(ent + Offsets::m_iHealth) <= 0) continue;
        if (Read<int>(ent + Offsets::m_iTeamNum) == myTeam) continue;

        uintptr_t scene = Read<uintptr_t>(ent + Offsets::m_pGameSceneNode);
        uintptr_t bones = Read<uintptr_t>(scene + Offsets::m_modelState + 0x80);
        Vector3 head = Read<Vector3>(bones + 6 * 32);

        Vector2 screenHead;
        if (WorldToScreen(head, screenHead, viewMatrix, width, height)) {
            draw->AddRect(ImVec2(screenHead.x - 20, screenHead.y - 20), ImVec2(screenHead.x + 20, screenHead.y + 20), IM_COL32(255, 0, 0, 255), 0.0f, 0, 2.0f);
            draw->AddText(ImVec2(screenHead.x - 20, screenHead.y - 40), IM_COL32(255, 255, 255, 255), "ENEMY");
        }
    }
}

LRESULT CALLBACK HkWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) return true;
    return CallWindowProc(oWndProc, hWnd, msg, wParam, lParam);
}

// ИСПРАВЛЕНО: Добавлены широкие версии функций (W)
void HookPresent() {
    WNDCLASSEXW wc = { sizeof(WNDCLASSEXW), CS_CLASSDC, DefWindowProcW, 0L, 0L, GetModuleHandleW(NULL), NULL, NULL, NULL, NULL, L"DX", NULL };
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"DX", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, wc.hInstance, NULL);

    DXGI_SWAP_CHAIN_DESC sd; ZeroMemory(&sd, sizeof(sd));
    sd.BufferCount = 1; sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1; sd.Windowed = TRUE;
    
    IDXGISwapChain* swapChain = nullptr; ID3D11Device* device = nullptr; ID3D11DeviceContext* context = nullptr;
    D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &sd, &swapChain, &device, NULL, &context);

    void** vtable = *(void***)swapChain;
    oPresent = (Present_t)vtable[8];

    DWORD oldProtect; VirtualProtect(&vtable[8], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldProtect);
    vtable[8] = (void*)hkPresent;
    VirtualProtect(&vtable[8], sizeof(void*), oldProtect, &oldProtect);

    swapChain->Release(); device->Release(); context->Release();
    DestroyWindow(hwnd); UnregisterClassW(wc.lpszClassName, wc.hInstance);
}

DWORD WINAPI MainThread(LPVOID lpReserved) {
    while (!GetModuleHandleW(L"client.dll")) Sleep(100);
    g_hProcess = GetCurrentProcess();
    g_clientBase = (uintptr_t)GetModuleHandleW(L"client.dll");
    HookPresent();
    while (true) { Sleep(10); }
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        CreateThread(nullptr, 0, MainThread, nullptr, 0, nullptr);
    }
    return TRUE;
}
