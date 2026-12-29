#include "ui.h"
#include <dpapi.h>
#include <fstream>
#include <filesystem>
#pragma comment(lib,"crypt32.lib")
namespace client {
NOTIFYICONDATA tray{sizeof(tray)};
UINT trayRestart=RegisterWindowMessage(L"TaskbarCreated");
bool inTray=false,taskbarFallback=false;

INT_PTR CALLBACK tokenDialogProc(HWND dialog, UINT message, WPARAM wp, LPARAM) {
    constexpr int tokenField = 100;
    if (message == WM_INITDIALOG) {
        const auto control = [&](const wchar_t* type, const wchar_t* label, DWORD style,
                                 int id, int x, int y, int width, int height) {
            RECT r{x, y, x + width, y + height};
            MapDialogRect(dialog, &r);
            return CreateWindow(type, label, WS_CHILD | WS_VISIBLE | style,
                r.left, r.top, r.right - r.left, r.bottom - r.top, dialog,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandle(nullptr), nullptr);
        };
        SetWindowText(dialog, L"Регистрация устройства AntiTEST");
        control(L"STATIC", L"Введите одноразовый код от владельца.", 0, -1, 8, 8, 194, 12);
        const auto field = control(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL,
                                   tokenField, 8, 24, 194, 14);
        const auto ok = control(L"BUTTON", L"Запустить", WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, 94, 47, 52, 14);
        const auto cancel = control(L"BUTTON", L"Отмена", WS_TABSTOP, IDCANCEL, 150, 47, 52, 14);
        if (!field || !ok || !cancel) {
            EndDialog(dialog, -1);
            return TRUE;
        }
        SendMessage(dialog, DM_SETDEFID, IDOK, 0);
        SetFocus(field);
        return FALSE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(wp) == IDOK) {
        const auto field = GetDlgItem(dialog, tokenField);
        const auto length = GetWindowTextLength(field);
        if (length == 0) {
            MessageBeep(MB_ICONWARNING);
            SetFocus(field);
            return TRUE;
        }
        wstring value(length + 1, L'\0');
        value.resize(GetWindowText(field, value.data(), length + 1));
        if (value.empty() || value.find_first_of(L"\r\n") != wstring::npos) return TRUE;
        SetWindowText(field, L"");
        try {
            sessionToken = registerDevice(cfg, value);
        } catch (...) {
            MessageBoxW(dialog, L"Не удалось зарегистрировать устройство. Проверьте код и соединение.", L"AntiTEST", MB_ICONWARNING);
            return TRUE;
        }
        EndDialog(dialog, IDOK);
        return TRUE;
    }
    return FALSE;
}

constexpr wchar_t serviceUrl[] = L"https://aihelper.taildbc36c.ts.net";
wstring profileToken() {
    if (cfg.serverUrl != serviceUrl && cfg.serverUrl != L"https://aihelper.taildbc36c.ts.net:443" &&
        cfg.serverUrl != L"https://zvonkedrov.duckdns.org" && cfg.serverUrl != L"https://zvonkedrov.duckdns.org:443" &&
        cfg.serverUrl != L"https://zvonkedrov.duckdns.org:9443") return {};
    wchar_t dir[32768];
    auto n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, ARRAYSIZE(dir));
    if (!n || n >= ARRAYSIZE(dir)) return {};
    std::ifstream file(std::filesystem::path(dir)/L"AntiTEST"/L"client.dpapi",std::ios::binary);
    BYTE bytes[4096];
    if (!file || file.read(reinterpret_cast<char*>(bytes),sizeof(bytes)) || !file.eof()) return {};
    DATA_BLOB input{static_cast<DWORD>(file.gcount()),bytes}, plain{};
    DATA_BLOB entropy{static_cast<DWORD>(cfg.serverUrl.size()*sizeof(wchar_t)), reinterpret_cast<BYTE*>(cfg.serverUrl.data())};
    if (!CryptUnprotectData(&input,nullptr,&entropy,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&plain))
        return {};
    wstring result;
    if (plain.cbData % sizeof(wchar_t) == 0)
        result.assign(reinterpret_cast<wchar_t*>(plain.pbData), plain.cbData / sizeof(wchar_t));
    SecureZeroMemory(plain.pbData,plain.cbData);
    LocalFree(plain.pbData);
    return result;
}

void saveProfileToken() {
    wchar_t dir[32768];
    auto n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, ARRAYSIZE(dir));
    if (!n || n >= ARRAYSIZE(dir)) return;
    auto path = std::filesystem::path(dir)/L"AntiTEST";
    DATA_BLOB input{static_cast<DWORD>(sessionToken.size()*sizeof(wchar_t)), reinterpret_cast<BYTE*>(sessionToken.data())}, encrypted{};
    DATA_BLOB entropy{static_cast<DWORD>(cfg.serverUrl.size()*sizeof(wchar_t)), reinterpret_cast<BYTE*>(cfg.serverUrl.data())};
    if (!CryptProtectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &encrypted)) return;
    try {
        std::filesystem::create_directories(path);
        std::ofstream file(path/L"client.dpapi", std::ios::binary|std::ios::trunc);
        file.write(reinterpret_cast<char*>(encrypted.pbData), encrypted.cbData);
    } catch (...) { }
    LocalFree(encrypted.pbData);
}

