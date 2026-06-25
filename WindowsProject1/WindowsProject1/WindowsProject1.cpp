#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include <winsock2.h>
#include <windows.h>
#include <shellapi.h> // Обязательно для работы с треем (Shell_NotifyIcon)
#include <process.h>
#include <string>
#include <vector>
#include <ws2tcpip.h>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "shell32.lib")
#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")


// Уникальный идентификатор нашей иконки в трее и ID для меню
#define WM_TRAYICON (WM_USER + 1)
#define ID_TRAY_EXIT 1001

SOCKET serverSocket = INVALID_SOCKET;
SOCKET clientSocket = INVALID_SOCKET;
bool isRunning = true;
NOTIFYICONDATAW nid = { 0 }; // Структура для иконки в трее

// Функция конвертации кириллицы (оставляем без изменений)
std::string Utf8ToAnsi(const std::string& utf8Str) {
    if (utf8Str.empty()) return "";

    // 1. Узнаем размер и переводим в широкие символы (Unicode)
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8Str.c_str(), -1, NULL, 0);
    wchar_t* wstr = new wchar_t[wlen];
    MultiByteToWideChar(CP_UTF8, 0, utf8Str.c_str(), -1, wstr, wlen);

    // 2. Узнаем размер и переводим из Unicode в ANSI
    int alen = WideCharToMultiByte(CP_ACP, 0, wstr, -1, NULL, 0, NULL, NULL);
    char* astr = new char[alen];
    WideCharToMultiByte(CP_ACP, 0, wstr, -1, astr, alen, NULL, NULL);

    std::string result(astr);

    // Очищаем выделенную память
    delete[] wstr;
    delete[] astr;

    return result;
}

// Автоматическое добавление программы в автозагрузку Windows через реестр
void SetAutoStart(bool enable) {
    HKEY hKey;
    const wchar_t* czStartName = L"RemoteControlServer";

    // Получаем полный путь к текущему запускаемому .exe файлу нашей программы
    wchar_t szExePath[MAX_PATH];
    GetModuleFileNameW(NULL, szExePath, MAX_PATH);

    // Открываем ветку реестра автозапуска для текущего пользователя
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        if (enable) {
            // Записываем путь к нашей программе в реестр
            RegSetValueExW(hKey, czStartName, 0, REG_SZ, (BYTE*)szExePath, (lstrlenW(szExePath) + 1) * sizeof(wchar_t));
        }
        else {
            // Удаляем из автозапуска
            RegDeleteValueW(hKey, czStartName);
        }
        RegCloseKey(hKey);
    }
}

#include <olectl.h> // Для работы с картинками

// Функция отправки массива байт обратно на телефон
int GetEncoderClsid(const WCHAR* format, CLSID* pClsid) {
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (size == 0) return -1;
    Gdiplus::ImageCodecInfo* pImageCodecInfo = (Gdiplus::ImageCodecInfo*)(malloc(size));
    if (pImageCodecInfo == NULL) return -1;
    Gdiplus::GetImageEncoders(num, size, pImageCodecInfo);
    for (UINT j = 0; j < num; ++j) {
        if (wcscmp(pImageCodecInfo[j].MimeType, format) == 0) {
            *pClsid = pImageCodecInfo[j].Clsid;
            free(pImageCodecInfo);
            return j;
        }
    }
    free(pImageCodecInfo);
    return -1;
}

