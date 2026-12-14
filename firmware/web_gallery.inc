// Included after the backend and shared SPI lock in main.cpp.
extern const char html_start[] asm("_binary_web_index_html_start");
extern const char html_end[] asm("_binary_web_index_html_end");
extern const char js_start[] asm("_binary_web_app_js_start");
extern const char js_end[] asm("_binary_web_app_js_end");
extern const char css_start[] asm("_binary_web_style_css_start");
extern const char css_end[] asm("_binary_web_style_css_end");

static uint32_t web_revision=1;
static String settings_json() {
    const auto s=backend.settings();
    char data[160];
    snprintf(data,sizeof data,R"({"brightness":%u,"volume":%u,"filter":%u,"shakal":%u,"muted":%s,"date_stamp":%s})",
        unsigned(s.brightness),unsigned(s.volume),unsigned(s.filter),unsigned(s.shakal),
        s.muted?"true":"false",s.date_stamp?"true":"false");
    return String(data);
}
static void web_error(int code,const char* why){
    server.send(code,"application/json",String("{\"error\":\"")+why+"\"}");
}
static bool update_web_settings(const cJSON* root){
    if(!cJSON_IsObject(root)||cJSON_GetArraySize(root)!=6)return false;
    auto number=[&](const char* key,int minimum,int maximum){
        auto* item=cJSON_GetObjectItemCaseSensitive(root,key);
        return cJSON_IsNumber(item)&&item->valueint==item->valuedouble&&
               item->valueint>=minimum&&item->valueint<=maximum?item->valueint:-1;
    };
    int filter=number("filter",0,5),shakal=number("shakal",0,3);
    int brightness=number("brightness",10,100),volume=number("volume",0,100);
    auto* mute=cJSON_GetObjectItemCaseSensitive(root,"muted");
    auto* date=cJSON_GetObjectItemCaseSensitive(root,"date_stamp");
    if(filter<0||shakal<0||brightness<0||volume<0||!cJSON_IsBool(mute)||!cJSON_IsBool(date))return false;
    Settings next;
    next.filter=static_cast<FilterId>(filter);next.shakal=shakal;
    next.brightness=brightness;next.volume=volume;
    next.muted=cJSON_IsTrue(mute);next.date_stamp=cJSON_IsTrue(date);
    if(next.date_stamp&&!clock_set){web_error(409,"Сначала задайте дату на камере");return true;}
    if(!backend.save_settings(next))web_error(503,"Ошибка сохранения настроек");
    else {++web_revision;server.send(200,"application/json",settings_json());}
    return true;
}
static void gallery_state(){
    // Stream a bounded chunk at a time instead of storing an entire card in RAM.
    BusLock lock;
    File dir;
    if(sd_ok){
        dir=card.open("/DCIM/100MYLO");
        if(!dir||!dir.isDirectory()){web_error(503,"Ошибка чтения карты");return;}
    }
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200,"application/json","");
    String chunk=R"({"version":1,"mode":"wifi","free":null,"clock_valid":)";
    chunk+=clock_set?"true":"false";
    chunk+=",\"revision\":"+String(web_revision);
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
        chunk+='}';
        if(chunk.length()>1024){server.sendContent(chunk);chunk="";delay(1);}
    }
    chunk+="]}";server.sendContent(chunk);server.sendContent("");
}
static void serve_gallery(){
    server.sendHeader("Cache-Control","no-store");
    server.sendHeader("Referrer-Policy","no-referrer");
    server.sendHeader("Content-Security-Policy","default-src 'self'; img-src 'self' blob: data:; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'");
    if(transfer_mode!=Transfer::Wifi||web_prefix.isEmpty()||!server.uri().startsWith(web_prefix)){
        web_error(404,"Сеанс недоступен");return;
    }
    auto path=server.uri().substring(web_prefix.length());
    if(path=="api/settings"&&server.method()==HTTP_PUT){
        if(server.header("If-Match")!=String("\"")+String(web_revision)+"\""){
            web_error(409,"Настройки изменились. Обновите страницу.");return;
        }
        auto body=server.arg("plain");
        if(body.length()>512){web_error(413,"Слишком большой запрос");return;}
        auto* root=cJSON_ParseWithOpts(body.c_str(),nullptr,true);
        if(!update_web_settings(root))web_error(400,"Проверьте настройки");
        cJSON_Delete(root);return;
    }
    if(server.method()!=HTTP_GET){web_error(405,"Недоступная операция");return;}
    if(path=="")server.send_P(200,"text/html; charset=utf-8",html_start,html_end-html_start);
    else if(path=="app.js")server.send_P(200,"application/javascript",js_start,js_end-js_start);
    else if(path=="style.css")server.send_P(200,"text/css",css_start,css_end-css_start);
    else if(path=="api/state")gallery_state();
    else if(path.startsWith("api/photo/")||path.startsWith("api/thumb/")){
        String name=path.substring(10);
        if(!sd_ok||!parse_photo_filename(name.c_str())){web_error(404,"Снимок недоступен");return;}
        BusLock lock;File file=card.open("/DCIM/100MYLO/"+name);
        if(!file||file.isDirectory()){web_error(404,"Нет файла");return;}
        if(path.startsWith("api/thumb/") && file.size() && file.size()<=2*1024*1024){
            // Bound decoded size with JPEGDEC, then free the compressed input before encoding.
            Image small;
            {
                std::vector<uint8_t> data(file.size());
                if(file.read(data.data(),data.size())==data.size())
                    small=decode_small(data.data(),data.size());
            }
            auto reduced=apply_effects(small,Effects{},240);
            if(reduced){
                auto jpeg=encode_jpeg(reduced.image,74);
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
