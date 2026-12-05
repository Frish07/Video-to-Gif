#include "media.hpp"
#include <mfapi.h>
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <memory>
#include <thread>

using namespace loopcut;
namespace {
constexpr COLORREF bg = RGB(22,23,25), card = RGB(34,35,38), field = RGB(45,46,50);
constexpr COLORREF ink = RGB(246,245,242), muted = RGB(178,180,185), coral = RGB(255,137,102);
constexpr UINT progressMessage = WM_APP + 1, finishMessage = WM_APP + 2;
enum Control { Open = 101, Play, Scrub, Start, End, Loop, Export, ShowResult,
               Width = 200, Rate = 210, Colors = 220 };
constexpr std::array widths{320,480,640,960}, rates{10,15,24,0}, palettes{64,128,256,0};

std::wstring secondsText(LONGLONG time) {
    wchar_t text[64];
    swprintf_s(text, L"%.7f", time / double(second));
    std::wstring result(text);
    while (result.size() > 2 && result.back() == L'0' && result[result.size()-2] != L'.') result.pop_back();
    return result;
}
std::wstring clockText(LONGLONG time) {
    wchar_t text[64];
    swprintf_s(text, L"%02lld:%02lld", time / second / 60, time / second % 60);
    return text;
}
std::wstring caption(HWND item) {
    std::wstring value(GetWindowTextLengthW(item) + 1, L'\0');
    value.resize(GetWindowTextW(item, value.data(), static_cast<int>(value.size())));
    return value;
}
std::wstring chooseFile(HWND owner, bool save, const std::wstring& initial = {}) {
    std::vector<wchar_t> name(32768);
    if (save) wcsncpy_s(name.data(), name.size(), initial.c_str(), _TRUNCATE);
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFile = name.data();
    dialog.nMaxFile = static_cast<DWORD>(name.size());
    dialog.lpstrFilter = save ? L"GIF (*.gif)\0*.gif\0" : L"Видео\0*.mp4;*.m4v;*.mov;*.mkv;*.webm;*.avi;*.wmv\0Все файлы\0*.*\0";
    dialog.lpstrTitle = save ? L"Сохранить GIF" : L"Открыть видео";
    dialog.lpstrDefExt = save ? L"gif" : nullptr;
    dialog.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog)) return name.data();
    return {};
}

class Editor {
public:
    HWND window{};
    std::wstring initialFile;
    bool playing = false, busy = false;
    ~Editor() { stopWorker(); for (auto font : fonts) if (font) DeleteObject(font); DeleteObject(editBrush); }
    HWND item(int id) const { return GetDlgItem(window, id); }
    void dispatch(int action);
    LRESULT message(UINT msg, WPARAM wp, LPARAM lp);
private:
    std::unique_ptr<Video> video;
    Frame preview;
    Settings settings;
    std::wstring path, status = L"Локальная обработка", resultPath, failure;
    LONGLONG pos = 0, playStart = 0;
    ULONGLONG playClock = 0;
    std::atomic_bool cancelled{false};
    std::thread worker;
    bool completed = false, closing = false;
    int percent = 0;
    int dpi = 96, w = 0, h = 0, split = 0, bottom = 0, stageBottom = 0, spacing = 72;
    HFONT fonts[5]{};
    HBRUSH editBrush = CreateSolidBrush(field);
    int px(int value) const { return MulDiv(value, dpi, 96); }
    void refresh() { InvalidateRect(window, nullptr, FALSE); }
    void control(int id, const wchar_t* type, const std::wstring& title, DWORD style);
    void button(int id, const std::wstring& title) { control(id,L"BUTTON",title,BS_OWNERDRAW); }
    void init();
    void updateFonts();
    void layout();
    void place(int id, int x, int y, int width, int height);
    void paint(HDC dc);
    void drawButton(const DRAWITEMSTRUCT& info);
    void box(HDC dc, int x, int y, int width, int height, COLORREF fill, int radius = 0);
    void text(HDC dc, int x, int y, int width, int height, const std::wstring& value, int font = 0, COLORREF color = ink, UINT flags = DT_LEFT);
    void open(const std::wstring& file);
    void seekTo(LONGLONG target);
    void stop() { playing = false; KillTimer(window, 1); SetWindowTextW(item(Play), L"▶  Пуск"); }
    void readRange();
    void play();
    void tick();
    void startExport();
    void enableInputs(bool enable);
    void stopWorker() { cancelled = true; if (worker.joinable()) worker.join(); }
    std::wstring filename() const { return path.empty() ? L"alpine-dawn.mp4" : std::filesystem::path(path).filename().wstring(); }
};

