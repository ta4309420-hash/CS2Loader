#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <d3d11.h>
#include <tchar.h>
#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include <tlhelp32.h>
#include <string>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dwmapi.lib")

// --- Данные DirectX ---
static ID3D11Device*            g_pd3dDevice = nullptr;
static ID3D11DeviceContext*     g_pd3dDeviceContext = nullptr;
static IDXGISwapChain*          g_pSwapChain = nullptr;
static ID3D11RenderTargetView*  g_mainRenderTargetView = nullptr;
static bool                     g_SwapChainOccluded = false;
static UINT                     g_ResizeWidth = 0, g_ResizeHeight = 0;

// --- Прототипы ---
bool CreateDeviceD3D(HWND hWnd);
void CleanupDeviceD3D();
void CreateRenderTarget();
void CleanupRenderTarget();
LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// --- Логика ---
bool IsProcessRunning(const wchar_t* processName) {
    bool exists = false;
    PROCESSENTRY32W entry;
    entry.dwSize = sizeof(PROCESSENTRY32W);
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, NULL);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, processName) == 0) {
                exists = true;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return exists;
}

void LaunchCS2() {
    if (!IsProcessRunning(L"steam.exe")) {
        ShellExecuteW(NULL, L"open", L"C:\\Program Files (x86)\\Steam\\steam.exe", NULL, NULL, SW_SHOW);
        Sleep(5000);
    }
    ShellExecuteW(NULL, L"open", L"steam://rungameid/730", NULL, NULL, SW_SHOW);
}

// --- ИНЖЕКТОР ---
void InjectDLL() {
    const wchar_t* dllPath = L"CheatDLL.dll"; // Имя нашей DLL
    const wchar_t* procName = L"cs2.exe";

    // Ищем процесс
    DWORD pid = 0;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W pe; pe.dwSize = sizeof(pe);
    if (Process32FirstW(snapshot, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, procName) == 0) { pid = pe.th32ProcessID; break; }
        } while (Process32NextW(snapshot, &pe));
    }
    CloseHandle(snapshot);

    if (!pid) {
        MessageBoxW(NULL, L"CS2 не запущена! Запусти игру.", L"Ошибка", MB_ICONERROR);
        return;
    }

    // Открываем процесс
    HANDLE hProc = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!hProc) {
        MessageBoxW(NULL, L"Не удалось открыть процесс (запусти лаунчер от Администратора!).", L"Ошибка", MB_ICONERROR);
        return;
    }

    // Выделяем память под путь к DLL
    size_t size = (wcslen(dllPath) + 1) * sizeof(wchar_t);
    LPVOID remoteMem = VirtualAllocEx(hProc, NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    WriteProcessMemory(hProc, remoteMem, dllPath, size, NULL);

    // Запускаем LoadLibraryW в игре
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    LPTHREAD_START_ROUTINE loadLib = (LPTHREAD_START_ROUTINE)GetProcAddress(k32, "LoadLibraryW");
    HANDLE hThread = CreateRemoteThread(hProc, NULL, 0, loadLib, remoteMem, 0, NULL);
    
    if (hThread) {
        WaitForSingleObject(hThread, INFINITE);
        CloseHandle(hThread);
        MessageBoxW(NULL, L"Чит успешно внедрен! Нажми INSERT в игре.", L"Успех", MB_ICONINFORMATION);
    } else {
        MessageBoxW(NULL, L"Ошибка внедрения.", L"Ошибка", MB_ICONERROR);
    }
    
    VirtualFreeEx(hProc, remoteMem, 0, MEM_RELEASE);
    CloseHandle(hProc);
}

// Вспомогательная функция для красивых кнопок меню
void MenuButton(const char* label, int target_tab, int& current_tab) {
    bool is_active = (current_tab == target_tab);
    if (is_active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyle().Colors[ImGuiCol_Header]);
    
    if (ImGui::Button(label, ImVec2(180, 40))) {
        current_tab = target_tab;
    }
    
    if (is_active) ImGui::PopStyleColor();
}

