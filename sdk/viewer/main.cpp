#include "engine.hpp"
#include <shellapi.h>
#include <commdlg.h>
#include <psapi.h>
#include <windowsx.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <map>
#include <cmath>
#include <cstdio>
using Microsoft::WRL::ComPtr;
using namespace D2D1;
using Box=D2D1_RECT_F;
using Str=wstring;
using Bitmap=ComPtr<ID2D1Bitmap>;
constexpr UINT navy=0x172638,ink=0x21334a,muted=0x536781,edge=0xd8e0e9,teal=0x007b71,white=0xffffff;
struct Hit{Box r;int op;unsigned page;};
static bool inside(Box r,float x,float y){return x>=r.left&&x<r.right&&y>=r.top&&y<r.bottom;}
struct View {
    Box canvas{};
    Engine e;
    HWND win{};
    ComPtr<ID2D1Factory1> factory;
    ComPtr<IDWriteFactory> dw;
    ComPtr<ID2D1RenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    map<int,ComPtr<IDWriteTextFormat>> fonts;
    map<unsigned,Bitmap> thumbs;
    Bitmap frame;

    vector<Hit> hits;
    Str filename,entry;
    unsigned fontPolicy=DS_FONT_OFFICE;
    ds_state s{};
    float scale=1,ww=1200,hh=760,mx=-1,my=-1,rail=198,th=118;
    unsigned first=1,visible=4,pending=0,lastPage=0;
    uint64_t doc=0;
    bool have=false,editing=false,tracking=false;
    unsigned drawn=0,lastFrames=0,lastDraw=0,lastSamples=0;
    double fps=0,display=0,rate=0,mem=0,cpu=0;
    ULONGLONG stamp=0,cpuStamp=0;
    bool init(HWND w){
        win=w;
        if(FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,factory.GetAddressOf()))||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),(IUnknown**)dw.GetAddressOf())))return false;
        if(!e.init(w))return false;
        resize();stats();DragAcceptFiles(w,TRUE);SetTimer(w,1,120,nullptr);return true;
    }
    void resize(){
        RECT r;GetClientRect(win,&r);
        if(!r.right||!r.bottom)return;
        scale=GetDpiForWindow(win)/96.f;
        ww=r.right/scale;hh=r.bottom/scale;
        rail=clamp(ww*.17f,158.f,222.f);th=(rail-54)*9/16+19;
        visible=max(1,int((hh-204)/th));
        if(rt){rt->SetDpi(scale*96,scale*96);if(!chain||!attach(r.right,r.bottom))resetTarget();}
        clampScroll();invalidate();
    }
    void invalidate(){InvalidateRect(win,nullptr,FALSE);}
    void clampScroll(){first=clamp(first,1u,s.pages>visible?s.pages-visible+1:1u);}
    void stats(){
        auto t=GetTickCount64();if(stamp&&t-stamp<980)return;
        FILETIME a,b,c,d;GetProcessTimes(GetCurrentProcess(),&a,&b,&c,&d);
        auto ticks=[](FILETIME x){return (uint64_t(x.dwHighDateTime)<<32)|x.dwLowDateTime;};
        auto total=ticks(c)+ticks(d);
        PROCESS_MEMORY_COUNTERS_EX m{};GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&m,sizeof m);
        mem=m.PrivateUsage/1048576.;
        auto n=e.frames.load(),k=e.samples.load();
        if(stamp){
            double secs=(t-stamp)/1000.;
            fps=(n-lastFrames)/secs;display=(drawn-lastDraw)/secs;rate=(k-lastSamples)/secs/1000.;
            cpu=(total-cpuStamp)/100000./secs/max(1ul,GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
        }
        lastFrames=n;lastSamples=k;lastDraw=drawn;stamp=t;cpuStamp=total;
    }
    ComPtr<ID3D11Device1> bound;
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<ID2D1DeviceContext> dc;
    void resetTarget(){
        thumbs.clear();frame.Reset();brush.Reset();rt.Reset();dc.Reset();
        chain.Reset();bound.Reset();
    }
    bool attach(UINT w,UINT h){
        dc->SetTarget(nullptr);
        if(FAILED(chain->ResizeBuffers(0,w,h,DXGI_FORMAT_UNKNOWN,0)))return false;
        ComPtr<IDXGISurface> back;
        ComPtr<ID2D1Bitmap1> dest;
        auto props=BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE));
        if(FAILED(chain->GetBuffer(0,IID_PPV_ARGS(&back)))||
           FAILED(dc->CreateBitmapFromDxgiSurface(back.Get(),&props,&dest)))return false;
        dc->SetTarget(dest.Get());return true;
    }
    void bind(UINT w,UINT h){
        auto& src=e.surface;
        ComPtr<IDXGIFactory2> dx;
        Surface::check(src.adapter->GetParent(IID_PPV_ARGS(&dx)));
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width=w;desc.Height=h;desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count=1;desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount=2;desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        Surface::check(dx->CreateSwapChainForHwnd(src.device.Get(),win,&desc,nullptr,nullptr,&chain));
        dx->MakeWindowAssociation(win,DXGI_MWA_NO_ALT_ENTER);
        ComPtr<IDXGIDevice> device;
        ComPtr<ID2D1Device> d2;
        Surface::check(src.device.As(&device));
        Surface::check(factory->CreateDevice(device.Get(),&d2));
        Surface::check(d2->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&dc));
        if(!attach(w,h))throw E_FAIL;
        ComPtr<IDXGISurface> image;
        ComPtr<ID2D1Bitmap1> bitmap;
        Surface::check(src.image.As(&image));
        auto p=BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,PixelFormat(DXGI_FORMAT_R8G8B8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
        Surface::check(dc->CreateBitmapFromDxgiSurface(image.Get(),&p,&bitmap));
        frame=bitmap;rt=dc;bound=src.device;
    }
    bool rebuildTarget=false;
    unsigned failedTargets=0,recoveredTargets=0;
    ULONGLONG retryTargetAt=0;
    void targetFailed(){
        resetTarget();
        // Avoid thrashing swap chains while a display is disconnected.
        retryTargetAt=GetTickCount64()+min(500u,25u<<min(failedTargets,4u));
        if(++failedTargets==6)++e.surface.errors;
    }
    void displayChanged(){
        // Defer graphics work until paint. A display topology change must
        // not seek the document, discard the image or restart PCM.
        rebuildTarget=true;retryTargetAt=0;
        invalidate();
    }
    bool target(){
        lock_guard l(e.frameLock);
        if(GetTickCount64()<retryTargetAt)return false;
        if(rebuildTarget){
            rebuildTarget=false;
            resetTarget();
            e.surface.cache.clear();
            if(e.surface.context)e.surface.context->Flush();
        }
        if(rt&&bound.Get()==e.surface.device.Get())return true;
        resetTarget();
        RECT r;GetClientRect(win,&r);
        if(!r.right||!r.bottom)return false;
        if(e.surface.device){
            try{bind(r.right,r.bottom);}
            catch(...){targetFailed();return false;}
        }else{
            ComPtr<ID2D1HwndRenderTarget> initial;
            if(FAILED(factory->CreateHwndRenderTarget(RenderTargetProperties(),HwndRenderTargetProperties(win,SizeU(r.right,r.bottom)),&initial)))return false;
            rt=initial;
        }
        rt->SetDpi(96*scale,96*scale);
        if(FAILED(rt->CreateSolidColorBrush(ColorF(white),&brush))){resetTarget();return false;}
        return true;
    }
    Bitmap bitmap(unsigned w,unsigned h,const BYTE* src){
        Bitmap b;
        rt->CreateBitmap(SizeU(w,h),src,w*4,BitmapProperties(PixelFormat(DXGI_FORMAT_R8G8B8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED)),&b);
        return b;
    }
    void update(){
        s=e.state();auto id=e.id.load();
        deque<Preview> results;
        {
            lock_guard l(e.queueLock);
            if(doc!=id){
                doc=id;filename=e.file.substr(e.file.find_last_of(L"\\/")+1);
                SetWindowText(win,(filename+L"  ·  Deck Preview").c_str());
                first=1;thumbs.clear();pending=lastPage=0;
            }
            results.swap(e.results);
        }
        for(auto& r:results)if(r.id==doc){
            pending=0;
            if(target())thumbs[r.page]=r.pixels.empty()?Bitmap{}:bitmap(TW,TH,r.pixels.data());
        }
        if(s.page!=lastPage){
            lastPage=s.page;
            if(s.page<first||s.page>=first+visible)first=s.page;
            clampScroll();
        }
        if(thumbs.size()>64)erase_if(thumbs,[&](auto& i){return i.first<first||i.first>=first+visible;});
        if(!pending&&!e.loading&&s.phase!=DS_PLAYING&&s.phase!=DS_BUFFERING){
            for(unsigned i=first;i<first+visible&&i<=s.pages;i++)
                if(!thumbs.contains(i)){pending=i;e.send({Thumb,i});break;}
        }
        stats();invalidate();
    }
    void receive(){
        {lock_guard l(e.frameLock);if(!e.ready)return;e.ready=false;}
        have=true;
        invalidate();
    }
    void fill(Box r,UINT color,float radius=0){
        brush->SetColor(ColorF(color));rt->FillRoundedRectangle(RoundedRect(r,radius,radius),brush.Get());
    }
    void label(const Str& text,Box box,int size=14,UINT color=ink,bool bold=false,int align=0){
        int k=size*2+bold;auto& f=fonts[k];
        if(!f){
            if(FAILED(dw->CreateTextFormat(L"Microsoft YaHei UI",nullptr,bold?DWRITE_FONT_WEIGHT_SEMI_BOLD:DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,float(size),L"zh-CN",&f)))return;
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER};ComPtr<IDWriteInlineObject> dots;
            dw->CreateEllipsisTrimmingSign(f.Get(),&dots);f->SetTrimming(&tr,dots.Get());
        }
        f->SetTextAlignment(align==1?DWRITE_TEXT_ALIGNMENT_CENTER:align==2?DWRITE_TEXT_ALIGNMENT_TRAILING:DWRITE_TEXT_ALIGNMENT_LEADING);
        brush->SetColor(ColorF(color));
        rt->DrawText(text.c_str(),UINT(text.size()),f.Get(),box,brush.Get(),D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    void button(int action,Str caption,Box box,bool enabled=true,bool strong=false){
        if(enabled)hits.push_back({box,action,0});
        bool hot=enabled&&inside(box,mx,my);
        fill(box,!enabled?0xf0f3f6:strong?(hot?0x00675f:teal):(hot?0xd9e9f2:0xeaf0f5),6);
        label(caption,box,14,!enabled?0x98a6b7:strong?white:ink,true,1);
    }
    Str phase(){
        if(e.loading)return L"正在载入…";
        if(e.error){
            switch(e.error.load()){
            case DS_OPEN_ERROR:return L"无法打开文件，请检查格式或加密状态";
            case DS_DECODE_ERROR:return L"媒体解码失败";
            case DS_UNSUPPORTED:return L"暂不支持此媒体指令";
            case DS_INVALID:return L"页码超出范围";
            default:return L"操作失败  "+to_wstring(e.error.load());}
        }
        if(e.ended)return L"放映结束";
        switch(s.phase){
        case DS_PLAYING:return s.media?L"媒体播放中":L"动画播放中";
        case DS_BUFFERING:return L"缓冲中";
        case DS_PAUSED:return L"已暂停";
        case DS_IDLE:return L"就绪";
        default:return L"等待打开";}
    }
    void paint(){
        PAINTSTRUCT ps;BeginPaint(win,&ps);
        unique_lock l(e.frameLock);
        if(!target()){EndPaint(win,&ps);return;}
        rt->BeginDraw();rt->Clear(ColorF(0xe7edf3));hits.clear();
        float bottom=hh-112;
        fill({0,0,ww,62},navy);
        fill({19,16,50,46},0x29c3aa,6);fill({25,23,44,36},navy,2);fill({31,38,38,40},navy);
        label(L"Deck Preview",{61,0,206,62},18,white,true);
        fill({208,19,209,43},0x455467);
        label(filename.empty()?L"本地演示文稿":filename,{228,0,ww-148,62},14,0xe0e9f0);
        button(Open,L"打开文件",{ww-126,13,ww-18,49},!e.loading);
        fill({0,62,rail,bottom},white);
        label(L"幻灯片   "+to_wstring(s.pages),{16,62,rail-10,102},14,ink,true);
        if(!s.pages)label(L"暂无页面",{0,107,rail,180},13,muted,false,1);
        for(unsigned i=first;i<first+visible&&i<=s.pages;i++){
            float y=103+(i-first)*th;
            Box box{7,y,rail-8,y+th-5};
            bool active=i==s.page;
            if(active||inside(box,mx,my))fill(box,active?0xe0f4ef:0xf2f6fa,6);
            label(to_wstring(i),{7,y,39,y+th-5},12,active?teal:muted,active,1);
            Box t{39,y+7,rail-15,y+th-12};
            float pad=active?2:1;
            fill({t.left-pad,t.top-pad,t.right+pad,t.bottom+pad},active?teal:edge,2);
            fill(t,white);
            auto it=thumbs.find(i);
            if(it!=thumbs.end()&&it->second)rt->DrawBitmap(it->second.Get(),t);
            else label(it==thumbs.end()?L"···":L"预览失败",t,12,muted,false,1);
            hits.push_back({box,Jump,i});
        }
        if(visible<s.pages){
            float h=bottom-110,k=max(16.f,h*visible/s.pages),y=104+(h-k)*(first-1)/(s.pages-visible);
            fill({rail-5,y,rail-2,y+k},0xa6b5c5,2);
        }
        float cx=(rail+ww)/2,cy=(62+bottom)/2;
        if(have){

            float w=min(ww-rail-48,(bottom-106)*16/9),h=w*9/16;
            Box box{cx-w/2,cy-h/2,cx+w/2,cy+h/2};canvas=box;
            fill({box.left-2,box.top-1,box.right+2,box.bottom+4},0xcbd6e0,3);
            fill(box,white);
            if(frame)rt->DrawBitmap(frame.Get(),box);
            else label(L"无法创建画布",box,18,ink,true,1);
        }else{
            fill({cx-60,cy-119,cx+60,cy-48},teal,8);
            fill({cx-52,cy-111,cx+52,cy-56},white,3);
            for(int i=0;i<3;i++)fill({cx-36,cy-99+i*12,cx+(i?10.f:33.f),cy-93+i*12},i?edge:0x33b6a0,2);
            label(L"拖入 PPT 或 PPTX 文件",{rail,cy-29,ww,cy+13},24,ink,true,1);
            label(L"左右键步进     ·     空格暂停或继续     ·     Ctrl + G 跳页",{rail,cy+17,ww,cy+52},14,muted,false,1);
            button(Open,L"选择演示文稿",{cx-87,cy+74,cx+87,cy+116},!e.loading,true);
        }
        if(e.loading) {fill({cx-123,cy-26,cx+123,cy+26},navy,9);label(L"正在解析演示文稿…",{cx-123,cy-26,cx+123,cy+26},16,white,true,1);}

        fill({0,bottom,ww,hh},white);fill({0,bottom,ww,bottom+1},edge);
        bool ok=s.pages&&!e.loading,playing=s.phase==DS_PLAYING||s.phase==DS_BUFFERING,held=s.phase==DS_PAUSED;
        float y=bottom+16;
        button(Back,L"上一步",{16,y,100,y+38},ok);
        button(Forward,playing||held?L"完成本步":s.step<s.steps?L"下一步":L"下一页",{108,y,204,y+38},ok,true);
        button(Pause,held?L"继续":L"暂停",{212,y,282,y+38},ok&&(playing||held));
        button(Replay,L"重置本页",{290,y,382,y+38},ok);
        Box edit{402,y,467,y+38};
        fill(edit,editing?teal:edge,6);fill({403,y+1,466,y+37},white,5);
        label(editing?entry+L"|":to_wstring(s.page),edit,15,ink,true,1);
        if(ok)hits.push_back({edit,Jump,0});
        label(L"/ "+to_wstring(s.pages)+L" 页",{475,y,553,y+38});
        label(L"步进  "+to_wstring(s.step)+L" / "+to_wstring(s.steps)+L"   F8 字体   F9 "+(fontPolicy?L"原稿":L"兼容"),{551,y,ww-130,y+38},14,muted);
        if(s.media&&(playing||held)){
            auto count=e.media().size();
            if(count)button(Objects,L"媒体  "+to_wstring(count)+L" ▾",{ww-221,y,ww-127,y+38});
        }
        button(Mute,e.sound.failed?L"无音频设备":e.sound.muted?L"取消静音":L"静音",{ww-120,y,ww-16,y+38},!e.sound.failed);
        fill({0,hh-42,ww,hh},0xf5f8fa);fill({0,hh-42,ww,hh-41},edge);
        wchar_t info[320];
        swprintf_s(info,L"回调 %.1f fps    显示 %.1f fps    跳过 %u    CPU %.1f%%    内存 %.0f MiB    音频 %.1f k帧/s    丢块 %u",
           fps,display,e.skipped.load(),cpu,mem,rate,e.sound.drops.load());
        label(info,{14,hh-42,ww-154,hh},ww<1060?11:13,muted);
        wchar_t tm[32];swprintf_s(tm,L"  %.1f s",s.position_us/1e6);
        if(e.error){
            fill({rail+12,74,ww-12,116},0xffeee8,6);
            label(phase(),{rail+24,74,ww-22,116},14,0xa3381d,true);
        }
        label((e.error?L"错误":phase())+Str(tm),{ww-164,hh-42,ww-13,hh},13,e.error?0xa3381d:teal,true,2);
        auto result=rt->EndDraw();
        l.unlock(); // Present can block independently of texture and PCM delivery.
        if(FAILED(result)||(chain&&FAILED(chain->Present(0,0))))targetFailed();
        else{
            if(failedTargets){++recoveredTargets;failedTargets=0;retryTargetAt=0;}
            if(have&&newFrame){++drawn;newFrame=false;}
        }
        EndPaint(win,&ps);
    }
    bool newFrame=false;
    void open(Str path){if(e.loading)return;pending=0;editing=false;e.send({Open,fontPolicy,move(path)});invalidate();}
    void choose(){
        wchar_t path[32768]{};
        OPENFILENAME of{sizeof(of)};of.hwndOwner=win;
        of.lpstrFilter=L"PowerPoint (*.pptx;*.ppt)\0*.pptx;*.ppt\0\0";
        of.lpstrFile=path;of.nMaxFile=32768;of.Flags=OFN_FILEMUSTEXIST|OFN_NOCHANGEDIR;
        if(GetOpenFileName(&of))open(path);
    }
    void controlObject(const ds_object& o,unsigned key){
        Work w{Command,o.id};w.gen=o.generation;w.command=key>=5?DS_GAIN:key;
        w.gain=key==5?0.f:key==6?.5f:1.f;e.send(move(w));
    }
    void mediaMenu(){
        auto items=e.media();
        if(items.empty())return;
        auto menu=CreatePopupMenu();if(!menu)return;
        const wchar_t* phases[]={L"",L"等待",L"播放中",L"已暂停",L"已停止",L"已结束",L"错误"};
        for(unsigned i=0;i<items.size();++i){
            const auto& o=items[i];
            auto sub=CreatePopupMenu();
            auto add=[&](unsigned key,const wchar_t* text,bool enabled){
                AppendMenu(sub,MF_STRING|(enabled?0:MF_GRAYED),100+i*10+key,text);
            };
            add(DS_PLAY,o.phase==DS_STOPPED?L"播放":L"重新播放",true);
            add(DS_HOLD,L"暂停",o.phase==DS_RUNNING);
            add(DS_CONTINUE,L"继续",o.phase==DS_HELD);
            add(DS_STOP,L"停止",o.phase<=DS_HELD);
            AppendMenu(sub,MF_SEPARATOR,0,nullptr);
            add(5,L"静音",o.gain!=0);add(6,L"音量 50%",o.gain!=.5f);add(7,L"音量 100%",o.gain!=1);
            wchar_t title[120];swprintf_s(title,L"%s #%u    %s  %.1f s    %.0f%%",o.video?L"视频":L"音频",o.id,phases[o.phase],o.position_us/1e6,o.gain*100);
            if(o.id==UINT32_MAX)swprintf_s(title,L"转场音效    %s  %.1f s    %.0f%%",phases[o.phase],o.position_us/1e6,o.gain*100);
            AppendMenu(menu,MF_POPUP,(UINT_PTR)sub,title);
        }
        POINT at{LONG((ww-221)*scale),LONG((hh-99)*scale)};ClientToScreen(win,&at);
        auto result=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY|TPM_BOTTOMALIGN,at.x,at.y,0,win,nullptr);
        DestroyMenu(menu);
        if(result>=100){
            auto i=(result-100)/10;unsigned key=result%10;
            if(i>=items.size())return;
            controlObject(items[i],key);
        }
    }
    void act(int op,unsigned page=0){
        if(op==Objects){mediaMenu();return;}
        editing=false;
        if(op==Open){choose();return;}
        if(op==Mute){e.sound.mute();invalidate();return;}
        if(!s.pages||e.loading)return;
        if(op==Jump&&!page){editing=true;entry.clear();invalidate();return;}
        if(op==Pause&&s.phase!=DS_PLAYING&&s.phase!=DS_PAUSED&&s.phase!=DS_BUFFERING)return;
        e.send({op,page});
    }
    void key(int k){
        if(k==VK_F9){
            if(e.loading)return;
            Str path;
            {lock_guard guard(e.queueLock);path=e.file;}
            if(path.empty())return;
            fontPolicy^=1;pending=0;editing=false;
            e.send({Open,fontPolicy,move(path),0,s.page});invalidate();
            return;
        }
        if(k==VK_F8){
            Str report;
            {lock_guard guard(e.queueLock);report=e.fontReport;}
            if(report.empty())return;
            Str lines;
            for(auto ch:report){if(ch=='\n')lines+=L'\r';lines+=ch;}
            auto box=CreateWindowExW(WS_EX_APPWINDOW,L"EDIT",L"",WS_OVERLAPPEDWINDOW|WS_VSCROLL|ES_MULTILINE|ES_AUTOVSCROLL|ES_READONLY,
                CW_USEDEFAULT,CW_USEDEFAULT,860,520,win,nullptr,GetModuleHandle(nullptr),nullptr);
            if(box){SendMessageW(box,WM_SETFONT,(WPARAM)GetStockObject(DEFAULT_GUI_FONT),TRUE);
                SetWindowTextW(box,lines.c_str());ShowWindow(box,SW_SHOW);}
            return;
        }
        if((GetKeyState(VK_CONTROL)&0x8000)&&k=='O'){act(Open);return;}
        if((GetKeyState(VK_CONTROL)&0x8000)&&k=='G'){act(Jump);return;}
        if(editing){
            if(k==VK_RETURN){
                auto p=wcstoul(entry.c_str(),nullptr,10);editing=false;
                if(p&&p<=s.pages)act(Jump,p);else e.error=DS_INVALID;
            }else if(k==VK_ESCAPE)editing=false;
            else if(k==VK_BACK&&!entry.empty())entry.pop_back();
            else if(entry.size()<7){
                if(k>=VK_NUMPAD0&&k<=VK_NUMPAD9)k+=48-VK_NUMPAD0;
                if(k>=48&&k<=57)entry.push_back(wchar_t(k));
            }
            invalidate();return;
        }
        switch(k){
        case VK_LEFT:case VK_UP:act(Back);break;
        case VK_RIGHT:case VK_DOWN:case VK_RETURN:act(Forward);break;
        case VK_SPACE:act(Pause);break;
        case VK_PRIOR:if(s.page>1)act(Jump,s.page-1);break;
        case VK_NEXT:if(s.page<s.pages)act(Jump,s.page+1);break;
        case VK_HOME:act(Jump,1);break;
        case VK_END:act(Jump,s.pages);break;
        case 'T':if(s.phase==DS_PLAYING||s.phase==DS_PAUSED)mediaMenu();break;
        case 'M':act(Mute);break;
        case 'R':act(Replay);break;
        case VK_ESCAPE:e.error=0;break;
        }
    }
    void pointer(float x,float y,bool click){
        mx=x/scale;my=y/scale;
        for(auto h:hits)if(inside(h.r,mx,my)){
            SetCursor(LoadCursor(nullptr,IDC_HAND));if(click)act(h.op,h.page);invalidate();return;
        }
        if(click&&have&&!e.loading&&inside(canvas,mx,my)){
            Work item{Click};
            item.page=min(unsigned(W-1),unsigned((mx-canvas.left)*W/(canvas.right-canvas.left)));
            item.command=min(unsigned(H-1),unsigned((my-canvas.top)*H/(canvas.bottom-canvas.top)));
            item.gen=s.generation;e.send(move(item));
        }
        if(click)editing=false;SetCursor(LoadCursor(nullptr,IDC_ARROW));invalidate();
    }
};
static View v;
#include "soak.inl"
bool testing=false,clickTest=false;
static int stage=0;
static ULONGLONG entered=0;
static uint32_t audioBefore,videoBefore,renderBefore;
static int64_t posBefore;
static FILE* logFile;
void verify(){
    if(!testing)return;
    if(!IsWindowVisible(v.win))v.paint();
    if(!logFile)logFile=_wfopen(L"viewer/smoke.log",L"w");
    if(!logFile){PostMessage(v.win,WM_CLOSE,0,0);return;}
    auto now=GetTickCount64();
    auto record=[&](const char* text){
        fprintf(logFile,"%s %d page=%u step=%u phase=%u thumbs=%zu frames=%u drawn=%u pcm=%u buffers=%u audioFail=%d drops=%u rc=%d\n",
          text,stage,v.s.page,v.s.step,v.s.phase,v.thumbs.size(),v.e.frames.load(),v.drawn,v.e.samples.load(),v.e.sound.played.load(),int(v.e.sound.failed.load()),v.e.sound.drops.load(),v.e.error.load());
        fflush(logFile);
    };
    auto done=[&](bool pass){record(pass?"PASS":"FAIL");testing=false;fclose(logFile);PostMessage(v.win,WM_CLOSE,0,0);};
    if(!entered)entered=now;
    if(now-entered>16000||v.e.error){done(false);return;}
    switch(stage){
    case 0:
        if(!v.frame||v.thumbs.size()<min(5u,v.visible)||v.s.page!=1)return;
        for(auto& it:v.thumbs)if(!it.second){done(false);return;}
        v.act(Jump,2);break;
    case 1:if(v.s.page!=2)return;v.key(VK_RIGHT);break;
    case 2:if(v.s.step!=1||v.s.phase!=DS_IDLE)return;v.key(VK_LEFT);break;
    case 3:if(v.s.step!=0||v.s.page!=2)return;v.act(Jump);v.key('5');v.key(VK_RETURN);break;
    case 4:if(v.s.page!=5)return;
        if(clickTest){
            auto b=v.canvas;
            v.pointer((b.left+(b.right-b.left)*354/640)*v.scale,(b.top+(b.bottom-b.top)*189/360)*v.scale,true);
        } else v.key(VK_RIGHT);
        break;
    case 5:{
        auto items=v.e.media();
        static int sub=0;
        static int64_t fixed=0,other=0;
        if(items.size()==2){
            if(sub==0){
                if(v.s.position_us<330000)return;
                if(!any_of(v.hits.begin(),v.hits.end(),[](auto& hit){return hit.op==Objects;})){done(false);return;}
                v.controlObject(items[0],DS_HOLD);sub++;return;
            }
            if(sub==1){
                if(items[0].phase!=DS_HELD)return;
                fixed=items[0].position_us;other=items[1].position_us;sub++;return;
            }
            if(sub==2){
                if(items[1].position_us-other<320000)return;
                if(items[0].position_us!=fixed){done(false);return;}
                v.controlObject(items[0],DS_CONTINUE);v.controlObject(items[1],6);sub++;return;
            }
            if(sub==3){
                if(items[0].phase!=DS_RUNNING||items[1].gain!=.5f)return;
                record("OBJECT_PASS");sub++;
            }
        }
        if(v.s.position_us<1200000)return;v.key(VK_SPACE);break;
    }
    case 6:if(v.s.phase!=DS_PAUSED)return;
        audioBefore=v.e.samples;videoBefore=v.e.frames;renderBefore=v.drawn;posBefore=v.s.position_us;break;
    case 7:if(now-entered<750)return;
        if(audioBefore!=v.e.samples||videoBefore!=v.e.frames||posBefore!=v.s.position_us){done(false);return;}
        v.key(VK_SPACE);break;
    case 8:if(v.s.position_us<(clickTest?2200000:3000000))return;
        if(v.drawn<=renderBefore||v.e.samples<=audioBefore){done(false);return;}
        v.key(VK_HOME);break;
    case 9:if(v.s.page!=1)return;audioBefore=v.e.samples;videoBefore=v.e.frames;break;
    case 10:if(now-entered<400)return;
        done(v.e.sound.played>0&&!v.e.sound.failed&&!v.e.sound.drops&&videoBefore==v.e.frames&&audioBefore==v.e.samples);return;
    }
    record("STEP");++stage;entered=now;
}
static LRESULT CALLBACK proc(HWND h,UINT msg,WPARAM w,LPARAM l){
    switch(msg){
    case WM_CREATE:return v.init(h)?0:-1;
    case WM_GETMINMAXINFO:{
        auto m=(MINMAXINFO*)l;auto dpi=GetDpiForWindow(h);
        m->ptMinTrackSize={MulDiv(870,dpi,96),MulDiv(556,dpi,96)};return 0;}
    case WM_DISPLAYCHANGE:
        if(v.win){
            v.displayChanged();
            if(v.e.sound.failed||v.e.sound.lost)v.e.sound.requestRepair(true);
        }
        return 0;
    case WM_POWERBROADCAST:
        if(w==PBT_APMSUSPEND)v.e.send({SuspendPlayback});
        if(w==PBT_APMRESUMEAUTOMATIC||w==PBT_APMRESUMESUSPEND){
            v.e.send({WakePlayback});v.displayChanged();
        }
        return TRUE;
    case WM_SIZE:if(v.win&&w!=SIZE_MINIMIZED)v.resize();return 0;
    case WM_DPICHANGED:{auto r=(RECT*)l;SetWindowPos(h,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);v.resize();return 0;}
    case WM_PAINT:v.paint();return 0;
    case WM_ERASEBKGND:return 1;
    case WM_MOUSEMOVE:case WM_LBUTTONDOWN:{
        if(!v.tracking){TRACKMOUSEEVENT tr{sizeof(tr),TME_LEAVE,h};TrackMouseEvent(&tr);v.tracking=true;}
        v.pointer(float(GET_X_LPARAM(l)),float(GET_Y_LPARAM(l)),msg==WM_LBUTTONDOWN);return 0;}
    case WM_MOUSELEAVE:v.tracking=false;v.mx=v.my=-1;v.invalidate();return 0;
    case WM_MOUSEWHEEL:
        if(GET_WHEEL_DELTA_WPARAM(w)>0)v.first=max(1u,v.first-1);else ++v.first;
        v.clampScroll();v.update();return 0;
    case WM_KEYDOWN:if(!(l&(1LL<<30))||w==VK_BACK)v.key(int(w));return 0;
    case WM_DROPFILES:{
        HDROP drop=(HDROP)w;wchar_t path[32768]{};
        if(DragQueryFile(drop,0,path,32768))v.open(path);
        DragFinish(drop);return 0;}
    case FrameMsg: v.receive();if(v.newFrame)++v.e.skipped;v.newFrame=true;if(soak.log)v.paint();return 0;
    case StatusMsg:case WM_TIMER:v.update();if(msg==WM_TIMER){verify();soak.tick();}return 0;
    case WM_DESTROY:KillTimer(h,1);v.e.shutdown();PostQuitMessage(0);return 0;
    }
    return DefWindowProc(h,msg,w,l);
}
int WINAPI wWinMain(HINSTANCE inst,HINSTANCE,LPWSTR,int show){
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    WNDCLASS wc{};wc.lpfnWndProc=proc;wc.hInstance=inst;wc.hCursor=LoadCursor(nullptr,IDC_ARROW);
    wc.lpszClassName=L"DeckPreviewWin";wc.hIcon=LoadIcon(nullptr,IDI_APPLICATION);
    RegisterClass(&wc);
    int dpi=GetDpiForSystem();
    HWND hwnd=CreateWindow(wc.lpszClassName,L"Deck Preview",WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,
        min(MulDiv(1280,dpi,96),GetSystemMetrics(SM_CXSCREEN)-40),min(MulDiv(820,dpi,96),GetSystemMetrics(SM_CYSCREEN)-74),
        nullptr,nullptr,inst,nullptr);
    if(!hwnd)return 1;
    int argc;auto argv=CommandLineToArgvW(GetCommandLine(),&argc);
    if(argc==3&&(Str(argv[2])==L"--smoke"||Str(argv[2])==L"--click-smoke")){testing=true;clickTest=Str(argv[2])==L"--click-smoke";v.e.sound.mute();}
    if(argc==3&&(Str(argv[2])==L"--bench"||Str(argv[2])==L"--jumps"||Str(argv[2])==L"--continuous"||Str(argv[2])==L"--stall"||Str(argv[2])==L"--jump-check"||Str(argv[2])==L"--loop-check"))soak.init(argv[2],argv[1]);
    if(argc>1)v.open(argv[1]);LocalFree(argv);
    ShowWindow(hwnd,show);UpdateWindow(hwnd);
    MSG msg;while(GetMessage(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessage(&msg);}
    v.resetTarget();CoUninitialize();return 0;
}
