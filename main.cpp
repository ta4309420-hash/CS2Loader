#include <windows.h>
#include <tlhelp32.h>
#include <string>
#include <iostream>

// Функция для поиска процесса по имени (например, steam.exe)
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

int main() {
    setlocale(LC_ALL, "Russian");
    std::wcout << L"=== CS2 LOADER ===\n";

    // 1. Проверяем, запущен ли Steam
    std::wcout << L"Проверка Steam...\n";
    if (IsProcessRunning(L"steam.exe")) {
        std::wcout << L"Steam уже запущен. Пропускаем.\n";
    } else {
        std::wcout << L"Steam не найден. Запускаем...\n";
        ShellExecuteW(NULL, L"open", L"C:\\Program Files (x86)\\Steam\\steam.exe", NULL, NULL, SW_SHOW);
        
        // Ждём 10 секунд, чтобы Steam успел загрузиться
        std::wcout << L"Ожидание загрузки Steam (10 сек)...\n";
        Sleep(10000); 
    }

    // 2. Запускаем CS2 через протокол Steam
    std::wcout << L"Запуск CS2...\n";
    ShellExecuteW(NULL, L"open", L"steam://rungameid/730", NULL, NULL, SW_SHOW);

    std::wcout << L"Готово! Нажми Enter для выхода.\n";
    std::cin.get();
    return 0;
}
