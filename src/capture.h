#pragma once
#include "common.h"
#include <gdiplus.h>
#include <dwmapi.h>
#include <wrl/client.h>
#include <algorithm>

inline std::vector<unsigned char> capture(HMONITOR monitor) {
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfo(monitor,&mi)) throw std::wstring(L"Монитор отключён");
    auto r=mi.rcMonitor;
    int width=r.right-r.left,height=r.bottom-r.top;
    DwmFlush();
    HDC screen=GetDC(nullptr);
    HDC dc=CreateCompatibleDC(screen);
    HBITMAP bitmap=CreateCompatibleBitmap(screen,width,height);
    auto old=SelectObject(dc,bitmap);
#ifdef TEST_APP
    extern void drawFixture(HDC);
    bool ok=bitmap&&old;
    if(ok)drawFixture(dc);
#else
    bool ok=bitmap && old && BitBlt(dc,0,0,width,height,screen,r.left,r.top,SRCCOPY|CAPTUREBLT);
#endif  
    SelectObject(dc,old);
    DeleteDC(dc);
    ReleaseDC(nullptr,screen);
    std::unique_ptr<std::remove_pointer_t<HBITMAP>,decltype(&DeleteObject)> guard(bitmap,DeleteObject);
    if(!ok) throw std::wstring(L"Не удалось получить изображение экрана");
    Gdiplus::Bitmap image(bitmap,nullptr);
    // Lossless PNG, preserve native pixels even for small subscripts.
    const CLSID png={0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
    Microsoft::WRL::ComPtr<IStream> stream;
    if(FAILED(CreateStreamOnHGlobal(nullptr,TRUE,&stream)) ||
       image.Save(stream.Get(),&png,nullptr)!=Gdiplus::Ok)
        throw std::wstring(L"Ошибка кодирования PNG");
    STATSTG stat{};
    if(FAILED(stream->Stat(&stat,STATFLAG_NONAME)) || stat.cbSize.HighPart)
        throw std::wstring(L"Ошибка размера PNG");
    std::vector<unsigned char> data(stat.cbSize.LowPart);
    LARGE_INTEGER start{};
    ULONG n=0;
    stream->Seek(start,STREAM_SEEK_SET,nullptr);
    if(FAILED(stream->Read(data.data(),(ULONG)data.size(),&n)) || n!=data.size())
        throw std::wstring(L"Ошибка чтения PNG");
    return data;
}