// --- Точка входа (WinMain) ---
int APIENTRY WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    WNDCLASSEXW wc = { sizeof(wc), CS_CLASSDC, WndProc, 0L, 0L, GetModuleHandle(nullptr), nullptr, nullptr, nullptr, nullptr, L"SL-AI Launcher", nullptr };
    ::RegisterClassExW(&wc);
    HWND hwnd = ::CreateWindowW(wc.lpszClassName, L"SL-AI Launcher", WS_OVERLAPPEDWINDOW, 100, 100, 800, 500, nullptr, nullptr, wc.hInstance, nullptr);

    if (!CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
        ::UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return 1;
    }

    ::ShowWindow(hwnd, SW_SHOWDEFAULT);
    ::UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

    // Загрузка русского шрифта
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 18.0f, nullptr, io.Fonts->GetGlyphRangesCyrillic());

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0.0f;
    style.FrameRounding = 4.0f;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.08f, 0.08f, 0.10f, 1.0f);
    style.Colors[ImGuiCol_ChildBg] = ImVec4(0.12f, 0.12f, 0.15f, 1.0f);
    style.Colors[ImGuiCol_Button] = ImVec4(0.15f, 0.35f, 0.65f, 1.0f);
    style.Colors[ImGuiCol_Header] = ImVec4(0.15f, 0.35f, 0.65f, 1.0f);

    bool done = false;
    while (!done) {
        MSG msg;
        while (::PeekMessage(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            ::TranslateMessage(&msg);
            ::DispatchMessage(&msg);
            if (msg.message == WM_QUIT) done = true;
        }
        if (done) break;

        if (g_SwapChainOccluded && g_pSwapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) {
            ::Sleep(10);
            continue;
        }
        g_SwapChainOccluded = false;

        if (g_ResizeWidth != 0 && g_ResizeHeight != 0) {
            CleanupRenderTarget();
            g_pSwapChain->ResizeBuffers(0, g_ResizeWidth, g_ResizeHeight, DXGI_FORMAT_UNKNOWN, 0);
            g_ResizeWidth = g_ResizeHeight = 0;
            CreateRenderTarget();
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);

        // --- ЛЕВАЯ ПАНЕЛЬ ---
        ImGui::BeginChild("LeftPanel", ImVec2(200, 0), true);
        ImGui::TextColored(ImVec4(0.3f, 0.7f, 1.0f, 1.0f), "SL-AI LAUNCHER");
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();

        static int current_tab = 0;
        
        MenuButton("Главная", 0, current_tab);
        MenuButton("Читы", 1, current_tab);
        MenuButton("Настройки", 2, current_tab);
        MenuButton("О лаунчере", 3, current_tab);

        ImGui::EndChild();

        ImGui::SameLine();

        // --- ПРАВАЯ ПАНЕЛЬ ---
        ImGui::BeginChild("RightPanel", ImVec2(0, 0), true);
        
        if (current_tab == 0) {
            ImGui::TextColored(ImVec4(0.8f, 0.8f, 0.8f, 1.0f), "ГЛАВНАЯ");
            ImGui::Separator();
            ImGui::Spacing();
            
            ImGui::BeginChild("Banner", ImVec2(0, 150), true);
            ImGui::SetCursorPos(ImVec2(20, 50));
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.0f, 1.0f), "COUNTER-STRIKE 2");
            ImGui::SetCursorPos(ImVec2(20, 80));
            ImGui::Text("Play. Win. Enjoy.");
            ImGui::EndChild();

            ImGui::Spacing();
            
            if (IsProcessRunning(L"steam.exe")) ImGui::TextColored(ImVec4(0.2f, 0.8f, 0.2f, 1.0f), "Steam: RUNNING");
            else ImGui::TextColored(ImVec4(0.8f, 0.2f, 0.2f, 1.0f), "Steam: OFFLINE");
            
            if (IsProcessRunning(L"cs2.exe")) ImGui::TextColored(ImVec4(0.2f, 0.8f, 0.2f, 1.0f), "CS2: RUNNING");
            else ImGui::TextColored(ImVec4(0.8f, 0.2f, 0.2f, 1.0f), "CS2: OFFLINE");

            ImGui::Spacing(); ImGui::Spacing();
            
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.60f, 0.20f, 1.0f));
            if (ImGui::Button("ИГРАТЬ", ImVec2(200, 50))) LaunchCS2();
            ImGui::PopStyleColor();

            ImGui::SameLine();

            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.6f, 0.2f, 0.2f, 1.0f));
            if (ImGui::Button("ИНЖЕКТ ЧИТ", ImVec2(200, 50))) {
                InjectDLL(); // <--- ТУТ ВЫЗОВ ИНЖЕКТОРА
            }
            ImGui::PopStyleColor();
            
        } else if (current_tab == 1) {
            ImGui::TextColored(ImVec4(0.8f, 0.8f, 0.8f, 1.0f), "МЕНЮ ЧИТОВ (BETA)");
            ImGui::Separator();
            ImGui::Spacing();

            static bool wallhack = false;
            static bool aimbot = false;
            static float aim_smooth = 5.0f;

            ImGui::Checkbox("WallHack (ESP) [V]", &wallhack);
            ImGui::Checkbox("Aimbot [LMB]", &aimbot);
            ImGui::SliderFloat("Aimbot Smooth", &aim_smooth, 1.0f, 20.0f);

            ImGui::Spacing(); ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.8f, 0.8f, 0.2f, 1.0f), "Оффсеты обновлены: 05.12.2026");

        } else if (current_tab == 2) {
            ImGui::TextColored(ImVec4(0.8f, 0.8f, 0.8f, 1.0f), "НАСТРОЙКИ");
            ImGui::Separator();
            ImGui::Spacing();
            ImGui::Text("Путь к Steam:");
            static char steam_path[256] = "C:\\Program Files (x86)\\Steam\\steam.exe";
            ImGui::InputText("", steam_path, IM_ARRAYSIZE(steam_path));

        } else if (current_tab == 3) {
            ImGui::TextColored(ImVec4(0.8f, 0.8f, 0.8f, 1.0f), "О ЛАУНЧЕРЕ");
            ImGui::Separator();
            ImGui::Spacing();
            ImGui::Text("SL-AI Launcher v1.0");
            ImGui::Text("Создано: Proteus_1");
            ImGui::Text("Сборка: GitHub Actions");
        }

        ImGui::EndChild();
        ImGui::End();

        ImGui::Render();
        const float clear_color_with_alpha[4] = { 0.05f, 0.05f, 0.05f, 1.00f };
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clear_color_with_alpha);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        g_pSwapChain->Present(1, 0);
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDeviceD3D();
    ::DestroyWindow(hwnd);
    ::UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return 0;
}