// Функция захвата экрана и отправки его в формате BMP/JPEG (для простоты передаем BMP)
void SendScreenshot(SOCKET sock) {
    // Инициализируем GDI+
    Gdiplus::GdiplusStartupInput gdiplusStartupInput;
    ULONG_PTR gdiplusToken;
    Gdiplus::GdiplusStartup(&gdiplusToken, &gdiplusStartupInput, NULL);

    int screenWidth = GetSystemMetrics(SM_CXSCREEN);
    int screenHeight = GetSystemMetrics(SM_CYSCREEN);

    HDC hdcScreen = GetDC(NULL);
    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    HBITMAP hBitmap = CreateCompatibleBitmap(hdcScreen, screenWidth, screenHeight);
    HGDIOBJ hOld = SelectObject(hdcMem, hBitmap);

    // Копируем экран
    BitBlt(hdcMem, 0, 0, screenWidth, screenHeight, hdcScreen, 0, 0, SRCCOPY);

    // Конвертируем HBITMAP в объект GDI+ Bitmap
    Gdiplus::Bitmap* bitmap = Gdiplus::Bitmap::FromHBITMAP(hBitmap, NULL);

    // Создаем поток в памяти для сохранения JPEG
    IStream* pStream = NULL;
    CreateStreamOnHGlobal(NULL, TRUE, &pStream);

    CLSID clsid;
    GetEncoderClsid(L"image/jpeg", &clsid);

    // Сохраняем картинку в поток памяти как JPEG
    Gdiplus::EncoderParameters encoderParameters;
    encoderParameters.Count = 1;
    // ИСПРАВЛЕНО: используем встроенную константу Gdiplus::EncoderQuality
    encoderParameters.Parameter[0].Guid = Gdiplus::EncoderQuality;
    encoderParameters.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
    encoderParameters.Parameter[0].NumberOfValues = 1;
    ULONG quality = 60; // Качество сжатия от 0 до 100
    encoderParameters.Parameter[0].Value = &quality;

    // Сохраняем картинку в поток памяти с применением сжатия
    bitmap->Save(pStream, &clsid, &encoderParameters);

    // Узнаем размер получившегося JPEG файла
    STATSTG statstg;
    pStream->Stat(&statstg, STATFLAG_NONAME);
    int jpegSize = (int)statstg.cbSize.QuadPart;

    // Отправляем сначала размер картинки (4 байта)
    send(sock, (char*)&jpegSize, sizeof(jpegSize), 0);

    // Читаем байты из потока и отправляем в сокет
    HGLOBAL hGlobal = NULL;
    GetHGlobalFromStream(pStream, &hGlobal);
    char* pBuffer = (char*)GlobalLock(hGlobal);

    int bytesSent = 0;
    while (bytesSent < jpegSize) {
        int res = send(sock, pBuffer + bytesSent, jpegSize - bytesSent, 0);
        if (res <= 0) break;
        bytesSent += res;
    }

    // Очищаем память
    GlobalUnlock(hGlobal);
    pStream->Release();
    delete bitmap;
    SelectObject(hdcMem, hOld);
    DeleteObject(hBitmap);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);
    Gdiplus::GdiplusShutdown(gdiplusToken);
}


// Сетевой поток (оставляем без изменений)
void NetworkServerThread(void* pArguments) {
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) return;

    serverSocket = socket(AF_INET, SOCK_STREAM, 0);
    if (serverSocket == INVALID_SOCKET) { WSACleanup(); return; }

    sockaddr_in serverAddr;
    serverAddr.sin_family = AF_INET;
    serverAddr.sin_addr.s_addr = INADDR_ANY;
    serverAddr.sin_port = htons(8888);

    if (bind(serverSocket, (sockaddr*)&serverAddr, sizeof(serverAddr)) == SOCKET_ERROR) {
        closesocket(serverSocket); WSACleanup(); return;
    }

    if (listen(serverSocket, SOMAXCONN) == SOCKET_ERROR) {
        closesocket(serverSocket); WSACleanup(); return;
    }

    while (isRunning) {
        sockaddr_in clientAddr;
        int clientAddrSize = sizeof(clientAddr);
        clientSocket = accept(serverSocket, (sockaddr*)&clientAddr, &clientAddrSize);
        int flag = 1;
        setsockopt(clientSocket, IPPROTO_TCP, TCP_NODELAY, (char*)&flag, sizeof(int));

        if (clientSocket != INVALID_SOCKET) {
            char buffer[1024];
            while (isRunning) {
                ZeroMemory(&buffer, 1024);
                int bytesReceived = recv(clientSocket, buffer, 1024, 0);
                if (bytesReceived <= 0) break;

                std::string rawCommand(buffer, bytesReceived);
                std::string command = Utf8ToAnsi(rawCommand);

                if (command == "CLICK") {
                    mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
                    mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
                }
                else if (command == "RUN:Калькулятор") {
                    ShellExecuteA(NULL, "open", "calc.exe", NULL, NULL, SW_SHOWNORMAL);
                }
                else if (command == "OPEN_STEAM") {
                    ShellExecuteA(NULL, "open", "steam://open/main", NULL, NULL, SW_SHOWNORMAL);
                }
                else if (command == "POWER_OFF") {
                    system("shutdown /s /t 0");
                }
                else if (command == "GET_SCREEN") {
                    // Входим в цикл непрерывного стриминга
                    while (isRunning) {
                        // Вызываем функцию отправки скриншота.
                        // Но теперь нам важно знать, прошла ли отправка успешно!
                        SendScreenshot(clientSocket);

                        // ПРОВЕРКА СВЯЗИ: отправляем пустой проверочный байт (Heartbeat),
                        // чтобы мгновенно узнать, если телефон закрыл соединение
                        int testRes = send(clientSocket, "", 0, 0);
                        if (testRes == SOCKET_ERROR) {
                            // Если произошла ошибка — телефон отключился (нажал "Назад")
                            closesocket(clientSocket);
                            clientSocket = INVALID_SOCKET;
                            break; // Немедленно выходим из цикла стриминга!
                        }

                        Sleep(33);
                    }
                }
            }
            closesocket(clientSocket);
        }
    }
    closesocket(serverSocket);
    WSACleanup();
    _endthread();
}

