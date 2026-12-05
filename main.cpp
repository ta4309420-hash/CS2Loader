void InjectDLL() {
    const wchar_t* dllPath = L"CheatDLL.dll";
    const wchar_t* procName = L"cs2.exe";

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
        MessageBoxW(NULL, L"Ошибка: Не удалось открыть процесс. Запусти лаунчер от Администратора!", L"Ошибка", MB_ICONERROR);
        return;
    }

    size_t size = (wcslen(dllPath) + 1) * sizeof(wchar_t);
    LPVOID remoteMem = VirtualAllocEx(hProc, NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    WriteProcessMemory(hProc, remoteMem, dllPath, size, NULL);

    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    LPTHREAD_START_ROUTINE loadLib = (LPTHREAD_START_ROUTINE)GetProcAddress(k32, "LoadLibraryW");
    HANDLE hThread = CreateRemoteThread(hProc, NULL, 0, loadLib, remoteMem, 0, NULL);
    
    if (hThread) {
        WaitForSingleObject(hThread, INFINITE);
        CloseHandle(hThread);
        MessageBoxW(NULL, L"Успех! DLL внедрена. Нажми INSERT в игре.", L"Инжект", MB_ICONINFORMATION);
    } else {
        MessageBoxW(NULL, L"Ошибка: CreateRemoteThread провалился.", L"Ошибка", MB_ICONERROR);
    }
    
    VirtualFreeEx(hProc, remoteMem, 0, MEM_RELEASE);
    CloseHandle(hProc);
}
