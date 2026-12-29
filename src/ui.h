#pragma once
#include "controller.h"
#include <shellapi.h>
#include <commdlg.h>
#include <windowsx.h>
namespace client {
int dpi=96,hover=-1,editing=-1;
bool advanced=false,recording=false;
HWND edit;
HFONT fieldFont;
constexpr int W=448,H=552;
int px(int n){return MulDiv(n,dpi,96);}
const vector<wstring> modes{L"short",L"answers",L"detailed",L"check"},
 modeNames{L"Краткое решение",L"Только ответы",L"По шагам",L"Проверка решения"},
 positions{L"bottom-right",L"bottom-left",L"top-right",L"top-left"},
 corners{L"Справа внизу",L"Слева внизу",L"Справа вверху",L"Слева вверху"},
 scenarios{L"Математика",L"Физика",L"Несколько вопросов",L"Длинное решение",L"Греческие символы",L"Ошибка сервера",L"Тайм-аут"};
int indexOf(const vector<wstring>& v,const wstring& x){
    auto i=find(v.begin(),v.end(),x);return i==v.end()?0:int(i-v.begin());
}
wstring value(int i){
    switch(i){
    case 0:return recording?L"Нажмите клавиши…":cfg.hotkey;
    case 1:return modeNames[indexOf(modes,cfg.responseMode)];
    case 2:return cfg.mockMode?scenarios[cfg.scenario]:cfg.language==L"ru"?L"Русский":L"Английский";
    case 3:return cfg.captureMonitor==L"active"?L"Активное окно":cfg.captureMonitor.substr(min<size_t>(4,cfg.captureMonitor.size()));
    case 4:return to_wstring(cfg.fontSize)+L" DIP";
    case 5:return corners[indexOf(positions,cfg.position)];
    case 6:return to_wstring(int(cfg.backgroundOpacity*100+.5))+L" %";
    case 7:return cfg.displaySeconds?to_wstring(cfg.displaySeconds)+L" с":L"Не скрывать";
    case 8:return cfg.autoColors?L"Авто по фону":cfg.fontColor;
    case 9:return to_wstring(cfg.maxWidth)+L" DIP";
    default:return to_wstring(cfg.pageIntervalSeconds)+L" с";
    }
}
const COLORREF bg=RGB(22,24,29),fg=RGB(242,244,248),muted=RGB(168,175,189),accent=RGB(150,221,202);
void box(HDC dc,int x,int y,int w,int h,COLORREF c){
    HBRUSH b=CreateSolidBrush(c);auto old=SelectObject(dc,b);
    auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
    RoundRect(dc,px(x),px(y),px(x+w),px(y+h),px(14),px(14));
    SelectObject(dc,pen);SelectObject(dc,old);DeleteObject(b);
}
HFONT font(int size,int weight){
    return CreateFont(-px(size),0,0,0,weight,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
}
void label(HDC dc,int x,int y,int w,int h,const wstring& s,COLORREF c,int size=14,int weight=400,UINT align=DT_LEFT){
    auto f=font(size,weight);auto old=SelectObject(dc,f);
    RECT r{px(x),px(y),px(x+w),px(y+h)};
    SetTextColor(dc,c);DrawText(dc,s.c_str(),-1,&r,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS|align);
    SelectObject(dc,old);DeleteObject(f);
}
int top(int i){return 139+(advanced?i-4:i)*46;}
void paint(HDC dc){
    SetBkMode(dc,TRANSPARENT);
    RECT r;GetClientRect(mainWnd,&r);
    auto b=CreateSolidBrush(bg);FillRect(dc,&r,b);DeleteObject(b);
    label(dc,24,16,190,38,L"AntiTEST",fg,26,650);
    label(dc,212,16,212,38,cfg.mockMode?L"●  Тестовый режим":online==1?L"●  Сервер доступен":online==0?L"Проверка связи…":L"●  Нет связи",cfg.mockMode||online>=0?accent:RGB(255,154,140),14,600,DT_RIGHT);
    label(dc,25,54,402,23,cfg.mockMode?L"Снимки обрабатываются локально":L"Снимок выбранного экрана будет отправлен на сервер",muted,13);
    box(dc,24,88,400,38,RGB(34,37,44));
    for(int k=0;k<2;k++){
        if(k==int(advanced))box(dc,27+k*197,91,197,32,RGB(58,63,74));
        label(dc,27+k*197,91,197,32,k?L"Вид ответа":L"Основные",k==int(advanced)?fg:muted,14,600,DT_CENTER);
    }
    const wchar_t* names[]={L"Горячая клавиша",L"Режим решения",cfg.mockMode?L"Тестовый сценарий":L"Язык ответа",L"Монитор",L"Размер текста",L"Расположение",L"Непрозрачность",L"Показывать, с",L"Цвет текста",L"Ширина, DIP",L"Смена страниц, с"};
    for(int i=advanced?4:0;i<(advanced?11:4);i++){
        int y=top(i);
        label(dc,25,y,173,36,names[i],fg);
        box(dc,201,y,223,36,hover==i?RGB(56,61,72):RGB(38,42,50));
        label(dc,214,y,185,36,value(i),i==0&&recording?accent:fg,14,500);
        if(i==1||i==2||i==3||i==5||i==8)label(dc,397,y,23,34,L"⌄",muted,16);
    }
    if(!advanced){
        box(dc,24,343,400,106,RGB(30,34,40));
        label(dc,40,354,360,26,L"Управление одной комбинацией",accent,14,600);
        label(dc,40,384,365,22,L"Первое нажатие делает снимок экрана.",fg,13);
        label(dc,40,406,365,22,L"Повторное отменяет запрос или скрывает ответ.",fg,13);
    }else label(dc,25,459,400,21,L"4–24 DIP · 0–100 % · 1–180 с, 0 — не скрывать",muted,13);
    box(dc,24,490,118,42,hover==12?RGB(60,64,76):RGB(42,46,54));
    label(dc,24,490,118,42,L"Выход",fg,15,600,DT_CENTER);
    box(dc,154,490,270,42,hover==13?RGB(179,235,219):accent);
    label(dc,154,490,270,42,L"Запустить",bg,15,650,DT_CENTER);
}
int hit(int x,int y){
    x=MulDiv(x,96,dpi);y=MulDiv(y,96,dpi);
    if(x<24||x>424)return -1;
    if(y>=88&&y<=126)return x<224?14:15;
    if(y>=490&&y<=532)return x<145?12:13;
    for(int i=advanced?4:0;i<(advanced?11:4);i++)
        if(y>=top(i)&&y<top(i)+36)return i;
    return -1;
}
void refresh(){InvalidateRect(mainWnd,nullptr,FALSE);}
void warn(const wstring& s){MessageBox(mainWnd,s.c_str(),L"AntiTEST",MB_ICONWARNING);}
int menu(const vector<wstring>& names,POINT pt,int selected=-1){
    HMENU m=CreatePopupMenu();
    for(size_t i=0;i<names.size();i++)AppendMenu(m,i==selected?MF_CHECKED:0,i+1,names[i].c_str());
    SetForegroundWindow(mainWnd);
    int n=TrackPopupMenu(m,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,mainWnd,nullptr);
    DestroyMenu(m);PostMessage(mainWnd,WM_NULL,0,0);return n-1;
}
void commit(){
    if(editing<0)return;
    int i=editing;editing=-1;
    wchar_t t[16]{};GetWindowText(edit,t,16);ShowWindow(edit,SW_HIDE);
    int n=*t?_wtoi(t):-1;
    if(i==4&&n>=4&&n<=24)cfg.fontSize=n;
    else if(i==6&&n>=0&&n<=100)cfg.backgroundOpacity=n/100.;
    else if(i==7&&n>=0&&n<=180)cfg.displaySeconds=n;
    else if(i==9&&n>=120&&n<=1600)cfg.maxWidth=n;
    else if(i==10&&n>=1&&n<=180)cfg.pageIntervalSeconds=n;
    else warn(i==4?L"Допустимо от 8 до 24 DIP":i==6?L"Введите от 0 до 100 %":i==7?L"Введите 0 или от 5 до 180 секунд":i==9?L"Введите от 120 до 1600 DIP":L"Введите от 1 до 180 секунд");
    refresh();
}
void field(int i){
    POINT pt{px(201),px(top(i)+36)};ClientToScreen(mainWnd,&pt);
    int n;
    if(i==0){recording=true;SetFocus(mainWnd);}
    else if(i==1){n=menu(modeNames,pt,indexOf(modes,cfg.responseMode));if(n>=0)cfg.responseMode=modes[n];}
    else if(i==2&&cfg.mockMode){n=menu(scenarios,pt,cfg.scenario);if(n>=0)cfg.scenario=n;}
    else if(i==2){n=menu({L"Русский",L"Английский"},pt);if(n>=0)cfg.language=n?L"en":L"ru";}
    else if(i==3){
        vector<wstring> names{L"Активное окно"};auto list=monitors();
        for(auto& m:list)names.push_back(m.first.substr(4));
        n=menu(names,pt);if(n>=0)cfg.captureMonitor=n?list[n-1].first:L"active";
    }else if(i==5){n=menu(corners,pt,indexOf(positions,cfg.position));if(n>=0)cfg.position=positions[n];}
    else if(i==8){
        n=menu({L"Авто по фону",L"Вручную · "+cfg.fontColor,L"Выбрать цвет текста…"},pt,cfg.autoColors?0:1);
        if(n!=2){
            if(n>=0)cfg.autoColors=n==0;
            refresh();return;
        }
        static COLORREF colors[16]{};
        CHOOSECOLOR c{sizeof(c)};c.hwndOwner=mainWnd;c.lpCustColors=colors;c.Flags=CC_RGBINIT|CC_FULLOPEN;
        auto rgb=wcstoul(cfg.fontColor.c_str()+1,nullptr,16);
        c.rgbResult=RGB(rgb>>16,rgb>>8,rgb);
        if(ChooseColor(&c)){
            cfg.autoColors=false;
            wchar_t t[10];swprintf_s(t,L"#%02X%02X%02X",GetRValue(c.rgbResult),GetGValue(c.rgbResult),GetBValue(c.rgbResult));cfg.fontColor=t;
        }
    }else{
        editing=i;SetWindowText(edit,to_wstring(i==7?cfg.displaySeconds:_wtoi(value(i).c_str())).c_str());
        SetWindowPos(edit,HWND_TOP,px(210),px(top(i)+7),px(200),px(24),SWP_SHOWWINDOW);
        SetFocus(edit);SendMessage(edit,EM_SETSEL,0,-1);
    }
    refresh();
}
}

