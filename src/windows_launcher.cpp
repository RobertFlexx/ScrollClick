// Start the normal console executable from a desktop shortcut without a console window.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string>

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
  wchar_t path[32768];
  DWORD length = GetModuleFileNameW(nullptr, path, sizeof(path) / sizeof(path[0]));
  if (length == 0 || length >= sizeof(path) / sizeof(path[0])) {
    MessageBoxW(nullptr, L"Cannot locate ScrollClick.", L"ScrollClick", MB_OK | MB_ICONERROR);
    return 1;
  }
  std::wstring executable(path, length);
  executable.resize(executable.find_last_of(L"\\/") + 1);
  executable += L"scrollclick.exe";
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(executable.c_str(), nullptr, nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
    MessageBoxW(nullptr, L"Cannot start ScrollClick. Reinstall the application.",
                L"ScrollClick", MB_OK | MB_ICONERROR);
    return 1;
  }
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return 0;
}