bool authorizeNetworkMode() {
    if (cfg.mockMode || !sessionToken.empty()) return true;
    sessionToken=profileToken();
    if (!sessionToken.empty()) return true;
    alignas(DWORD) const struct {
        DLGTEMPLATE dialog;
        WORD menu, windowClass, title;
    } layout{{WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER, 0, 0, 0, 0, 210, 69}, 0, 0, 0};
    if (DialogBoxIndirectParam(GetModuleHandle(nullptr), &layout.dialog, mainWnd, tokenDialogProc, 0) != IDOK) return false;
    saveProfileToken();
    return true;
}

void openSettings(){
    pauseWork();
    Shell_NotifyIcon(NIM_DELETE,&tray);inTray=false;
    ShowWindow(mainWnd,SW_RESTORE);SetForegroundWindow(mainWnd);refresh();
    if(!cfg.mockMode){
        online=0;
        thread([s=cfg,h=mainWnd]{
            RoInitialize(RO_INIT_MULTITHREADED);
            online=health(s)?1:-1;PostMessage(h,WM_APP+2,0,0);
            RoUninitialize();
        }).detach();
    }
}
void start(){
    recording=false;
    if(!authorizeNetworkMode()) return;
    if(!bindKey()){
        warn(L"Сочетание занято или зарезервировано Windows. Выберите другое.");return;
    }
    try{saveSettings(cfg);}
    catch(...){pauseWork();warn(L"Не удалось сохранить config.json. Проверьте доступ к папке.");return;}
    if(!Shell_NotifyIcon(NIM_ADD,&tray)){
        taskbarFallback=true;ShowWindow(mainWnd,SW_MINIMIZE);return;
    }
    inTray=true;ShowWindow(mainWnd,SW_HIDE);
}
void resizeUi(int x,int y){
    RECT r{0,0,px(W),px(H)};
    AdjustWindowRectExForDpi(&r,GetWindowLong(mainWnd,GWL_STYLE),FALSE,0,dpi);
    SetWindowPos(mainWnd,nullptr,x,y,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
    if(fieldFont)DeleteObject(fieldFont);
    fieldFont=font(15,500);SendMessage(edit,WM_SETFONT,(WPARAM)fieldFont,TRUE);
}
LRESULT CALLBACK proc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==trayRestart&&inTray){if(!Shell_NotifyIcon(NIM_ADD,&tray))openSettings();return 0;}
    switch(msg){
    case WM_SIZE:
        if(taskbarFallback && wp==SIZE_RESTORED){taskbarFallback=false;pauseWork();refresh();}
        return 0;
    case WM_APP+2:refresh();return 0;
    case WM_APP+1:
        if(lp==WM_LBUTTONUP)openSettings();
        if(lp==WM_RBUTTONUP){
            POINT p;GetCursorPos(&p);
            int k=menu({L"Открыть настройки",enabled?L"Приостановить работу":L"Возобновить работу",L"Завершить программу"},p);
            if(k==0)openSettings();
            if(k==1){
                if(enabled)pauseWork();
                else if(!bindKey()){openSettings();warn(L"Сочетание занято. Выберите другое.");}
            }
            if(k==2)SendMessage(h,WM_CLOSE,0,0);
        }return 0;
    case WM_ERASEBKGND:return 1;
    case WM_PAINT:{
        PAINTSTRUCT ps;auto dc=BeginPaint(h,&ps);
        RECT r;GetClientRect(h,&r);
        auto mem=CreateCompatibleDC(dc);auto bm=CreateCompatibleBitmap(dc,r.right,r.bottom);
        auto old=SelectObject(mem,bm);paint(mem);BitBlt(dc,0,0,r.right,r.bottom,mem,0,0,SRCCOPY);
        SelectObject(mem,old);DeleteObject(bm);DeleteDC(mem);EndPaint(h,&ps);return 0;}
    case WM_DPICHANGED:{
        dpi=HIWORD(wp);auto r=(RECT*)lp;
        MONITORINFO mi{sizeof(mi)};
        if(GetMonitorInfo(MonitorFromRect(r,MONITOR_DEFAULTTONEAREST),&mi))
            dpi=min(dpi,int((mi.rcWork.bottom-mi.rcWork.top)*96/(H+48)));
        commit();resizeUi(r->left,r->top);refresh();return 0;}
    case WM_MOUSEMOVE:{
        int i=hit(GET_X_LPARAM(lp),GET_Y_LPARAM(lp));
        if(i!=hover){hover=i;refresh();}
        if(i>=0)SetCursor(LoadCursor(nullptr,IDC_HAND));return 0;}
    case WM_LBUTTONDOWN:{
        int i=hit(GET_X_LPARAM(lp),GET_Y_LPARAM(lp));
        SetFocus(h);recording=false;
        if(i==12)SendMessage(h,WM_CLOSE,0,0);
        else if(i==13)start();
        else if(i>=14)advanced=i==15;
        else if(i>=0)field(i);
        refresh();return 0;}
    case WM_COMMAND:if((HWND)lp==edit&&HIWORD(wp)==EN_KILLFOCUS)commit();return 0;
    case WM_SYSKEYDOWN:case WM_KEYDOWN:
        if(wp==VK_RETURN && !recording && GetFocus()!=edit){start();return 0;}
        if(recording){
            if(wp==VK_ESCAPE)recording=false;
            else if(!keyName((UINT)wp).empty()){
                UINT mod=(GetKeyState(VK_CONTROL)<0?MOD_CONTROL:0)|(GetKeyState(VK_MENU)<0?MOD_ALT:0)|(GetKeyState(VK_SHIFT)<0?MOD_SHIFT:0);
                if(!mod&&wp<VK_F1){warn(L"Для букв и цифр добавьте Ctrl, Alt или Shift.");return 0;}
                cfg.hotkey=combo((UINT)wp,mod);recording=false;
            }
            refresh();return 0;
        }break;
    case WM_SYSCHAR:return 0;
    case WM_HOTKEY:if(wp==1)press();return 0;
    case WM_TIMER:if(wp==1)tick();return 0;
    case WM_CLOSE:
        commit();
        if(!inTray)try{saveSettings(cfg);}catch(...){warn(L"Не удалось сохранить настройки.");}
        DestroyWindow(h);return 0;
    case WM_DESTROY:
        pauseWork();Shell_NotifyIcon(NIM_DELETE,&tray);DeleteObject(fieldFont);PostQuitMessage(0);return 0;
    }
    return DefWindowProc(h,msg,wp,lp);
}
void createUi(){
    WNDCLASS wc{};wc.hInstance=GetModuleHandle(nullptr);wc.lpfnWndProc=proc;
    wc.lpszClassName=L"AntiTEST.Settings";wc.hCursor=LoadCursor(nullptr,IDC_ARROW);
    wc.hIcon=LoadIcon(nullptr,IDI_APPLICATION);RegisterClass(&wc);
    mainWnd=CreateWindow(wc.lpszClassName,L"AntiTEST",WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN,
        CW_USEDEFAULT,CW_USEDEFAULT,440,550,nullptr,nullptr,wc.hInstance,nullptr);
    if(!mainWnd)throw wstring(L"Не удалось открыть настройки");
    BOOL dark=TRUE;DwmSetWindowAttribute(mainWnd,20,&dark,sizeof(dark));
    edit=CreateWindow(L"EDIT",L"",WS_CHILD|ES_NUMBER|ES_AUTOHSCROLL,0,0,0,0,mainWnd,nullptr,wc.hInstance,nullptr);
    SendMessage(edit,EM_SETLIMITTEXT,4,0);
    dpi=GetDpiForWindow(mainWnd);
    RECT work;SystemParametersInfo(SPI_GETWORKAREA,0,&work,0);
    dpi=min(dpi,int((work.bottom-work.top)*96/(H+48)));
    resizeUi(work.left+(work.right-work.left-px(W))/2,max(work.top,work.top+(work.bottom-work.top-px(H+40))/2));
    tray.hWnd=mainWnd;tray.uID=1;tray.uFlags=NIF_ICON|NIF_MESSAGE|NIF_TIP;
    tray.uCallbackMessage=WM_APP+1;tray.hIcon=wc.hIcon;wcscpy_s(tray.szTip,L"AntiTEST");
    openSettings();
}
}
#ifndef TEST_APP
int WINAPI wWinMain(HINSTANCE,HINSTANCE,LPWSTR,int){
    using namespace client;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    RoInitialize(RO_INIT_SINGLETHREADED);
    ULONG_PTR token;Gdiplus::GdiplusStartupInput input;
    Gdiplus::GdiplusStartup(&token,&input,nullptr);
    try{cfg=loadSettings();createUi();}
    catch(const wstring& e){if(!e.empty())warn(e);return 1;}
    catch(...){warn(L"Не удалось загрузить config.json");return 1;}
    MSG msg;
    while(GetMessage(&msg,nullptr,0,0)>0){
        if(msg.hwnd==edit&&msg.message==WM_KEYDOWN&&(msg.wParam==VK_RETURN||msg.wParam==VK_ESCAPE)){
            if(msg.wParam==VK_ESCAPE){editing=-1;ShowWindow(edit,SW_HIDE);}
            SetFocus(mainWnd);continue;
        }
        TranslateMessage(&msg);DispatchMessage(&msg);
    }
    ExitProcess(0);
}
#endif


