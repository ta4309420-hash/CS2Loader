#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <d3d11.h>
#include <tchar.h>
#include <tlhelp32.h>
#include <string>
#include <fstream>
#include <vector>
#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dwmapi.lib")

static ID3D11Device*            g_pd3dDevice = nullptr;
static ID3D11DeviceContext*     g_pd3dDeviceContext = nullptr;
static IDXGISwapChain*          g_pSwapChain = nullptr;
static ID3D11RenderTargetView*  g_mainRenderTargetView = nullptr;
static bool                     g_SwapChainOccluded = false;
static UINT                     g_ResizeWidth = 0, g_ResizeHeight = 0;

bool CreateDeviceD3D(HWND hWnd);
void CleanupDeviceD3D();
void CreateRenderTarget();
void CleanupRenderTarget();
LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

bool IsProcessRunning(const wchar_t* processName) {
    bool exists = false;
    PROCESSENTRY32W entry; entry.dwSize = sizeof(PROCESSENTRY32W);
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, NULL);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, processName) == 0) { exists = true; break; }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return exists;
}

// --- Manual Map Инжектор (ИСПРАВЛЕН) ---
bool ManualMap(HANDLE hProc, const char* dllPath) {
    std::ifstream file(dllPath, std::ios::binary | std::ios::ate);
    if (file.fail()) return false;
    auto fileSize = file.tellg();
    if (fileSize < 0x1000) return false;
    BYTE* pSrcData = new BYTE[(UINT_PTR)fileSize];
    if (!pSrcData) return false;
    file.seekg(0, std::ios::beg);
    file.read((char*)pSrcData, fileSize);
    file.close();

    auto pDosHeader = (IMAGE_DOS_HEADER*)pSrcData;
    auto pNTHeaders = (IMAGE_NT_HEADERS*)(pSrcData + pDosHeader->e_lfanew);
    auto pOptionalHeader = &pNTHeaders->OptionalHeader;

    LPVOID pTargetBase = VirtualAllocEx(hProc, NULL, pOptionalHeader->SizeOfImage, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!pTargetBase) { delete[] pSrcData; return false; }

    BYTE* pLocalData = new BYTE[pOptionalHeader->SizeOfImage];
    memcpy(pLocalData, pSrcData, pOptionalHeader->SizeOfHeaders);

    for (WORD i = 0; i < pNTHeaders->FileHeader.NumberOfSections; i++) {
        auto pSectionHeader = (IMAGE_SECTION_HEADER*)(pSrcData + pDosHeader->e_lfanew + sizeof(IMAGE_NT_HEADERS) + (i * sizeof(IMAGE_SECTION_HEADER)));
        memcpy(pLocalData + pSectionHeader->VirtualAddress, pSrcData + pSectionHeader->PointerToRawData, pSectionHeader->SizeOfRawData);
    }
    WriteProcessMemory(hProc, pTargetBase, pLocalData, pOptionalHeader->SizeOfImage, NULL);

    uintptr_t delta = (uintptr_t)pTargetBase - pOptionalHeader->ImageBase;

    // Fix relocations
    if (pOptionalHeader->DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC].Size > 0) {
        auto pRelocDir = (IMAGE_BASE_RELOCATION*)(pLocalData + pOptionalHeader->DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC].VirtualAddress);
        while (pRelocDir->VirtualAddress) {
            WORD* pRelativeInfo = (WORD*)(pRelocDir + 1);
            for (UINT i = 0; i < (pRelocDir->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / 2; i++) {
                if (pRelativeInfo[i] >> 12 == IMAGE_REL_BASED_HIGHLOW) {
                    *(DWORD*)(pLocalData + pRelocDir->VirtualAddress + (pRelativeInfo[i] & 0xFFF)) += (DWORD)delta;
                }
            }
            pRelocDir = (IMAGE_BASE_RELOCATION*)((BYTE*)pRelocDir + pRelocDir->SizeOfBlock);
        }
    }

    // Resolve Imports (ИСПРАВЛЕНО ЗДЕСЬ)
    if (pOptionalHeader->DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].Size > 0) {
        auto pImportDesc = (IMAGE_IMPORT_DESCRIPTOR*)(pLocalData + pOptionalHeader->DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
        while (pImportDesc->Name) {
            char* szMod = (char*)(pLocalData + pImportDesc->Name);
            HMODULE hMod = LoadLibraryA(szMod);
            auto pThunkRef = (IMAGE_THUNK_DATA*)(pLocalData + pImportDesc->OriginalFirstThunk);
            auto pFuncRef = (IMAGE_THUNK_DATA*)(pLocalData + pImportDesc->FirstThunk);
            if (!pThunkRef) pThunkRef = pFuncRef;
            
            // Проверка на валидность указателя (u1.Function != 0)
            for (; pThunkRef->u1.Function; ++pThunkRef, ++pFuncRef) {
                if (IMAGE_SNAP_BY_ORDINAL(pThunkRef->u1.Ordinal)) {
                    pFuncRef->u1.Function = (uintptr_t)GetProcAddress(hMod, (LPCSTR)IMAGE_ORDINAL(pThunkRef->u1.Ordinal));
                } else {
                    auto pImport = (IMAGE_IMPORT_BY_NAME*)(pLocalData + pThunkRef->u1.AddressOfData);
                    pFuncRef->u1.Function = (uintptr_t)GetProcAddress(hMod, (LPCSTR)pImport->Name);
                }
            }
            pImportDesc++;
        }
    }

    WriteProcessMemory(hProc, pTargetBase, pLocalData, pOptionalHeader->SizeOfImage, NULL);

    auto pEntryPoint = (LPTHREAD_START_ROUTINE)((uintptr_t)pTargetBase + pOptionalHeader->AddressOfEntryPoint);
    HANDLE hThread = CreateRemoteThread(hProc, NULL, 0, pEntryPoint, pTargetBase, 0, NULL);

    if (hThread) {
        WaitForSingleObject(hThread, INFINITE);
        CloseHandle(hThread);
    }

    delete[] pLocalData;
    delete[] pSrcData;
    return hThread != NULL;
}