void Editor::control(int id, const wchar_t* type, const std::wstring& title, DWORD style) {
    HWND child = CreateWindowExW(0,type,title.c_str(),WS_VISIBLE | WS_CHILD | WS_TABSTOP | style,0,0,1,1,
        window,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
    if (!child) throw Error(L"Не удалось создать интерфейс.");
}
void Editor::init() {
    dpi = GetDpiForWindow(window);
    button(Open,L"Открыть видео…"); button(Play,L"▶  Пуск");
    control(Scrub,TRACKBAR_CLASSW,L"Позиция видео",TBS_HORZ | TBS_NOTICKS);
    SendMessageW(item(Scrub),TBM_SETRANGE,TRUE,MAKELPARAM(0,10000));
    control(Start,L"EDIT",L"0.0",ES_AUTOHSCROLL | ES_CENTER | WS_BORDER);
    control(End,L"EDIT",L"5.0",ES_AUTOHSCROLL | ES_CENTER | WS_BORDER);
    for (int i=0; i<4; ++i) button(Width+i,std::to_wstring(widths[i]));
    for (int i=0; i<3; ++i) { button(Rate+i,std::to_wstring(rates[i])); button(Colors+i,std::to_wstring(palettes[i])); }
    button(Loop,L"Зациклить GIF"); button(Export,L"Сохранить GIF →"); button(ShowResult,L"Открыть GIF");
    ShowWindow(item(ShowResult),SW_HIDE);
    DragAcceptFiles(window,TRUE);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(window,20,&dark,sizeof(dark));
    updateFonts();
    layout();
    open(initialFile);
}
void Editor::updateFonts() {
    const int sizes[]{14,12,20,36,23};
    for (int i=0; i<5; ++i) {
        HFONT next = CreateFontW(-px(sizes[i]),0,0,0,i>=2?FW_SEMIBOLD:FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        if (i==0) for (HWND c=GetWindow(window,GW_CHILD); c; c=GetWindow(c,GW_HWNDNEXT)) SendMessageW(c,WM_SETFONT,(WPARAM)next,TRUE);
        if (fonts[i]) DeleteObject(fonts[i]);
        fonts[i]=next;
    }
}
void Editor::place(int id,int x,int y,int width,int height) {
    MoveWindow(item(id),px(x),px(y),px(width),px(height),TRUE);
}
void Editor::layout() {
    RECT r{};
    GetClientRect(window,&r);
    w=MulDiv(r.right,96,dpi); h=MulDiv(r.bottom,96,dpi);
    split=w-304; bottom=h-54; stageBottom=bottom-130;
    spacing=std::clamp((bottom-278)/4,56,72);
    place(Open,w-180,74,152,37);
    place(Play,42,stageBottom+6,83,30);
    place(Scrub,236,stageBottom+8,std::max(30,split-252),24);
    place(Start,66,bottom-43,90,29); place(End,204,bottom-43,90,29);
    const int inner=222, x=split+34;
    auto group=[&](int id,int n,int y) {
        for(int i=0;i<n;++i) place(id+i,x+i*(inner+4)/n,y,(i+1)*(inner+4)/n-i*(inner+4)/n-4,32);
    };
    group(Width,4,213); group(Rate,3,213+spacing); group(Colors,3,213+2*spacing);
    place(Loop,x,253+2*spacing,inner,34);
    place(Export,x,bottom-57,inner,40);
    place(ShowResult,w-155,h-44,127,30);
    refresh();
}
void Editor::box(HDC dc,int x,int y,int width,int height,COLORREF fill,int radius) {
    SetDCBrushColor(dc,fill);
    HGDIOBJ oldBrush=SelectObject(dc,GetStockObject(DC_BRUSH));
    HGDIOBJ oldPen=SelectObject(dc,GetStockObject(NULL_PEN));
    if(radius) RoundRect(dc,px(x),px(y),px(x+width),px(y+height),px(radius*2),px(radius*2));
    else Rectangle(dc,px(x),px(y),px(x+width+1),px(y+height+1));
    SelectObject(dc,oldPen); SelectObject(dc,oldBrush);
}
void Editor::text(HDC dc,int x,int y,int width,int height,const std::wstring& value,int font,COLORREF color,UINT flags) {
    RECT rect{px(x),px(y),px(x+width),px(y+height)};
    SetBkMode(dc,TRANSPARENT); SetTextColor(dc,color);
    auto old=SelectObject(dc,fonts[font]);
    DrawTextW(dc,value.c_str(),static_cast<int>(value.size()),&rect,DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX | flags);
    SelectObject(dc,old);
}
void Editor::paint(HDC dc) {
    box(dc,0,0,w,h,bg); box(dc,0,0,w,51,RGB(28,29,31));
    auto logo=static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1),IMAGE_ICON,px(29),px(29),LR_SHARED));
    DrawIconEx(dc,px(28),px(11),logo,px(29),px(29),0,nullptr,DI_NORMAL);
    text(dc,66,0,94,51,L"Loopcut",4); text(dc,164,1,140,50,L"GIF Studio",0,muted);
    text(dc,28,62,320,55,L"Видео → GIF",3);
    box(dc,28,132,split-28,stageBottom+44-132,card,11);
    text(dc,44,137,split-175,32,video?filename():L"Предпросмотр",0);
    if(video) text(dc,split-142,138,128,30,std::to_wstring(video->width)+L" × "+std::to_wstring(video->height),1,muted,DT_RIGHT);
    box(dc,29,172,split-30,stageBottom-172,RGB(14,15,16));
    if(!preview.pixels.empty()) {
        const double scale=std::min(double(px(split-30))/preview.width,double(px(stageBottom-172))/preview.height);
        const int dw=std::lround(preview.width*scale), dh=std::lround(preview.height*scale);
        BITMAPINFO bitmap{}; bitmap.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        bitmap.bmiHeader.biWidth=preview.width; bitmap.bmiHeader.biHeight=-static_cast<LONG>(preview.height);
        bitmap.bmiHeader.biPlanes=1; bitmap.bmiHeader.biBitCount=32;
        SetStretchBltMode(dc,HALFTONE); SetBrushOrgEx(dc,0,0,nullptr);
        StretchDIBits(dc,px(29)+(px(split-30)-dw)/2,px(172)+(px(stageBottom-172)-dh)/2,dw,dh,
            0,0,preview.width,preview.height,preview.pixels.data(),&bitmap,DIB_RGB_COLORS,SRCCOPY);
    } else text(dc,38,172,split-48,stageBottom-172,L"Откройте видео для предпросмотра",0,muted,DT_CENTER);
    text(dc,132,stageBottom+4,100,33,clockText(pos)+L" / "+clockText(video?video->duration:0),1,muted);
    box(dc,28,bottom-76,split-28,76,card,10);
    text(dc,43,bottom-73,180,26,L"Обрезка",0);
    text(dc,43,bottom-43,22,29,L"От",1,muted); text(dc,173,bottom-43,28,29,L"до",1,muted);
    text(dc,302,bottom-43,100,29,L"сек.",1,muted);
    box(dc,split+14,132,262,bottom-132,card,11);
    const int x=split+34;
    text(dc,x,140,242,35,L"Настройки GIF",2);
    text(dc,x,189,222,23,L"Ширина, px",0,muted);
    text(dc,x,189+spacing,222,23,L"Частота кадров, FPS",0,muted);
    text(dc,x,189+2*spacing,222,23,L"Палитра, цветов",0,muted);
    if(video && bottom-92 >= 288+2*spacing) {
        const auto size=outputSize(video->width,video->height,settings.width);
        text(dc,x,bottom-92,242,29,std::to_wstring(size.cx)+L" × "+std::to_wstring(size.cy)+L"  ·  GIF",1,muted);
    }
    if(busy) {
        box(dc,28,h-45,w-56,3,field,1);
        box(dc,28,h-45,(w-56)*percent/100,3,coral,1);
    }
    text(dc,28,h-41,w-(resultPath.empty()?56:200),27,busy ? L"Создание GIF · "+std::to_wstring(percent)+L"%" : status,1,muted);
}
void Editor::drawButton(const DRAWITEMSTRUCT& info) {
    const int id=info.CtlID;
    bool selected = (id>=Width && id<Width+4 && settings.width==static_cast<UINT>(widths[id-Width])) ||
        (id>=Rate && id<Rate+3 && settings.fps==static_cast<UINT>(rates[id-Rate])) ||
        (id>=Colors && id<Colors+3 && settings.colors==static_cast<UINT>(palettes[id-Colors]));
    COLORREF fill=id==Export?coral:selected?RGB(74,52,45):field;
    if(info.itemState & ODS_SELECTED) fill=id==Export?RGB(255,164,139):RGB(75,70,68);
    const int cw=MulDiv(info.rcItem.right,96,dpi), ch=MulDiv(info.rcItem.bottom,96,dpi);
    box(info.hDC,0,0,cw,ch, id==Open || id==ShowResult ? bg : card);
    box(info.hDC,0,0,cw,ch,fill,6);
    auto label=caption(info.hwndItem);
    if(id==Loop) label=settings.loop?L"Зациклить GIF     ● Вкл.":L"Зациклить GIF     ○ Выкл.";
    COLORREF color=id==Export?bg:selected?coral:ink;
    if(info.itemState & ODS_DISABLED) color=muted;
    text(info.hDC,3,0,cw-6,ch,label,0,color,DT_CENTER);
    if(info.itemState & ODS_FOCUS) { RECT rect=info.rcItem; InflateRect(&rect,-3,-3); DrawFocusRect(info.hDC,&rect); }
}

