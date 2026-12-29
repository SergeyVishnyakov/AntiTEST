#pragma once
#include <memory>
#include <thread>
#include <roapi.h>
#include "capture.h"
using namespace std;
namespace client {
Settings cfg;
wstring sessionToken;
HWND mainWnd;
enum class State { Idle, Processing, Showing, Error };
State state=State::Idle;
struct Job {
    atomic_bool cancel{false}, done{false};
    bool error=false;
    wstring text;
    HMONITOR monitor{};
    ULONGLONG start=GetTickCount64();
};
shared_ptr<Job> job;
bool enabled=false;
atomic_int online{0};
ULONGLONG lastPress=0,expires=0;
vector<pair<wstring,HMONITOR>> monitors(){
    vector<pair<wstring,HMONITOR>> out;
    EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR h,HDC,LPRECT,LPARAM p)->BOOL{
        MONITORINFOEX info{}; info.cbSize=sizeof(info);
        if(GetMonitorInfo(h,&info)) reinterpret_cast<vector<pair<wstring,HMONITOR>>*>(p)->emplace_back(info.szDevice,h);
        return TRUE;
    },(LPARAM)&out);
    return out;
}
wstring keyName(UINT vk){
    if((vk>=65&&vk<=90)||(vk>=48&&vk<=57)) return wstring(1,(wchar_t)vk);
    if(vk>=VK_F1&&vk<=VK_F12) return L"F"+to_wstring(vk-VK_F1+1);
    return L"";
}
wstring combo(UINT vk,UINT mod){
    return wstring(mod&MOD_CONTROL?L"Ctrl+":L"")+(mod&MOD_ALT?L"Alt+":L"")+(mod&MOD_SHIFT?L"Shift+":L"")+keyName(vk);
}
bool bindKey(){
    for(UINT k=48;k<=VK_F12;k++) if(!keyName(k).empty())
        for(UINT m=0;m<8;m++) if(combo(k,m)==cfg.hotkey)
            return enabled=RegisterHotKey(mainWnd,1,m|MOD_NOREPEAT,k)!=0;
    return false;
}
void reset(){
    if(job) job->cancel=true;
    job.reset(); hideOverlay(); state=State::Idle;
    expires=0; KillTimer(mainWnd,1);
}
void pauseWork(){
    if(enabled) UnregisterHotKey(mainWnd,1);
    enabled=false; reset();
}
void press(){
    auto now=GetTickCount64();
    if(!enabled || now-lastPress<320) return;
    lastPress=now;
    if(state!=State::Idle){reset();return;}
    hideOverlay();
    job=make_shared<Job>();
    auto j=job;
    if(cfg.captureMonitor==L"active") j->monitor=MonitorFromWindow(GetForegroundWindow(),MONITOR_DEFAULTTOPRIMARY);
    else for(auto& m:monitors()) if(m.first==cfg.captureMonitor) j->monitor=m.second;
    state=State::Processing;
    SetTimer(mainWnd,1,50,nullptr);
    if(!j->monitor){
        j->monitor=MonitorFromWindow(mainWnd,MONITOR_DEFAULTTOPRIMARY);
        j->error=true;j->text=L"Монитор отключён. Выберите другой в настройках.";j->done=true;return;
    }
    thread([j,s=cfg,token=sessionToken]{
        auto hr=RoInitialize(RO_INIT_MULTITHREADED);
        try{
            auto png=capture(j->monitor);
            if(!j->cancel) j->text=solve(s,png,j->cancel,token);
        }catch(const wstring& e){j->error=true;j->text=e;}
        catch(...){j->error=true;j->text=L"Ошибка обработки запроса";}
        if(SUCCEEDED(hr)) RoUninitialize();
        j->done=true;
    }).detach();
}
void tick(){
    auto now=GetTickCount64();
    if(state!=State::Processing){
        if(expires && now>=expires) reset();
        return;
    }
    auto j=job;
    bool done=j->done;
    if(!done && now-j->start<cfg.requestTimeoutSeconds*1000ULL) return;
    if(!done) j->cancel=true;
    state=(!done||j->error)?State::Error:State::Showing;
    showOverlay(j->monitor,cfg,done?j->text:L"Превышено время ожидания",false);
    job.reset();
    if(cfg.displaySeconds) expires=now+cfg.displaySeconds*1000ULL;
    else KillTimer(mainWnd,1);
}
}
