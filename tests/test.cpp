#define TEST_APP
#include "../src/main.cpp"
#include "../src/overlay.cpp"
#include <future>
#include <cstdio>
using namespace client;
wstring parseResponse(const wstring&,const wstring&);
wstring parseSolveResponse(DWORD,const string&,const wstring&);
void check(bool ok,const char* name){
    printf("%s %s\n",ok?"PASS":"FAIL",name);fflush(stdout);
    if(!ok)ExitProcess(2);
}
void pump(int ms){
    auto end=GetTickCount64()+ms;MSG m;
    do{
        while(PeekMessage(&m,nullptr,0,0,PM_REMOVE)){
            TranslateMessage(&m);DispatchMessage(&m);
        }
        Sleep(10);
    }while(GetTickCount64()<end);
}
void preview(const wchar_t* name){
    HDC dc=GetDC(mainWnd);auto mem=CreateCompatibleDC(dc);
    auto bm=CreateCompatibleBitmap(dc,px(W),px(H));auto old=SelectObject(mem,bm);
    paint(mem);SelectObject(mem,old);
    const CLSID png={0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
    {Gdiplus::Bitmap image(bm,nullptr);check(image.Save(name,&png,nullptr)==0,"UI preview");}
    DeleteObject(bm);DeleteDC(mem);ReleaseDC(mainWnd,dc);
}
void trigger(){SendMessage(mainWnd,WM_HOTKEY,1,0);}
bool liveFixture=false;
void drawFixture(HDC dc){
    if(liveFixture){
        Gdiplus::Graphics graphics(dc);
        graphics.Clear(Gdiplus::Color::White);
        Gdiplus::Bitmap image(L"tests/equation.png");
        Gdiplus::Rect bounds;
        graphics.GetVisibleClipBounds(&bounds);
        const int width=min(1920,bounds.Width);
        const int height=width*220/960;
        graphics.DrawImage(&image,(bounds.Width-width)/2,(bounds.Height-height)/2,width,height);
        return;
    }
    PatBlt(dc,0,0,4096,4096,BLACKNESS);paint(dc);
}
int main(int argc, char** argv){
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    RoInitialize(RO_INIT_SINGLETHREADED);
    ULONG_PTR token;Gdiplus::GdiplusStartupInput input;
    Gdiplus::GdiplusStartup(&token,&input,nullptr);
    try{
        check(Settings{}.mockMode && Settings{}.serverUrl.empty(), "offline defaults");
        cfg=Settings{};cfg.mockMode=true;cfg.responseMode=L"check";cfg.fontSize=19;saveSettings(cfg);
        check(loadSettings().fontSize==19&&loadSettings().responseMode==L"check","config roundtrip");
        cfg.fontSize=4;cfg.displaySeconds=1;cfg.backgroundOpacity=0;cfg.autoColors=false;
        saveSettings(cfg);
        auto low=loadSettings();
        check(low.fontSize==4&&low.displaySeconds==1&&low.backgroundOpacity==0&&!low.autoColors,"minimum settings");
        check(useDarkInk(RGB(245,245,240))&&!useDarkInk(RGB(20,25,30)),"automatic contrast");
        check(inkAlpha(0)>0&&inkAlpha(.05)<inkAlpha(.55)&&inkAlpha(1)==255,"text opacity");
        cfg=Settings{};cfg.mockMode=true;saveSettings(cfg);
        createUi();pump(200);check(IsWindowVisible(mainWnd),"settings window");
        printf("DPI %d monitors %zu\n",dpi,monitors().size());
        preview(L"docs/main.png");advanced=true;preview(L"docs/display.png");advanced=false;
        if(argc==2 && string(argv[1])=="--alongside"){
            cfg.hotkey=L"Ctrl+Shift+F8";
            check(bindKey(),"register test combination");
            check(!RegisterHotKey(nullptr,102,MOD_CONTROL|MOD_SHIFT,VK_F8),"hotkey conflict");
        }else{
            check(bindKey(),"register default");
            check(!RegisterHotKey(nullptr,102,MOD_CONTROL|MOD_ALT,'Q'),"hotkey conflict");
        }
        pauseWork();cfg.hotkey=L"Ctrl+Shift+F8";
        check(bindKey(),"register changed");pauseWork();
        auto mon=MonitorFromWindow(mainWnd,MONITOR_DEFAULTTOPRIMARY);
        auto png=capture(mon);
        unsigned w=0,h=0;for(int i=0;i<4;i++){w=w*256+png[i+16];h=h*256+png[i+20];}
        printf("PNG %ux%u %zu bytes\n",w,h,png.size());
        MONITORINFO mi{sizeof(mi)};GetMonitorInfo(mon,&mi);
        check(w==mi.rcMonitor.right-mi.rcMonitor.left&&h==mi.rcMonitor.bottom-mi.rcMonitor.top,"synthetic PNG at monitor dimensions");
        vector<future<wstring>> replies;
        for(int i=0;i<7;i++)replies.push_back(async(launch::async,[&,i]{
            Settings s;s.mockMode=true;s.scenario=i;atomic_bool stop{false};
            try{return solve(s,png,stop);}catch(const wstring& e){return L"!"+e;}
        }));
        check(parseResponse(LR"({"status":"success","request_id":"a","processing_time_ms":3,"tasks":[{"number":1,"solution":"√4","answer":"2"}]})",L"a")==L"1. √4\n2","API success");
        check(parseResponse(LR"({"status":"success","request_id":"a","processing_time_ms":3,"tasks":[{"number":1,"solution":"√4","answer":" Ответ: 2"},{"number":2,"solution":"","answer":"Answer: Ответ: 3"}]})",L"a")==L"1. √4\n2\n\n2. 3","API answer prefixes");
        for(auto raw:{L"",L"{",LR"({"status":"error","request_id":"a","error_code":"X","message":"Ошибка"})",LR"({"status":"success","request_id":"a","processing_time_ms":1,"tasks":[]})",LR"({"status":"success","request_id":"b"})"}){
            bool failed=false;try{parseResponse(raw,L"a");}catch(const wstring&){failed=true;}check(failed,"API rejection");
        }
        const auto errorPrefix = L"Ошибка сервера: " + wstring(299, L'x') + L"\U0001F600";
        const auto longError = LR"({"status":"error","request_id":"a","error_code":"X","message":")"
            + wstring(299, L'x') + L"\U0001F600y\"}";
        bool trimmed = false;
        try { parseResponse(longError, L"a"); }
        catch (const wstring& error) { trimmed = error == errorPrefix; }
        check(trimmed, "API error Unicode truncation");
        const auto solveError = [](DWORD status, const string& body, const wstring& id) {
            try { parseSolveResponse(status, body, id); }
            catch (const wstring& error) { return error; }
            return wstring{};
        };
        const string apiError = R"({"status":"error","request_id":"a","error_code":"busy","message":"Retry in 30 seconds."})";
        const auto expectedError = L"Ошибка сервера: Retry in 30 seconds.";
        check(solveError(429,apiError,L"a")==expectedError&&solveError(503,apiError,L"a")==expectedError,
              "HTTP 429 and 503 use matching API errors");
        const auto fallback429 = L"Gemini ограничил число запросов (429). Повторите попытку позже.";
        const auto fallback503 = L"Сервер занят или временно недоступен (503). Повторите попытку позже.";
        check(solveError(429,apiError,L"b")==fallback429&&solveError(503,"<html>Proxy error</html>",L"a")==fallback503,
              "HTTP error fallback for mismatched ID and HTML");
        check(solveError(429,"\xff",L"a")==fallback429&&
              solveError(503,R"({"status":"success","request_id":"a","processing_time_ms":1,"tasks":[{"number":1,"solution":"","answer":"5"}]})",L"a")==fallback503,
              "HTTP error fallback for invalid UTF-8 and successful JSON");
        cfg.displaySeconds=5;printf("starting tray\n");fflush(stdout);start();pump(150);
        printf("tray %d fallback %d\n",inTray,taskbarFallback);
        check(enabled&&(inTray||taskbarFallback),"background mode");
        trigger();auto previous=job;trigger();check(job==previous&&job,"debounce");
        pump(650);check(state==State::Processing&&!IsWindowVisible(overlayHandle()),"processing without overlay");
        trigger();check(previous->cancel&&state==State::Idle&&!IsWindowVisible(overlayHandle()),"cancel");
        pump(400);trigger();
        for(int i=0;i<70&&state==State::Processing;i++)pump(100);
        check(state==State::Showing&&IsWindowVisible(overlayHandle()),"mock result");
        trigger();check(state==State::Idle&&!IsWindowVisible(overlayHandle()),"dismiss result");
        vector<wstring> texts;
        for(int i=0;i<7;i++){
            texts.push_back(replies[i].get());
            check(!texts.back().empty()&&(texts.back()[0]==L'!')==(i>=5),"mock scenario");
            if(i<5)check(texts.back().find(L"Ответ:")==wstring::npos,"mock answer without prefix");
        }
        check(texts[4].find(L"α²")!=wstring::npos,"math symbols");
        openSettings();pump(100);
        cfg.position=L"top-left";cfg.pageIntervalSeconds=1;
        SetWindowPos(mainWnd,HWND_TOPMOST,mi.rcWork.left,mi.rcWork.top,0,0,SWP_NOSIZE);
        pump(100);auto focus=GetForegroundWindow();
        showOverlay(mon,cfg,texts[4],false);pump(150);
        check(pageColor!=CLR_INVALID,"sample background under overlay");
        check(focus==GetForegroundWindow()&&GetFocus()!=overlayHandle(),"no activation");
        RECT r;GetWindowRect(overlayHandle(),&r);
        auto under=WindowFromPoint({(r.left+r.right)/2,r.bottom-10});
        check(under==mainWnd||IsChild(mainWnd,under),"hit test passes to settings");
        showOverlay(mon,cfg,texts[3],false);pump(150);
        check(IsWindowVisible(overlayHandle()),"long response");
        check(pages.size()>1&&pageIndex==0,"pagination");
        pump(1200);check(pageIndex==1,"page timer");hideOverlay();
        cfg.pageIntervalSeconds=12;cfg.scenario=5;start();trigger();
        for(int i=0;i<70&&state==State::Processing;i++)pump(100);
        check(state==State::Error,"error state");
        trigger();check(state==State::Idle,"dismiss error");
        pump(400);cfg.scenario=1;cfg.displaySeconds=1;cfg.fontSize=4;trigger();
        for(int i=0;i<70&&state==State::Processing;i++)pump(100);
        check(state==State::Showing,"second response");pump(1200);
        check(state==State::Idle&&!IsWindowVisible(overlayHandle()),"auto hide");
        openSettings();cfg=Settings{};cfg.mockMode=true;
        if(argc==2 && string(argv[1])=="--live-fixture"){
            liveFixture=true;
            cfg.mockMode=false;cfg.serverUrl=serviceUrl;
            check(health(cfg),"WinHTTP health");
            check(!profileToken().empty() || !tokenFromEnvironment().empty(),"client credential available");
            start();pump(500);trigger();
            auto liveJob=job;
            saveSettings(Settings{});
            for(int i=0;i<620&&state==State::Processing;i++)pump(100);
            if(state==State::Error && liveJob && liveJob->done){
                for(auto code:{L"400",L"401",L"403",L"413",L"429",L"502",L"503",L"504",L"не найдены",L"ожидания",L"JSON"})
                    if(liveJob->text.find(code)!=wstring::npos)printf("API error category %ls\n",code);
            }
            check(liveJob && state==State::Showing && IsWindowVisible(overlayHandle()),"live fixture overlay");
            check(liveJob->text.find(L"5")!=wstring::npos,"live fixture answer");
            pauseWork();cfg=Settings{};cfg.mockMode=true;saveSettings(cfg);
        }
        SendMessage(mainWnd,WM_CLOSE,0,0);
        check(!IsWindow(mainWnd)&&!enabled,"shutdown");
    }catch(const wstring& e){printf("ERROR %d, first %04x len %zu\n",GetLastError(),int(e[0]),e.size());return 2;}
    return 0;
}