void InjectDLL() {
    const wchar_t* procName = L"cs2.exe";
    const char* dllPath = "CheatDLL.dll";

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
        MessageBoxW(NULL, L"Ошибка: CS2.exe не найден!", L"Ошибка", MB_ICONERROR);
        return;
    }

    HANDLE hProc = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!hProc) {
        MessageBoxW(NULL, L"Ошибка: Запусти лаунчер от Администратора!", L"Ошибка", MB_ICONERROR);
        return;
    }

    if (ManualMap(hProc, dllPath)) {
        MessageBoxW(NULL, L"Успех! Чит внедрен. Нажми INSERT в игре.", L"Инжект", MB_ICONINFORMATION);
    } else {
        MessageBoxW(NULL, L"Ошибка: Manual Map провалился.", L"Ошибка", MB_ICONERROR);
    }
    
    CloseHandle(hProc);
}

void LaunchCS2(HWND hwnd) {
    if (!IsProcessRunning(L"steam.exe")) {
        ShellExecuteW(NULL, L"open", L"C:\\Program Files (x86)\\Steam\\steam.exe", NULL, NULL, SW_SHOW);
        Sleep(5000);
    }
    ShellExecuteW(NULL, L"open", L"steam://rungameid/730", NULL, NULL, SW_SHOW);
    
    ShowWindow(hwnd, SW_MINIMIZE);
    while (!IsProcessRunning(L"cs2.exe")) Sleep(1000);
    Sleep(5000);
    InjectDLL();
}

void MenuButton(const char* label, int target_tab, int& current_tab) {
    bool is_active = (current_tab == target_tab);
    if (is_active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyle().Colors[ImGuiCol_Header]);
    if (ImGui::Button(label, ImVec2(180, 40))) current_tab = target_tab;
    if (is_active) ImGui::PopStyleColor();
}