void Editor::open(const std::wstring& file) {
    stop();
    auto next=std::make_unique<Video>(file);
    Frame first=next->frameAt(0);
    path=file; video=std::move(next); preview=std::move(first); pos=0;
    SetWindowTextW(item(Start),L"0.0");
    SetWindowTextW(item(End),secondsText(std::min(5*second,video->duration)).c_str());
    SendMessageW(item(Scrub),TBM_SETPOS,TRUE,0);
    status=file.empty()?L"Деморолик  ·  Вы можете открыть видео или перетащить файл в окно.":L"Видео открыто  ·  "+path;
    resultPath.clear(); ShowWindow(item(ShowResult),SW_HIDE); refresh();
}
void Editor::seekTo(LONGLONG target) {
    preview=video->frameAt(target); pos=target;
    SendMessageW(item(Scrub),TBM_SETPOS,TRUE,static_cast<LPARAM>(10000.*pos/video->duration));
    refresh();
}
void Editor::readRange() {
    if(!video) throw Error(L"Сначала откройте видео.");
    auto read=[&](int id) {
        auto value=caption(item(id));
        std::replace(value.begin(),value.end(),L',',L'.');
        wchar_t* end=nullptr;
        double sec=wcstod(value.c_str(),&end);
        if(end==value.c_str() || *end || !std::isfinite(sec) || sec<0 || sec>double(video->duration)/second+0.0000001)
            throw Error(L"Введите границы фрагмента в секундах в пределах видео.");
        return std::min(video->duration,static_cast<LONGLONG>(std::llround(sec*second)));
    };
    settings.start=read(Start); settings.end=read(End);
    if(settings.end<=settings.start) throw Error(L"Конец фрагмента должен быть позже начала.");
}
void Editor::play() {
    if(playing) { stop(); return; }
    readRange();
    if(pos<settings.start || pos>=settings.end) seekTo(settings.start);
    playing=true; playClock=GetTickCount64(); playStart=pos;
    SetWindowTextW(item(Play),L"Пауза"); SetTimer(window,1,34,nullptr);
}
void Editor::tick() {
    auto target=playStart+static_cast<LONGLONG>(GetTickCount64()-playClock)*10000;
    if(target>=settings.end) {
        if(!settings.loop) { stop(); seekTo(settings.end); return; }
        target=settings.start; playClock=GetTickCount64(); playStart=target;
    }
    seekTo(target);
}
void Editor::enableInputs(bool enable) {
    for(HWND c=GetWindow(window,GW_CHILD);c;c=GetWindow(c,GW_HWNDNEXT))
        if(GetDlgCtrlID(c)!=Export) EnableWindow(c,enable);
}
void Editor::startExport() {
    if(busy) { cancelled=true; SetWindowTextW(item(Export),L"Отмена…"); return; }
    stop(); readRange();
    auto output=chooseFile(window,true,std::filesystem::path(filename()).replace_extension(L".gif").wstring());
    if(output.empty()) return;
    completed=false; cancelled=false; failure.clear(); percent=0;
    const auto source=path; const auto options=settings;
    worker=std::thread([this,source,options,output] {
        HRESULT init=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        try {
            check(init,L"Подготовка экспорта");
            int last=-1;
            completed=exportGif(source,output,options,cancelled,[&](int p) {
                if(p!=last) { PostMessageW(window,progressMessage,p,0); last=p; }
            });
        } catch(const Error& e) { failure=e.message; }
          catch(const std::exception&) { failure=L"Не удалось завершить экспорт. Проверьте файл и свободное место."; }
        if(SUCCEEDED(init)) CoUninitialize();
        PostMessageW(window,finishMessage,0,0);
    });
    resultPath=output; busy=true; ShowWindow(item(ShowResult),SW_HIDE);
    enableInputs(false); SetWindowTextW(item(Export),L"Отменить"); refresh();
}
void Editor::dispatch(int id) {
    if(busy && id!=Export) return;
    if(id==Open) { stop(); auto file=chooseFile(window,false); if(!file.empty()) open(file); }
    else if(id==Play) play();
    else if(id==Export) startExport();
    else if(id==ShowResult && !resultPath.empty()) {
        if(reinterpret_cast<INT_PTR>(ShellExecuteW(window,L"open",resultPath.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)
            throw Error(L"Не удалось открыть готовый GIF.");
    } else if(id==Loop) settings.loop=!settings.loop;
    else if(id>=Width && id<Width+4) settings.width=widths[id-Width];
    else if(id>=Rate && id<Rate+3) settings.fps=rates[id-Rate];
    else if(id>=Colors && id<Colors+3) settings.colors=palettes[id-Colors];
    RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}

LRESULT Editor::message(UINT msg, WPARAM wp, LPARAM lp) {
    switch(msg) {
    case WM_CREATE: init(); return 0;
    case WM_SIZE: if(wp!=SIZE_MINIMIZED) layout(); return 0;
    case WM_GETMINMAXINFO: {
        auto limits=reinterpret_cast<MINMAXINFO*>(lp);
        limits->ptMinTrackSize={px(750),px(555)}; return 0;
    }
    case WM_DPICHANGED: {
        dpi=HIWORD(wp); updateFonts(); auto r=reinterpret_cast<RECT*>(lp);
        SetWindowPos(window,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);
        layout(); return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{}; HDC dc=BeginPaint(window,&ps);
        HDC buffer=CreateCompatibleDC(dc); RECT r; GetClientRect(window,&r);
        HBITMAP bitmap=CreateCompatibleBitmap(dc,r.right,r.bottom);
        HGDIOBJ old=SelectObject(buffer,bitmap);
        paint(buffer); BitBlt(dc,0,0,r.right,r.bottom,buffer,0,0,SRCCOPY);
        SelectObject(buffer,old); DeleteObject(bitmap); DeleteDC(buffer); EndPaint(window,&ps); return 0;
    }
    case WM_DRAWITEM: drawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(lp)); return TRUE;
    case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT:
        SetTextColor(reinterpret_cast<HDC>(wp),ink); SetBkColor(reinterpret_cast<HDC>(wp),field);
        return reinterpret_cast<LRESULT>(editBrush);
    case WM_COMMAND: if(HIWORD(wp)==BN_CLICKED) dispatch(LOWORD(wp)); return 0;
    case WM_TIMER: if(playing) tick(); return 0;
    case WM_HSCROLL:
        if(video && !busy && reinterpret_cast<HWND>(lp)==item(Scrub)) {
            stop(); const auto value=SendMessageW(item(Scrub),TBM_GETPOS,0,0);
            seekTo(static_cast<LONGLONG>(video->duration*(value/10000.)));
        } return 0;
    case WM_DROPFILES: {
        auto drop=reinterpret_cast<HDROP>(wp);
        std::wstring file(DragQueryFileW(drop,0,nullptr,0)+1,L'\0');
        file.resize(DragQueryFileW(drop,0,file.data(),static_cast<UINT>(file.size())));
        DragFinish(drop); if(!busy && !file.empty()) open(file); return 0;
    }
    case progressMessage: percent=static_cast<int>(wp); refresh(); return 0;
    case finishMessage:
        worker.join(); busy=false; enableInputs(true); SetWindowTextW(item(Export),L"Сохранить GIF →");
        if(completed) { status=L"Сохранено  ·  "+resultPath; ShowWindow(item(ShowResult),SW_SHOW); }
        else { status=failure.empty()?L"Экспорт отменён":failure; resultPath.clear(); }
        if(closing) DestroyWindow(window); else refresh();
        return 0;
    case WM_CLOSE:
        if(busy) { cancelled=true; closing=true; } else DestroyWindow(window); return 0;
    case WM_DESTROY: stopWorker(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window,msg,wp,lp);
}

LRESULT CALLBACK editorProc(HWND window,UINT msg,WPARAM wp,LPARAM lp) {
    auto app=reinterpret_cast<Editor*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if(msg==WM_NCCREATE) {
        app=static_cast<Editor*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        app->window=window; SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(app));
    }
    if(!app) return DefWindowProcW(window,msg,wp,lp);
    try { return app->message(msg,wp,lp); }
    catch(const std::exception& e) {
        if(app->playing) SendMessageW(window,WM_COMMAND,Play,0);
        auto error=dynamic_cast<const Error*>(&e);
        MessageBoxW(window,error?error->message.c_str():L"Не удалось выполнить операцию.",L"Loopcut",MB_OK|MB_ICONWARNING);
        return 0;
    }
}
}

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,LPWSTR,int show) {
    if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 1;
    HRESULT media=MFStartup(MF_VERSION);
    if(FAILED(media)) {
        MessageBoxW(nullptr,L"Для работы Loopcut нужен Media Foundation. В Windows N установите Media Feature Pack.",L"Loopcut",MB_OK|MB_ICONERROR);
        CoUninitialize(); return 1;
    }
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    int result=1;
    {
        Editor editor;
        int count=0; auto args=CommandLineToArgvW(GetCommandLineW(),&count);
        if(args && count>1) editor.initialFile=args[1];
        if(args) LocalFree(args);
        WNDCLASSW wc{}; wc.hInstance=instance; wc.lpfnWndProc=editorProc; wc.lpszClassName=L"LoopcutDesktop";
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW); wc.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(1));
        RegisterClassW(&wc);
        auto dpi=GetDpiForSystem();
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
        const int width=std::min<int>(MulDiv(1100,dpi,96),work.right-work.left);
        const int height=std::min<int>(MulDiv(720,dpi,96),work.bottom-work.top);
        HWND window=CreateWindowExW(WS_EX_CONTROLPARENT,wc.lpszClassName,L"Loopcut — Видео в GIF",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,
            work.left+(work.right-work.left-width)/2,work.top+(work.bottom-work.top-height)/2,width,height,nullptr,nullptr,instance,&editor);
        if(window) {
            ShowWindow(window,show); UpdateWindow(window); MSG msg;
            while(GetMessageW(&msg,nullptr,0,0)>0) {
                if(msg.message==WM_KEYDOWN && GetActiveWindow()==window) {
                    int id=GetDlgCtrlID(GetFocus());
                    if(msg.wParam=='O' && (GetKeyState(VK_CONTROL)&0x8000)) { SendMessageW(window,WM_COMMAND,Open,0); continue; }
                    if(msg.wParam==VK_SPACE && (GetFocus()==window || id==Scrub)) { SendMessageW(window,WM_COMMAND,Play,0); continue; }
                }
                if(!IsDialogMessageW(window,&msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
            }
            result=static_cast<int>(msg.wParam);
        }
    }
    MFShutdown(); CoUninitialize(); return result;
}
