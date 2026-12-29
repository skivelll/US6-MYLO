#pragma once
#if !defined(MYLO_DIAGNOSTICS) || !MYLO_DIAGNOSTICS
#define HW_LCD(...)
#else
#define HW_LCD(...) __VA_ARGS__
#include <cstdint>
#include <cstdio>
#include <array>
#ifdef ARDUINO
#include <esp_timer.h>
#endif
namespace mylo::lcdtrace {
using U=std::uint32_t;
#ifdef ARDUINO
inline U now(){return U(esp_timer_get_time());}
#else
inline U simulated=0;
inline U now(){return simulated;}
#endif
// Only called by the UI loop. Times are unsigned deltas, including over wrap.
struct Span {
    U& value; U start=now();
    ~Span(){value+=now()-start;}
};
struct Rect {int x,y,w,h;};
struct Zone {U crc=0,count=0,first=0,last=0;};
struct Mini {U at=0,total=0,decode=0,read=0,paint=0;bool ok=false,hit=false;};
struct Record {
    char kind=0,reason=0;
    U seq=0,click=0,show=0,built=0,preview=0,age=0;
    U guardAt=0,guard=0,release=0,lockAt=0,sdWait=0,space=0,guards=0;
    U first=0,last=0,frames=0,tiles=0,bad=0,dark=0,spi=0,draw=0,crcCost=0;
    U geometry=0,pixels=0,clock=0,repaint=0,firstTiles=0,firstWait=0,firstDraw=0;
    Zone top,right,lateTop,lateRight;
    Rect firstRect{},lastRect{},active{};
    U expected=0,started=0,held=0;
    Mini mini[6]{};
    bool ready=false,inSpace=false,fromClick=false;
};
inline Record r,queued;
// One LVGL display. Cross-check callback counts against completed refreshes,
// including BusyOverlay and live frames outside S/G. Never print under BusLock.
struct FrameAudit {
    U visible=0,dark=0,flushes=0,calls=0,errors=0,slot[2]{};
    U pending=0,writes=0;
    bool expectSecond=false;
    void flush(bool valid,bool second){
        ++pending;++flushes;
        if(!valid){++errors;return;}
        if(second!=expectSecond)++errors;
        expectSecond=!second;
        ++slot[second];
    }
    void written(int x,int y,int w,int h){
        ++calls;++writes;
        if(x||y||w!=240||h!=240)++errors;
    }
    void monitor(U pixels,bool off){
        if(pixels!=57600||pending!=1||writes!=(off?0u:1u))++errors;
        if(off)++dark;else ++visible;
        pending=writes=0;
    }
};
inline FrameAudit fb;
inline U serial=0,lost=0,previewUs=0,previewEnd=0;
inline bool clicked=false;
inline U clickTime=0;
inline Mini* current=nullptr;
struct Storage {
    Storage(){r.inSpace=true;}
    ~Storage(){r.inSpace=false;}
};
struct Click {
    Click(){clicked=true;clickTime=now();}
    ~Click(){clicked=false;}
};
struct Preview {
    bool live; U start=now();
    ~Preview(){if(live){previewEnd=now();previewUs=previewEnd-start;}}
};
inline void finish(char reason){
    if(!r.kind)return;
    if(queued.kind)++lost;
    queued=r;queued.reason=reason;r.kind=0;
}
struct Show {
    explicit Show(char kind){
        const U t=now();finish('X');
        if(!kind)return;
        r=Record{};r.kind=kind;r.seq=++serial;r.click=clicked?clickTime:t;
        r.fromClick=clicked;r.show=t-r.click;r.preview=previewUs;r.age=previewUs?r.click-previewEnd:0;
    }
    ~Show(){if(r.kind){r.built=now()-r.click;r.ready=true;}}
};
struct Thumbnail {
    U t=now();
    Thumbnail(){if(r.kind=='G'&&r.started<6){current=&r.mini[r.started++];current->at=t-r.click;}}
    ~Thumbnail(){if(current){current->total=now()-t;current=nullptr;}}
};
constexpr auto table(){
    std::array<U,256> a{};
    for(U i=0;i<256;++i){U c=i;for(int j=0;j<8;++j)c=(c>>1)^((c&1)?0xedb88320u:0u);a[i]=c;}
    return a;
}
inline constexpr auto lookup=table();
inline U crc(U prior,const void* ptr,unsigned n){
    auto p=static_cast<const unsigned char*>(ptr);U c=~prior;
    while(n--)c=lookup[(c^*p++)&255]^(c>>8);
    return ~c;
}
inline void zone(Zone& z,const unsigned char* p,int n,U at){
    if(!z.count)z.first=at;
    z.last=at;z.count+=n;z.crc=crc(z.crc,p,2*n);
}
// LVGL logical coordinates before turn_tile. Exclude intermediate BusyOverlay flushes.
inline void tile(Rect a,const void* data,bool own){
    if(!r.kind||!r.ready)return;
    const U t=now(),at=t-r.click;
    if(!r.tiles++){r.first=at;r.firstRect=a;}
    r.active=a;
    if(!r.frames)r.lastRect=a;
    if(!own||!data||a.x||a.y||a.w!=240||a.h!=240){++r.bad;return;}
    const auto p=static_cast<const unsigned char*>(data);
    if(!r.frames){r.geometry=crc(r.geometry,&a,sizeof a);r.pixels=crc(r.pixels,p,2*a.w*a.h);}
    for(int y=0;y<a.h;++y){
        const auto row=p+2*y*a.w;
        if(a.y+y<24)zone(r.frames?r.lateTop:r.top,row,a.w,at);
        const int skip=a.x<210?210-a.x:0;
        if(skip<a.w)zone(r.frames?r.lateRight:r.right,row+2*skip,a.w-skip,at);
    }
    r.crcCost+=now()-t;
}
inline void sent(int x,int y,U wait,U duration,bool last){
    if(!r.kind||!r.ready)return;
    const auto a=r.active;
    if(!last||r.tiles!=r.frames+1||x!=240-a.x-a.w||y!=240-a.y-a.h)++r.bad;
    r.spi+=wait;r.draw+=duration;
    if(!last)return;
    const U at=now()-r.click;
    if(!r.frames++){
        r.last=at;r.firstTiles=r.tiles;r.firstWait=r.spi;r.firstDraw=r.draw;
    }
    if(r.clock&&!r.repaint)r.repaint=at;
    for(U i=0;i<r.started;++i)if(!r.mini[i].paint)r.mini[i].paint=at;
    if(r.kind=='G'&&r.started==r.expected)finish('F');
}
template<class Sink> void poll(Sink& sink,bool allowed){
    if(r.kind&&r.ready){
        const U elapsed=now()-r.click;
        if(r.kind=='S'&&r.repaint)finish('F');
        else if(elapsed-r.built>=(r.kind=='S'?2200000u:10000000u))finish('T');
    }
    if(!queued.kind||!allowed||sink.availableForWrite()<1536)return;
    const auto& q=queued;
    static char buf[1024];
    auto a=q.firstRect,b=q.lastRect;
    int n=std::snprintf(buf,sizeof buf,
        "LCD_US %u %c%c event=%d click=%u show=%u built=%u preview=%u/%u guard=%u/%u/%u/%u sd=%u/%u/%u flush=%u/%u frames=%u tiles=%u spi=%u draw=%u crc_us=%u bad=%u dark=%u lost=%u\n"
        "LCD_CRC %u first=%u/%u/%u rect=%d,%d,%d,%d/%d,%d,%d,%d geom=%08x rgb=%08x top=%u:%08x@%u right=%u:%08x@%u clock=%u/%u lateT=%u:%08x@%u lateR=%u:%08x@%u\n"
        "LCD_FB at_poll=%u visible=%u dark=%u flush=%u calls=%u slots=%u/%u errors=%u\n",
        q.seq,q.kind,q.reason,int(q.fromClick),q.click,q.show,q.built,q.preview,q.age,q.guards,q.guardAt,q.guard,q.release,
        q.lockAt,q.sdWait,q.space,q.first,q.last,q.frames,q.tiles,q.spi,q.draw,q.crcCost,q.bad,q.dark,lost,
        q.seq,q.firstTiles,q.firstWait,q.firstDraw,a.x,a.y,a.w,a.h,b.x,b.y,b.w,b.h,q.geometry,q.pixels,q.top.count,q.top.crc,q.top.first,
        q.right.count,q.right.crc,q.right.first,q.clock,q.repaint,q.lateTop.count,q.lateTop.crc,q.lateTop.last,
        q.lateRight.count,q.lateRight.crc,q.lateRight.last,
        now(),fb.visible,fb.dark,fb.flushes,fb.calls,fb.slot[0],fb.slot[1],fb.errors);
    if(n>0&&n<int(sizeof buf))sink.write(reinterpret_cast<const uint8_t*>(buf),n);
    if(q.kind=='G'){
        n=std::snprintf(buf,sizeof buf,"LCD_MINI %u %u/%u held=%u",q.seq,q.started,q.expected,q.held);
        for(U i=0;i<q.started&&n>0&&n<int(sizeof buf);++i){
            const auto& m=q.mini[i];
            n+=std::snprintf(buf+n,sizeof buf-n," %u:%u:%u:%u:%u:%c",m.at,m.read,m.decode,m.total,m.paint,m.ok?(m.hit?'C':'Y'):'E');
        }
        if(n>0&&n+1<int(sizeof buf)){buf[n++]='\n';sink.write(reinterpret_cast<const uint8_t*>(buf),n);}
    }
    queued.kind=0;
}
}
#endif