int APIENTRY WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    WNDCLASSEXW wc = { sizeof(wc), CS_CLASSDC, WndProc, 0L, 0L, GetModuleHandle(nullptr), nullptr, nullptr, nullptr, nullptr, L"SL-AI Launcher", nullptr };
    ::RegisterClassExW(&wc);
    HWND hwnd = ::CreateWindowW(wc.lpszClassName, L"SL-AI Launcher", WS_OVERLAPPEDWINDOW, 100, 100, 800, 500, nullptr, nullptr, wc.hInstance, nullptr);
    if (!CreateDeviceD3D(hwnd)) { CleanupDeviceD3D(); ::UnregisterClassW(wc.lpszClassName, wc.hInstance); return 1; }
    ::ShowWindow(hwnd, SW_SHOWDEFAULT); ::UpdateWindow(hwnd);

    IMGUI_CHECKVERSION(); ImGui::CreateContext(); ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(hwnd); ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 18.0f, nullptr, io.Fonts->GetGlyphRangesCyrillic());

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0.0f; style.FrameRounding = 4.0f;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.08f, 0.08f, 0.10f, 1.0f);
    style.Colors[ImGuiCol_ChildBg] = ImVec4(0.12f, 0.12f, 0.15f, 1.0f);
    style.Colors[ImGuiCol_Button] = ImVec4(0.15f, 0.35f, 0.65f, 1.0f);
    style.Colors[ImGuiCol_Header] = ImVec4(0.15f, 0.35f, 0.65f, 1.0f);

    bool done = false;
    while (!done) {
        MSG msg;
        while (::PeekMessage(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            ::TranslateMessage(&msg); ::DispatchMessage(&msg);
            if (msg.message == WM_QUIT) done = true;
        }
        if (done) break;
        if (g_SwapChainOccluded && g_pSwapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) { ::Sleep(10); continue; }
        g_SwapChainOccluded = false;
        if (g_ResizeWidth != 0 && g_ResizeHeight != 0) {
            CleanupRenderTarget(); g_pSwapChain->ResizeBuffers(0, g_ResizeWidth, g_ResizeHeight, DXGI_FORMAT_UNKNOWN, 0);
            g_ResizeWidth = g_ResizeHeight = 0; CreateRenderTarget();
        }
        ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame(); ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);

        ImGui::BeginChild("LeftPanel", ImVec2(200, 0), true);
        ImGui::TextColored(ImVec4(0.3f, 0.7f, 1.0f, 1.0f), "SL-AI LAUNCHER");
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
        static int current_tab = 0;
        MenuButton("Главная", 0, current_tab);
        MenuButton("Настройки", 1, current_tab);
        MenuButton("О лаунчере", 2, current_tab);
        ImGui::EndChild();
        ImGui::SameLine();

        ImGui::BeginChild("RightPanel", ImVec2(0, 0), true);
        if (current_tab == 0) {
            ImGui::TextColored(ImVec4(0.8f, 0.8f, 0.8f, 1.0f), "ГЛАВНАЯ"); ImGui::Separator(); ImGui::Spacing();
            ImGui::BeginChild("Banner", ImVec2(0, 150), true);
            ImGui::SetCursorPos(ImVec2(20, 50)); ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.0f, 1.0f), "COUNTER-STRIKE 2");
            ImGui::SetCursorPos(ImVec2(20, 80)); ImGui::Text("Play. Win. Enjoy.");
            ImGui::EndChild();
            ImGui::Spacing();
            if (IsProcessRunning(L"steam.exe")) ImGui::TextColored(ImVec4(0.2f, 0.8f, 0.2f, 1.0f), "Steam: RUNNING");
            else ImGui::TextColored(ImVec4(0.8f, 0.2f, 0.2f, 1.0f), "Steam: OFFLINE");
            if (IsProcessRunning(L"cs2.exe")) ImGui::TextColored(ImVec4(0.2f, 0.8f, 0.2f, 1.0f), "CS2: RUNNING");
            else ImGui::TextColored(ImVec4(0.8f, 0.2f, 0.2f, 1.0f), "CS2: OFFLINE");
            ImGui::Spacing(); ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.60f, 0.20f, 1.0f));
            if (ImGui::Button("ИГРАТЬ", ImVec2(200, 50))) LaunchCS2(hwnd);
            ImGui::PopStyleColor();
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.8f, 0.8f, 0.2f, 1.0f), "Меню читов: INSERT");
        } else if (current_tab == 1) {
            ImGui::TextColored(ImVec4(0.8f, 0.8f, 0.8f, 1.0f), "НАСТРОЙКИ"); ImGui::Separator(); ImGui::Spacing();
            ImGui::Text("Настройки лаунчера...");
        } else if (current_tab == 2) {
            ImGui::TextColored(ImVec4(0.8f, 0.8f, 0.8f, 1.0f), "О ЛАУНЧЕРЕ"); ImGui::Separator(); ImGui::Spacing();
            ImGui::Text("SL-AI Launcher v2.0 (Manual Map)");
        }
        ImGui::EndChild(); ImGui::End();
        ImGui::Render();
        const float clear_color_with_alpha[4] = { 0.05f, 0.05f, 0.05f, 1.00f };
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clear_color_with_alpha);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_pSwapChain->Present(1, 0);
    }
    ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext();
    CleanupDeviceD3D(); ::DestroyWindow(hwnd); ::UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return 0;
}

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
    g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView); pBackBuffer->Release();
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
