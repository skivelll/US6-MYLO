// Included once in main.cpp. All operations run on the UI task; USB callbacks
// never enter FAT, change settings or wait for another task.
namespace pc {
using mylo::direct::Wire;
static Wire wire;
static String response;
static File source;
static size_t left=0,hash_left=0;
static mbedtls_sha256_context digest;
static uint32_t hash_started=0;
static uint8_t* chunk=nullptr;
static constexpr size_t block_size=8192;
static constexpr char hello[]="MYLO/2 READY\n";
static constexpr char legacy_hello[]="MYLO/1 READY\n";
static bool legacy_host=false;
static size_t greeting=0;
static bool armed=false, quarantine=false, connected=false;
// Software TX FIFO belongs to this PC transaction. Do not clear an active
// frame or touch the USB stack while the board link gate is closed.
static bool discard_tx=false;
static void discard_pending(){
    if(discard_tx){tud_cdc_write_clear();discard_tx=false;}
}
static uint32_t last_io=0;
static uint32_t revision(){
    auto text=settings_json();
    text+=String(recipe_generation());
    return esp_crc32_le(0,reinterpret_cast<const uint8_t*>(text.c_str()),text.length());
}
struct Sink {
    unsigned availableForWrite(){return tud_cdc_write_available();}
    size_t write(const uint8_t* p,size_t n){
        const auto sent=tud_cdc_write(p,n);
        if(sent)tud_cdc_write_flush();
        return sent;
    }
};
static void clear(){
    if(hash_left){mbedtls_sha256_free(&digest);hash_left=0;}
    wire.reset();armed=false;greeting=0;left=0;
    if(source){BusLock lock;source.close();}
    response="";
}
static void drain(){
    for(unsigned n=0;n<2048 && Serial.available()>0;++n)Serial.read();
}
static void stop(){
    discard_tx=true;
    clear();drain();free(chunk);chunk=nullptr;
    quarantine=tud_cdc_connected();connected=false;
}
static void fail(const char* code){
    response=String("{\"version\":1,\"error\":\"")+code+"\"}";
}
// Last LVGL touch poll. Do not probe the I2C bus from a PC request.
static uint32_t touch_at=0;
static bool touch_seen=false,touch_ok=false;
static void note_touch(bool ok){
    touch_at=millis();touch_seen=true;touch_ok=ok;
}
static uint32_t battery_at=0;
static uint16_t previous_mv=0;
static int previous_percent=-1;
static void note_battery(const PowerStatus& p){
    if(previous_mv&&uint32_t(millis()-battery_at)>=86400000u)previous_mv=0;
    if(!p.available||!p.adc_valid||p.control_error||!p.voltage_is_battery||
       !p.battery_voltage_valid||p.source!=PowerSource::Battery||
       (p.faults_valid&&p.fault_current)||p.charge==ChargeState::Fault)return;
    previous_mv=p.bat_mv;battery_at=millis();
    previous_percent=p.battery_percent_valid?int(p.battery_percent):-1;
}
static void append_health(){
    const auto p=board::power_status();
    const bool adc=p.available&&p.adc_valid&&!p.control_error;
    response+=",\"health\":{\"v\":1";
    auto flag=[](const char* key,bool value){
        response+=key;response+=(value?"true":"false");
    };
    flag(",\"camera\":",camera_ok);
    if(camera_ok)flag(",\"af\":",autofocus_ok);
    flag(",\"audio\":",board::audio_ready());
    if(touch_seen&&uint32_t(millis()-touch_at)<3000)flag(",\"touch\":",touch_ok);
    flag(",\"wifi\":",WiFi.getMode()!=WIFI_OFF);
    response+=",\"heap\":";response+=String(ESP.getFreeHeap());
    response+=",\"psram\":";response+=String(ESP.getFreePsram());
    response+=",\"reset\":";response+=String(unsigned(esp_reset_reason()));
    if(adc&&p.battery_voltage_valid&&p.voltage_is_battery&&p.source==PowerSource::Battery){
        response+=",\"bat_mv\":";response+=String(p.bat_mv);
        if(p.battery_percent_valid){response+=",\"percent\":";response+=String(p.battery_percent);}
    }else if(previous_mv){
        response+=",\"last_mv\":";response+=String(previous_mv);
        response+=",\"age_s\":";response+=String(uint32_t(millis()-battery_at)/1000);
        if(previous_percent>=0){response+=",\"last_percent\":";response+=String(previous_percent);}
    }
    if(adc&&p.usb_voltage_valid){response+=",\"usb_mv\":";response+=String(p.usb_mv);}
    if(adc&&p.charge_current_valid){response+=",\"charge_ma\":";response+=String(p.charge_ma);}
    if(p.available&&!p.control_error){response+=",\"charge\":";response+=String(unsigned(p.usb_charge_state));}
    const float chip=temperatureRead();
    if(isfinite(chip)){response+=",\"chip_c\":";response+=String(chip,1);}
    response+="}";
}
static void list(const cJSON* root){
    auto* off=cJSON_GetObjectItemCaseSensitive(root,"offset");
    if(off&&(!cJSON_IsNumber(off)||off->valueint!=off->valuedouble||off->valueint<0||off->valueint>1000000)){
        fail("invalid");return;
    }
    const unsigned skip=off?off->valueint:0;
    response="{\"version\":1,\"mode\":\"usb\",\"can_set_clock\":true,\"folder\":false,\"sd\":";
    response+=sd_ok?"true":"false";
    if(!skip&&!legacy_host)append_health();
    BusLock lock;
    StorageInfo space=sd_ok?card.space():StorageInfo{};
    response+=",\"clock_valid\":";response+=clock_set?"true":"false";
    response+=",\"revision\":";response+=String(revision());
    response+=",\"recipes\":";response+=recipes::json();
    response+=",\"settings\":";response+=settings_json(legacy_host);
    response+=",\"free\":";
    char amount[32];snprintf(amount,sizeof amount,"%llu",(unsigned long long)space.free_bytes);
    response+=space.state==StorageState::Ready?amount:"null";
    response+=",\"photos\":[";
    unsigned count=0,seen=0;
    bool more=false;
    if(sd_ok){
        FF_DIR dir{};
        const char* album_path="/DCIM/100MYLO";
        const auto opened=card.open_album(&dir);
        if(card.result("pc-opendir",opened,album_path)!=FR_OK){fail("io");return;}
        FILINFO entry{};
        const auto started=millis();
        while(true){
            if(millis()-started>4500){
                const auto closed=f_closedir(&dir);card.result("pc-closedir",closed,album_path);fail("io");return;
            }
            const auto read=f_readdir(&dir,&entry);
            if(card.result("pc-readdir",read,album_path)!=FR_OK){
                const auto closed=f_closedir(&dir);card.result("pc-closedir",closed,album_path);fail("io");return;
            }
            if(!entry.fname[0])break;
            if((entry.fattrib&AM_DIR)||!entry.fsize||entry.fsize>16777216)continue;
            const auto ref=parse_photo_filename(entry.fname);
            if(!ref||seen++<skip)continue;
            if(count==48){more=true;break;}
            const auto date=shoot_date_text(read_shoot_date(ref->number));
            if(count++)response+=',';
            response+="{\"name\":\"";response+=entry.fname;
            response+="\",\"size\":";response+=String((unsigned long)entry.fsize);
            response+=",\"date\":";
            if(date.empty())response+="null";
            else {response+='"';response+=date.c_str();response+='"';}
            response+='}';
        }
        const auto closed=f_closedir(&dir);
        card.result("pc-closedir",closed,album_path);
    }
    response+="],\"next\":";
    if(more)response+=String(skip+count);else response+="null";
    response+='}';
}
static void photo(const cJSON* root){
    auto* item=cJSON_GetObjectItemCaseSensitive(root,"name");
    if(!cJSON_IsString(item)||!parse_photo_filename(item->valuestring)){fail("invalid");return;}
    if(!sd_ok){fail("missing");return;}
    BusLock lock;
    source=card.open(String("/DCIM/100MYLO/")+item->valuestring);
    if(!source||source.isDirectory()||!source.size()||source.size()>16777216){
        source.close();fail("missing");return;
    }
    // Pass one hashes from the read-only, exclusively owned card. Pass two
    // streams frames. No allocation proportional to the size of a photograph.
    mbedtls_sha256_init(&digest);
    if(mbedtls_sha256_starts_ret(&digest,0)!=0){
        mbedtls_sha256_free(&digest);source.close();fail("io");return;
    }
    hash_started=millis();hash_left=source.size();
    response="{\"version\":1,\"name\":\"";response+=item->valuestring;
    response+="\",\"size\":";response+=String((unsigned long)hash_left);
    response+=",\"sha256\":\"";
    message="Проверяем файл";
}
// One SD read per loop, so touch, power and cancellation keep running.
static void hash_tick(){
    const auto part=std::min(hash_left,block_size);
    BusLock lock;
    bool ok=millis()-hash_started<30000 && source.read(chunk,part)==part &&
            mbedtls_sha256_update_ret(&digest,chunk,part)==0;
    if(ok && (hash_left-=part))return;
    uint8_t sha[32];
    ok=ok&&mbedtls_sha256_finish_ret(&digest,sha)==0&&source.seek(0);
    mbedtls_sha256_free(&digest);hash_left=0;
    if(!ok){source.close();fail("io");message="Ошибка чтения";return;}
    left=source.size();message="Передаём фото";
    for(auto b:sha){char hex[3];snprintf(hex,sizeof hex,"%02x",unsigned(b));response+=hex;}
    response+="\"}";
}
static void dispatch(){
    const auto* text=wire.request();
    if(!recipes::bounded(text,wire.request_size())){fail("invalid");return;}
    cJSON* root=cJSON_ParseWithOpts(text,nullptr,true);
    const auto* op=cJSON_GetObjectItemCaseSensitive(root,"op");
    if(!cJSON_IsString(op))fail("invalid");
    else if(!strcmp(op->valuestring,"state"))list(root);
    else if(!strcmp(op->valuestring,"photo"))photo(root);
    else if(!strcmp(op->valuestring,"clock")){
        if(sync_wall_clock(root))response="{\"version\":1,\"clock_valid\":true}";
        else fail("invalid");
    }else if(!strcmp(op->valuestring,"recipe")){
        auto* rev=cJSON_GetObjectItemCaseSensitive(root,"revision");
        if(!cJSON_IsNumber(rev)||rev->valuedouble!=double(revision()))fail("conflict");
        else if(cJSON_GetArraySize(root)!=4)fail("invalid");
        else if(auto* error=update_recipe(root))fail(error);
        else response=String("{\"version\":1,\"recipes\":")+recipes::json()+",\"revision\":"+String(revision())+"}";
    }else if(!strcmp(op->valuestring,"settings")){
        Settings value;
        auto* rev=cJSON_GetObjectItemCaseSensitive(root,"revision");
        if(!cJSON_IsNumber(rev)||rev->valuedouble!=double(revision()))fail("conflict");
        else if(!parse_pc_settings(cJSON_GetObjectItemCaseSensitive(root,"settings"),value))fail("invalid");
        else if(value.date_stamp&&!clock_set)fail("clock_required");
        else if(!backend.save_settings(value))fail("io");
        else {
            ++web_revision;
            response="{\"version\":1,\"settings\":";response+=settings_json(legacy_host);
            response+=",\"revision\":";response+=String(revision());response+='}';
        }
    }else fail("invalid");
    cJSON_Delete(root);
}
static bool tick(bool link){
    if(link)discard_pending();
    if(transfer_mode!=Transfer::Pc){
        if(!quarantine)return false;
        drain();
        if(!tud_cdc_connected())quarantine=false;
        return true;
    }
    if(!link||!tud_cdc_connected()){
        if(connected){
            discard_tx=true;
            if(link)discard_pending();
            legacy_host=false;clear();connected=false;message="ПК отключён.\nОткройте MYLO снова.";
        }
        drain();return true;
    }
    connected=true;
    const auto now=millis();
    if(wire.expire(now)||((armed||greeting)&&now-last_io>6000)){
        discard_tx=true;discard_pending();
        clear();message="Нет ответа ПК.\nПовторите запрос.";
    }
    Sink sink;
    if(greeting){
        const char* greeting_text=legacy_host?legacy_hello:hello;
        const auto greeting_size=legacy_host?sizeof(legacy_hello):sizeof(hello);
        const auto n=std::min(size_t(sink.availableForWrite()),greeting_size-greeting);
        if(n)greeting+=sink.write(reinterpret_cast<const uint8_t*>(greeting_text)+greeting-1,n);
        if(greeting==greeting_size){greeting=0;armed=true;last_io=now;}
        // Retry scheduling already queued bytes even when no further write fits.
        // A flush attempt is not evidence of progress and never extends a deadline.
        tud_cdc_write_flush();
        return true;
    }
    if(hash_left){
        hash_tick();
        if(!hash_left&&!wire.send(wire.sequence(),response.c_str(),response.length(),millis()))clear();
        tud_cdc_write_flush();
        return true;
    }
    if(!wire.busy()&&!left){
        if(source){BusLock lock;source.close();message="ПК подключён";}
        for(unsigned i=0;i<256&&Serial.available()>0;++i){
            int c=Serial.read();if(c<0)break;
            last_io=now;
            if(!wire.receiving()&&(c=='Y'||c=='Z')){
                // A line-state transition can be missed between loop ticks.
                // A new challenge is an explicit session boundary: discard
                // bytes left by the completed exchange before emitting READY.
                discard_tx=true;
                discard_pending();
                clear();legacy_host=c=='Y';greeting=1;message="ПК подключён";break;
            }
            if(armed&&wire.feed(uint8_t(c),now)){
                armed=false;dispatch();
                if(!hash_left&&!wire.send(wire.sequence(),response.c_str(),response.length(),millis()))clear();
                break;
            }
        }
    }
    if(!wire.busy()&&left){
        const auto part=std::min(left,block_size);
        bool ok;
        {BusLock lock;ok=source.read(chunk,part)==part;}
        if(!ok||!wire.send(wire.sequence(),chunk,part,millis())){
            clear();message="Ошибка передачи";return true;
        }
        left-=part;
    }
    // Retry scheduling already queued bytes even when no further write fits.
    // A flush attempt is not evidence of progress and never extends a deadline.
    tud_cdc_write_flush();
    // Let the other core drain short FIFO bursts. Bound both the service
    // interval and the time spent waiting for any sign of host progress.
    const auto start=micros();
    auto progress=start;
    while(wire.busy()&&micros()-start<2000){
        if(wire.pump(sink,millis(),1024))progress=micros();
        else if(micros()-progress>=150)break;
        else taskYIELD();
    }
    return true;
}
}
bool BoardBackend::start_pc(){
    grid::invalidate(false);
    if(transfer_mode!=Transfer::None||capture_busy()||held_frame||board::power_charge_test_active()||board::wifi_scan_active()){
        message="Камера занята";return false;
    }
    PowerWorkGuard work;
    if(!work.ok){message="Передача недоступна";return false;}
    pc::chunk=static_cast<uint8_t*>(ps_malloc(pc::block_size));
    if(!pc::chunk){message="Не хватает памяти";return false;}
    pc::clear();pc::drain();pc::quarantine=false;pc::discard_tx=true;
    transfer_mode=Transfer::Pc;transfer_power_work=true;work.retain();
    message="ПК по USB\nОткройте MYLO\nна компьютере.";
    return true;
}