// Обработчик событий окна и трея
LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE:
        // Включаем автозапуск при первом старте программы
        SetAutoStart(true);

        // Настройка иконки для трея
        nid.cbSize = sizeof(NOTIFYICONDATAW);
        nid.hWnd = hWnd;
        nid.uID = 1;
        nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        nid.uCallbackMessage = WM_TRAYICON;
        nid.hIcon = LoadIcon(NULL, IDI_APPLICATION); // Берем стандартную иконку Windows
        lstrcpyW(nid.szTip, L"Сервер управления ПК"); // Текст при наведении мыши

        // Добавляем иконку в системный трей
        Shell_NotifyIconW(NIM_ADD, &nid);

        _beginthread(NetworkServerThread, 0, NULL);
        break;

    case WM_TRAYICON:
        // Обработка кликов по иконке в трее
        if (lParam == WM_RBUTTONUP) { // Если кликнули правой кнопкой мыши — покажем меню
            HMENU hMenu = CreatePopupMenu();
            AppendMenuW(hMenu, MF_STRING, ID_TRAY_EXIT, L"Выход из сервера");

            POINT pt;
            GetCursorPos(&pt);
            SetForegroundWindow(hWnd);
            TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hWnd, NULL);
            DestroyMenu(hMenu);
        }
        else if (lParam == WM_LBUTTONDBLCLK) { // Если дважды кликнули левой кнопкой — покажем окно обратно
            ShowWindow(hWnd, SW_SHOW);
        }
        break;

    case WM_COMMAND:
        // Если в меню трея выбрали "Выход"
        if (LOWORD(wParam) == ID_TRAY_EXIT) {
            DestroyWindow(hWnd);
        }
        break;

    case WM_CLOSE:
        // При нажатии на крестик окна — не закрываем программу, а просто скрываем её в трей!
        ShowWindow(hWnd, SW_HIDE);
        break;

    case WM_DESTROY:
        isRunning = false;
        // Удаляем иконку из трея при закрытии
        Shell_NotifyIconW(NIM_DELETE, &nid);
        if (clientSocket != INVALID_SOCKET) closesocket(clientSocket);
        if (serverSocket != INVALID_SOCKET) closesocket(serverSocket);
        PostQuitMessage(0);
        break;

    default:
        return DefWindowProc(hWnd, message, wParam, lParam);
    }
    return 0;
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    WNDCLASSEXW wcex = { 0 };
    wcex.cbSize = sizeof(WNDCLASSEX);
    wcex.style = CS_HREDRAW | CS_VREDRAW;
    wcex.lpfnWndProc = WndProc;
    wcex.hInstance = hInstance;
    wcex.hCursor = LoadCursor(NULL, IDC_ARROW);
    wcex.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wcex.lpszClassName = L"RemoteServerClass";

    if (!RegisterClassExW(&wcex)) return 0;

    HWND hWnd = CreateWindowW(L"RemoteServerClass", L"Сервер Удаленного Управления", WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 420, 250, NULL, NULL, hInstance, NULL);

    if (!hWnd) return 0;

    // ВАЖНО: При старте запускаем окно СКРЫТЫМ (SW_HIDE вместо nCmdShow), чтобы оно сразу уходило в трей
    ShowWindow(hWnd, SW_HIDE);
    UpdateWindow(hWnd);

    MSG msg;
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return (int)msg.wParam;
}