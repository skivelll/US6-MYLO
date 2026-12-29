#pragma once
#include <lvgl.h>
#include <algorithm>
#include <cstdint>

// Lightweight original line art: no bitmaps, per-frame allocation or global timer.
namespace mylo {
namespace loader_detail {
struct State { bool large; int phase = 0; };
constexpr std::uint32_t ink = 0x251d26;
struct Painter {
    lv_draw_ctx_t* ctx;
    lv_coord_t x, y;
    void rect(int l,int t,int r,int b,std::uint32_t color,int radius=0,int border=0) {
        lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
        d.bg_color=lv_color_hex(color); d.bg_opa=LV_OPA_COVER;
        d.radius=radius; d.border_width=border; d.border_color=lv_color_hex(ink);
        lv_area_t a{lv_coord_t(x+l),lv_coord_t(y+t),lv_coord_t(x+r),lv_coord_t(y+b)};
        lv_draw_rect(ctx,&d,&a);
    }
    void line(int x1,int y1,int x2,int y2,int width,std::uint32_t color=ink,lv_opa_t opa=LV_OPA_COVER) {
        lv_draw_line_dsc_t d; lv_draw_line_dsc_init(&d); d.color=lv_color_hex(color);
        d.width=width; d.round_start=1; d.round_end=1; d.opa=opa;
        lv_point_t a{lv_coord_t(x+x1),lv_coord_t(y+y1)},b{lv_coord_t(x+x2),lv_coord_t(y+y2)};
        lv_draw_line(ctx,&d,&a,&b);
    }
    void triangle(int x1,int y1,int x2,int y2,int x3,int y3,std::uint32_t color) {
        lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d); d.bg_color=lv_color_hex(color);
        lv_point_t p[]{{lv_coord_t(x+x1),lv_coord_t(y+y1)},{lv_coord_t(x+x2),lv_coord_t(y+y2)},{lv_coord_t(x+x3),lv_coord_t(y+y3)}};
        lv_draw_polygon(ctx,&d,p,3);
    }
};
inline void draw(lv_event_t* e) {
    auto* object=lv_event_get_target(e);
    auto* s=static_cast<State*>(lv_event_get_user_data(e));
    if(lv_event_get_code(e)==LV_EVENT_DELETE) {
        lv_anim_del(object,nullptr); delete s; return;
    }
    if(lv_event_get_code(e)!=LV_EVENT_DRAW_MAIN) return;
    lv_area_t a; lv_obj_get_coords(object,&a);
    Painter p{lv_event_get_draw_ctx(e),a.x1,a.y1};
    if(s->large) {
        // Shoulders, pointed ears and rounded face. White fill keeps it legible on pink.
        p.rect(54,117,131,153,0xfffafc,27,5);
        p.triangle(32,68,36,22,78,48,ink);
        p.triangle(105,47,143,21,149,78,ink);
        p.triangle(38,65,41,32,72,51,0xfffafc);
        p.triangle(111,51,139,31,142,75,0xfffafc);
        p.rect(29,43,153,132,0xfffafc,44,5);
        p.line(33,60,39,35,5,0xfffafc); p.line(140,36,146,60,5,0xfffafc);
        // Tiny solemn eyes; the cigar is deliberately much too large.
        p.rect(61,80,69,94,ink,4); p.rect(111,80,119,94,ink,4);
        p.rect(86,97,98,105,0xe8c2d3,5,2);
        p.line(24,89,43,91,4); p.line(22,103,42,100,4); p.line(29,117,45,109,4);
        p.line(139,90,161,87,4); p.line(140,100,162,102,4);
        p.line(72,137,72,151,4); p.line(112,137,112,151,4);
        // Bow with three rounded lobes and an oversized centre knot.
        p.rect(112,27,135,53,0xa52c60,8,4);
        p.rect(142,25,165,53,0xe8c2d3,8,4);
        p.rect(128,34,148,55,0xf2d2e0,10,4);
    }
    const int left=s->large?101:2;
    const int top=s->large?108:10;
    const int length=s->large?92:38;
    const int height=s->large?22:8;
    const int remaining=std::max(s->large?16:7,length-(length-(s->large?16:7))*s->phase/1000);
    const int end=left+remaining;
    p.rect(left,top,end,top+height,s->large?0xc18b69:0xbc805c,height/2,s->large?3:1);
    if(remaining>(s->large?32:16)) {
        const int band=left+(s->large?16:6);
        p.rect(band,top+(s->large?3:1),band+(s->large?9:3),top+height-(s->large?3:1),0xf1c6d8,0);
    }
    p.rect(end-(s->large?6:3),top+(s->large?3:1),end-1,top+height-(s->large?3:1),
           (s->phase/100)%2?0xeb705d:0xffb077,s->large?3:1);
    // Smoke drifts upwards without moving the cigar. No more than two wisps.
    const int rise=(s->phase%250)*(s->large?17:5)/250;
    const int drift=(s->phase/125)%2?2:-2;
    const lv_opa_t opacity=lv_opa_t(190-(s->phase%250)*120/250);
    p.line(end-1,top-4-rise,end+drift,top-10-rise,s->large?3:1,0x806c7a,opacity);
    if(s->large) p.line(end+drift,top-10-rise,end-3,top-17-rise,3,0x806c7a,opacity);
}
inline void animate(void* value,int32_t phase) {
    auto* object=static_cast<lv_obj_t*>(value);
    auto* s=static_cast<State*>(lv_obj_get_user_data(object));
    s->phase=static_cast<int>(phase); lv_obj_invalidate(object);
}
} // namespace loader_detail

// The returned object owns its animation and state; deleting it cancels both.
inline lv_obj_t* create_loader(lv_obj_t* parent,bool large) {
    auto* object=lv_obj_create(parent); lv_obj_remove_style_all(object);
    lv_obj_clear_flag(object,LV_OBJ_FLAG_SCROLLABLE); lv_obj_clear_flag(object,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(object,large?204:44,large?154:22);
    auto* state=new loader_detail::State{large,0};
    lv_obj_set_user_data(object,state);
    lv_obj_add_event_cb(object,loader_detail::draw,LV_EVENT_ALL,state);
    lv_anim_t animation; lv_anim_init(&animation); lv_anim_set_var(&animation,object);
    lv_anim_set_exec_cb(&animation,loader_detail::animate); lv_anim_set_values(&animation,0,1000);
    lv_anim_set_time(&animation,3600); lv_anim_set_path_cb(&animation,lv_anim_path_linear);
    lv_anim_set_repeat_count(&animation,LV_ANIM_REPEAT_INFINITE); lv_anim_set_repeat_delay(&animation,240);
    lv_anim_start(&animation); return object;
}
} // namespace mylo