// --- Реализация DirectX ---
bool CreateDeviceD3D(HWND hWnd) {
    DXGI_SWAP_CHAIN_DESC sd; ZeroMemory(&sd, sizeof(sd));
    sd.BufferCount = 2; sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60; sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd; sd.SampleDesc.Count = 1; sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE; sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    UINT createDeviceFlags = 0; D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevelArray[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0, };
    HRESULT res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createDeviceFlags, featureLevelArray, 2, D3D11_SDK_VERSION, &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    if (res == DXGI_ERROR_UNSUPPORTED) res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, createDeviceFlags, featureLevelArray, 2, D3D11_SDK_VERSION, &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    if (res != S_OK) return false;
    CreateRenderTarget(); return true;
}
void CleanupDeviceD3D() {
    CleanupRenderTarget();
    if (g_pSwapChain) { g_pSwapChain->Release(); g_pSwapChain = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice) { g_pd3dDevice->Release(); g_pd3dDevice = nullptr; }
}
void CreateRenderTarget() {
    ID3D11Texture2D* pBackBuffer; g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer));
    g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView);
    pBackBuffer->Release();
}
void CleanupRenderTarget() {
    if (g_mainRenderTargetView) { g_mainRenderTargetView->Release(); g_mainRenderTargetView = nullptr; }
}
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) return true;
    switch (msg) {
    case WM_SIZE: if (wParam == SIZE_MINIMIZED) return 0; g_ResizeWidth = (UINT)LOWORD(lParam); g_ResizeHeight = (UINT)HIWORD(lParam); return 0;
    case WM_SYSCOMMAND: if ((wParam & 0xfff0) == SC_KEYMENU) return 0; break;
    case WM_DESTROY: ::PostQuitMessage(0); return 0;
    }
    return ::DefWindowProcW(hWnd, msg, wParam, lParam);
}
