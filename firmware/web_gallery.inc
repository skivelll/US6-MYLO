// Included after the backend and shared SPI lock in main.cpp.
#include "photo_delete_http.hpp"
#if MYLO_DIAGNOSTICS && MYLO_SLEEP_R9_TRACE && MYLO_SLEEP_R9_WIFI_EXPORT
#include "mylo/sleep_wake_export.hpp"
#include <memory>
#include <new>
#endif
extern const char html_start[] asm("_binary_web_index_html_start");
extern const char html_end[] asm("_binary_web_index_html_end");
extern const char js_start[] asm("_binary_web_app_js_start");
extern const char js_end[] asm("_binary_web_app_js_end");
extern const char css_start[] asm("_binary_web_style_css_start");
extern const char css_end[] asm("_binary_web_style_css_end");

extern const char splash_start[] asm("_binary_web_splash_js_start");
extern const char splash_end[] asm("_binary_web_splash_js_end");
extern const char sounds_start[] asm("_binary_web_sounds_js_start");
extern const char sounds_end[] asm("_binary_web_sounds_js_end");
extern const char touch_icon_start[] asm("_binary_web_apple_touch_icon_png_start");
extern const char touch_icon_end[] asm("_binary_web_apple_touch_icon_png_end");
#if MYLO_DIAGNOSTICS
extern const char debugging_mobile_html_start[] asm("_binary_web_debugging_mobile_html_start");
extern const char debugging_mobile_html_end[] asm("_binary_web_debugging_mobile_html_end");
extern const char debugging_mobile_js_start[] asm("_binary_web_debugging_mobile_js_start");
extern const char debugging_mobile_js_end[] asm("_binary_web_debugging_mobile_js_end");
extern const char debugging_mobile_adapter_start[] asm("_binary_web_debugging_mobile_adapter_js_start");
extern const char debugging_mobile_adapter_end[] asm("_binary_web_debugging_mobile_adapter_js_end");
extern const char debugging_mobile_css_start[] asm("_binary_web_debugging_mobile_css_start");
extern const char debugging_mobile_css_end[] asm("_binary_web_debugging_mobile_css_end");
extern const char debugging_mobile_fetch_adapter_start[] asm("_binary_web_debugging_mobile_fetch_adapter_js_start");
extern const char debugging_mobile_fetch_adapter_end[] asm("_binary_web_debugging_mobile_fetch_adapter_js_end");
extern const char debugging_mobile_bootstrap_start[] asm("_binary_web_debugging_mobile_bootstrap_js_start");
extern const char debugging_mobile_bootstrap_end[] asm("_binary_web_debugging_mobile_bootstrap_js_end");
#endif
static uint32_t web_revision=esp_random();
static const char* update_recipe(const cJSON* root){
    unsigned slot; Recipe value;
    if(!recipes::parse(root,slot,value))return "invalid";
    const auto& old=recipe_bank().slots[slot];
    if(!strcmp(old.name,value.name)&&old.base==value.base&&!memcmp(old.p,value.p,4))return nullptr;
    auto current=backend.settings();
    // Commit Clean before removing its active slot. A reset between the
    // writes can only leave Clean selected with the old recipe still intact.
    if(!value.name[0]&&int(current.filter)==int(6+slot)){
        current.filter=FilterId::Clean;
        if(!backend.save_settings(current))return "io";
        ++web_revision;
    }
    if(!recipes::store(slot,value))return "io";
    ++web_revision;
    return nullptr;
}
static String settings_json(bool legacy=false) {
    const auto s=backend.settings();
    char data[208];
    const auto length=snprintf(data,sizeof data,R"({"brightness":%u,"volume":%u,"filter":%u,"shakal":%u,"muted":%s,"date_stamp":false)",
        unsigned(s.brightness),unsigned(s.volume),unsigned(s.filter),unsigned(s.shakal),
        s.muted?"true":"false");
    if(legacy){data[length]='}';data[length+1]='\0';}
    else snprintf(data+length,sizeof data-length,R"(,"shutter_sound":%u,"charge_sound":%u})",
        unsigned(s.shutter_sound),unsigned(s.charge_sound));
    return String(data);
}
static void web_error(int code,const char* why){
    server.send(code,"application/json; charset=utf-8",String("{\"error\":\"")+why+"\"}");
}
static bool parse_pc_settings(const cJSON* root,Settings& next){
    if(!cJSON_IsObject(root))return false;
    const bool legacy=cJSON_GetArraySize(root)==6;
    if(!legacy&&cJSON_GetArraySize(root)!=8)return false;
    auto number=[&](const char* key,int minimum,int maximum){
        auto* item=cJSON_GetObjectItemCaseSensitive(root,key);
        return cJSON_IsNumber(item)&&item->valueint==item->valuedouble&&
               item->valueint>=minimum&&item->valueint<=maximum?item->valueint:-1;
    };
    int filter=number("filter",0,9),shakal=number("shakal",0,3);
    if(!filter_name(static_cast<FilterId>(filter)))return false;
    int brightness=number("brightness",10,100),volume=number("volume",0,100);
    int shutter_sound=number("shutter_sound",0,7),charge_sound=number("charge_sound",0,7);
    auto* mute=cJSON_GetObjectItemCaseSensitive(root,"muted");
    auto* date=cJSON_GetObjectItemCaseSensitive(root,"date_stamp");
    if(filter<0||shakal<0||brightness<0||volume<0||!cJSON_IsBool(mute)||!cJSON_IsBool(date))return false;
    if(!legacy&&(shutter_sound<0||charge_sound<0))return false;
    next=backend.settings();
    if(!legacy){next.shutter_sound=shutter_sound;next.charge_sound=charge_sound;}
    next.filter=static_cast<FilterId>(filter);next.shakal=shakal;
    next.brightness=brightness;next.volume=volume;
    next.muted=cJSON_IsTrue(mute);next.date_stamp=false; // legacy input accepted but never enables date stamps
    return true;
}
static bool update_web_settings(const cJSON* root){
    Settings next;
    if(!parse_pc_settings(root,next))return false;
    if(!backend.save_settings(next))web_error(503,"Ошибка сохранения настроек");
    else {++web_revision;server.send(200,"application/json",settings_json());}
    return true;
}
static void gallery_state(){
    // Stream a bounded chunk at a time instead of storing an entire card in RAM.
    sdboard::Lease readLease;
    if(sd_ok&&!readLease.acquire(sdboard::service,sdboard::Scene::Wifi)){web_error(503,"SD занята");return;}
    BusLock lock;
    File dir;
    if(sd_ok){
        dir=card.open("/DCIM/100MYLO");
        if(!dir||!dir.isDirectory()){web_error(503,"Ошибка чтения карты");return;}
    }
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200,"application/json","");
    String chunk=R"({"version":1,"mode":"wifi","mobile_put_v2":1,"free":null,"clock_valid":false,"can_set_clock":false,"revision":)";
    chunk+=String(web_revision);
    chunk+=",\"recipes\":"+recipes::json();
    chunk+=",\"sd\":";chunk+=sd_ok?"true":"false";
    chunk+=",\"settings\":"+settings_json()+",\"photos\":[";
    bool first=true;
    while(dir&&server.client().connected()){
        File f=dir.openNextFile();
        if(!f)break;
        if(f.isDirectory())continue;
        String name=f.name();name=name.substring(name.lastIndexOf('/')+1);
        auto ref=parse_photo_filename(name.c_str());
        if(!ref)continue;
        auto size=f.size();f.close();
        auto date=shoot_date_text(read_shoot_date(ref->number));
        if(!first)chunk+=',';
        first=false;
        chunk+="{\"name\":\""+name+"\",\"size\":"+String(size)+",\"date\":";
        if(date.empty())chunk+="null";
        else {chunk+='\"';chunk+=date.c_str();chunk+='\"';}
        if(gallery_sensor_raw(*ref))chunk+=",\"sensor_raw\":true";
        chunk+='}';
        if(chunk.length()>1024){server.sendContent(chunk);chunk="";delay(1);}
    }
    chunk+="]}";server.sendContent(chunk);server.sendContent("");
}
static bool allow_gallery_request(){
    server.sendHeader("Cache-Control","no-store");
    server.sendHeader("Referrer-Policy","no-referrer");
    server.sendHeader("Content-Security-Policy","default-src 'self'; img-src 'self' blob: data:; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'");
    if(transfer_mode!=Transfer::Wifi||WiFi.getMode()!=WIFI_AP||
       !(server.client().localIP()==gallery_ap_ip)){
        web_error(404,"Сеанс недоступен");return false;
    }
    // Use collected headers: this WebServer version keeps stale hostHeader() values.
    const auto host=server.header("Host"), expected=gallery_ap_ip.toString();
    if(host!=expected&&host!=expected+":80"){
        web_error(421,"Unexpected Host");return false;
    }
    if(server.method()!=HTTP_GET){
        const auto origin=server.header("Origin"), site=server.header("Sec-Fetch-Site");
        const auto expected_origin=String("http://")+expected;
        if((!origin.isEmpty()&&origin!=expected_origin&&origin!=expected_origin+":80")||
           (!site.isEmpty()&&site!="same-origin")){
            web_error(403,"Cross-origin request rejected");return false;
        }
    }
    return true;
}
static void serve_gallery(){
    if(!allow_gallery_request())return;
    const auto uri=server.uri();
    if(!uri.startsWith("/")){web_error(404,"Not found");return;}
    const auto path=uri.substring(1);
#if MYLO_DIAGNOSTICS && MYLO_SLEEP_R9_TRACE && MYLO_SLEEP_R9_WIFI_EXPORT
    if(path=="debugging-sleep-r9.txt"){
        // allow_gallery_request above must pass first; never start AP/session here.
        const auto origin=server.header("Origin"),site=server.header("Sec-Fetch-Site");
        const auto expected=String("http://")+gallery_ap_ip.toString(),expected_port=expected+":80";
        const int code=mylo::wake_export::request_status(server.method()==HTTP_GET,server.args(),
            origin.c_str(),site.c_str(),expected.c_str(),expected_port.c_str());
        if(code!=200){web_error(code,"R9 request denied");return;}
        std::unique_ptr<char[]> body(new(std::nothrow) char[mylo::wake_export::capacity]);
        if(!body){web_error(503,"R9 memory unavailable");return;}
        const auto n=board::sleep_trace_text(body.get(),mylo::wake_export::capacity);
        if(!n){web_error(503,"R9 response overflow");return;}
        server.sendHeader("X-Content-Type-Options","nosniff");
        server.setContentLength(n);
        server.send(200,"text/plain; charset=utf-8","");
        server.sendContent(body.get(),n);
        return;
    }
#endif
#if MYLO_DIAGNOSTICS
    if(path=="debugging-mobile"){
        if(server.method()!=HTTP_GET){web_error(405,"Недоступная операция");return;}
        server.send_P(200,"text/html; charset=utf-8",debugging_mobile_html_start,debugging_mobile_html_end-debugging_mobile_html_start);return;
    }
    if(path=="debugging-mobile.js"){
        if(server.method()!=HTTP_GET){web_error(405,"Недоступная операция");return;}
        server.send_P(200,"application/javascript",debugging_mobile_js_start,debugging_mobile_js_end-debugging_mobile_js_start);return;
    }
    if(path=="debugging-mobile-adapter.js"){
        if(server.method()!=HTTP_GET){web_error(405,"Недоступная операция");return;}
        server.send_P(200,"application/javascript",debugging_mobile_adapter_start,debugging_mobile_adapter_end-debugging_mobile_adapter_start);return;
    }
    if(path=="debugging-mobile-fetch-adapter.js"){
        if(server.method()!=HTTP_GET){web_error(405,"Недоступная операция");return;}
        server.send_P(200,"application/javascript",debugging_mobile_fetch_adapter_start,debugging_mobile_fetch_adapter_end-debugging_mobile_fetch_adapter_start);return;
    }
    if(path=="debugging-mobile-bootstrap.js"){
        if(server.method()!=HTTP_GET){web_error(405,"Недоступная операция");return;}
        server.send_P(200,"application/javascript",debugging_mobile_bootstrap_start,debugging_mobile_bootstrap_end-debugging_mobile_bootstrap_start);return;
    }
    if(path=="debugging-mobile.css"){
        if(server.method()!=HTTP_GET){web_error(405,"Недоступная операция");return;}
        server.send_P(200,"text/css",debugging_mobile_css_start,debugging_mobile_css_end-debugging_mobile_css_start);return;
    }
#endif
    if(path=="api/recipe"&&server.method()==HTTP_PUT){
        if(server.header("If-Match")!=String("\"")+String(web_revision)+"\""){
            web_error(409,"Обновите список фильтров");return;
        }
        const String body=server.arg("plain");
        if(body.length()>512||!recipes::bounded(body.c_str(),body.length())){
            web_error(400,"Проверьте рецепт");return;
        }
        auto* root=cJSON_ParseWithOpts(body.c_str(),nullptr,true);
        const char* error=cJSON_IsObject(root)&&cJSON_GetArraySize(root)==2?update_recipe(root):"invalid";
        cJSON_Delete(root);
        if(error){web_error(!strcmp(error,"io")?503:400,"Не удалось сохранить рецепт");return;}
        server.send(200,"application/json",String("{\"version\":1,\"recipes\":")+recipes::json()+",\"revision\":"+String(web_revision)+"}");
        return;
    }
    if(path=="api/clock"&&server.method()==HTTP_PUT){
        web_error(405,"CLOCK_UNAVAILABLE");return;
    }
    if(path=="api/settings"&&server.method()==HTTP_PUT){
        if(server.header("If-Match")!=String("\"")+String(web_revision)+"\""){
            web_error(409,"Настройки изменились. Обновите страницу.");return;
        }
        auto body=server.arg("plain");
        if(body.length()>512){web_error(413,"Слишком большой запрос");return;}
        if(!recipes::bounded(body.c_str(),body.length())){web_error(400,"Проверьте настройки");return;}
        auto* root=cJSON_ParseWithOpts(body.c_str(),nullptr,true);
        if(!update_web_settings(root))web_error(400,"Проверьте настройки");
        cJSON_Delete(root);return;
    }
    if(path.startsWith("api/edit/")&&server.method()==HTTP_PUT){
        web_error(409,"UPGRADE_REQUIRED");return;
    }
    if(path.startsWith("api/v1/photos/")){
        // Same dispatcher/board Runtime as direct CDC; disabled until an
        // independently qualified board backend admits the mount.
        const String origin=server.header("Origin"), expected=String("http://")+gallery_ap_ip.toString();
        const auto body=server.arg("plain"), action=path.substring(14), session=server.header("X-MYLO-Session");
        sdboard::refreshBoundary(WiFi.getMode()==WIFI_AP&&WiFi.softAPIP()==gallery_ap_ip);
        const auto result=sdboard::service.dispatcher.http({{action.c_str(),action.length()},
            {body.c_str(),body.length()},{session.c_str(),session.length()},
            server.method()==HTTP_POST,origin==expected||origin==expected+":80",
            server.header("Content-Type")=="application/json"});
        server.send(result.status,"application/json; charset=utf-8",result.json.c_str());return;
    }
    if(path=="api/photo_caps"&&server.method()==HTTP_GET){
        server.send(200,"application/json",R"({"photo_mutations":0})");return;
    }
    if(server.method()!=HTTP_GET){web_error(405,"Недоступная операция");return;}
    if(path=="")server.send_P(200,"text/html; charset=utf-8",html_start,html_end-html_start);
    else if(path=="splash.js")server.send_P(200,"application/javascript",splash_start,splash_end-splash_start);
    else if(path=="sounds.js")server.send_P(200,"application/javascript",sounds_start,sounds_end-sounds_start);
    else if(path=="app.js")server.send_P(200,"application/javascript",js_start,js_end-js_start);
    else if(path=="style.css")server.send_P(200,"text/css",css_start,css_end-css_start);
    else if(path=="apple-touch-icon.png")server.send_P(200,"image/png",touch_icon_start,touch_icon_end-touch_icon_start);
    else if(path=="api/state")gallery_state();
    else if(path.startsWith("api/photo/")||path.startsWith("api/thumb/")){
        String name=path.substring(10);
        if(!sd_ok||!parse_photo_filename(name.c_str())){web_error(404,"Снимок недоступен");return;}
        sdboard::Lease readLease(sdboard::service,sdboard::Scene::Wifi);
        if(!readLease){web_error(503,"SD занята");return;}
        BusLock lock;File file=card.open("/DCIM/100MYLO/"+name);
        if(!file||file.isDirectory()){web_error(404,"Нет файла");return;}
        if(path.startsWith("api/thumb/") && file.size() && file.size()<=2*1024*1024){
            // Bound decoded size with JPEGDEC, then free the compressed input before encoding.
            Image small;
            bool upright=false;
            {
                std::vector<uint8_t> data(file.size());
                if(file.read(data.data(),data.size())==data.size()){
                    // Our upright derivatives have a minimal IFD. Preserve its
                    // orientation. Let the browser handle foreign EXIF intact.
                    for(size_t i=2;i+4<=data.size()&&data[i]==0xff;){
                        if(data[i+1]==0xda||data[i+1]==0xd9)break;
                        const size_t len=256*data[i+2]+data[i+3];
                        if(len<2||len>data.size()-i-2)break;
                        if(data[i+1]==0xe1&&len>=8&&!memcmp(&data[i+4],"Exif\0\0",6)){
                            upright=len+2==sizeof upright_exif&&!memcmp(&data[i],upright_exif,sizeof upright_exif);
                            if(!upright){
                                if(!file.seek(0)){web_error(503,"Ошибка чтения");return;}
                                server.streamFile(file,"image/jpeg");return;
                            }
                            break;
                        }
                        i+=len+2;
                    }
                    small=decode_small(data.data(),data.size());
                }
            }
            auto reduced=apply_effects(small,Effects{},240);
            if(reduced){
                auto jpeg=encode_jpeg(reduced.image,74,upright);
                if(jpeg){
                    server.send_P(200,"image/jpeg",reinterpret_cast<const char*>(jpeg.bytes.data()),jpeg.bytes.size());
                    return;
                }
            }
            if(!file.seek(0)){web_error(503,"Ошибка чтения");return;}
        }
        server.streamFile(file,"image/jpeg");
    }else web_error(404,"Нет страницы");
}
