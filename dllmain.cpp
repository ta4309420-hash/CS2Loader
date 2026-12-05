#include <windows.h>

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        
        // Принудительно показываем окно при загрузке DLL
        MessageBoxW(NULL, L"DLL УСПЕШНО ЗАГРУЖЕНА В ПРОЦЕСС CS2!", L"ТЕСТ ИНЖЕКТА", MB_OK | MB_ICONINFORMATION);
    }
    return TRUE;
}
