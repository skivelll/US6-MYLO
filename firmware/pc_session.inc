// Included once in main.cpp. All operations run on the UI task; USB callbacks
// never enter FAT, change settings or wait for another task.
#include "photo_delete_usb.hpp"
namespace pc {
using mylo::direct::Wire;
static Wire wire;
static_assert(Wire::max_extended_request==mylo::delete_usb::protocol::fastRequest,"PUT v2 frame bound");
// CDC and HTTP share the board's sole dispatcher and physical Runtime facade.
static void revoke_delete(){sdboard::service.dispatcher.disconnect(sdboard::Surface::Cdc);}
static String response;
static File source;
static sdboard::Lease sourceLease;
static void closeSource(){
    // Call only outside BusLock; the helper closes File under BusLock and
    // releases the storage lease after unlocking.
    mylo::closeRetainedSource<BusLock>(source,sourceLease,[]{
        sdboard::service.detach();sd_ok=false;
    });
}
static size_t left=0,hash_left=0;
static mbedtls_sha256_context digest;
static uint32_t hash_started=0;
static uint8_t* chunk=nullptr;
static constexpr size_t block_size=8192;
static constexpr char hello[]="MYLO/2 READY\n";
static constexpr char legacy_hello[]="MYLO/1 READY\n";
static bool legacy_host=false;
static size_t greeting=0;
static bool armed=false, connected=false;
// The event task can observe a DTR-down/unmount boundary even when this
// loop does not sample a disconnected line.
static uint32_t pc_epoch=0;
static bool epoch_drain_pending=false;
static mylo::ConsoleHandoff handoff;
struct HandoffIo {
    uint32_t epoch(){return board::Diagnostics.connection_epoch();}
    bool connected(){return tud_cdc_connected();}
    int available(){return Serial.available();}
    int read(){return Serial.read();}
    uint32_t random_word(){return esp_random();}
    size_t space(){return tud_cdc_write_available();}
    size_t write(const char* p,size_t n){return tud_cdc_write(p,n);}
    void flush(){if(tud_cdc_connected())tud_cdc_write_flush();}
};
// Software TX FIFO belongs to this PC transaction. Do not clear an active
// frame or touch the USB stack while the board link gate is closed.
static bool discard_tx=false;
static void discard_pending(){
    if(discard_tx){tud_cdc_write_clear();discard_tx=false;}
}
static uint32_t last_io=0;
static uint32_t queued_bytes=0,photo_bytes=0,photo_size=0,last_tx_ms=0;
static bool photo_frame=false;
static board::UsbProgress progress() {
    const bool mode=transfer_mode==Transfer::Pc;
    return {mode,mode&&(bool(source)||hash_left||left||wire.busy()||wire.receiving()||greeting||armed),
        queued_bytes,photo_bytes,photo_size,last_tx_ms};
}
static uint32_t revision(){
    auto text=settings_json();
    text+=String(recipe_generation());
    return esp_crc32_le(0,reinterpret_cast<const uint8_t*>(text.c_str()),text.length());
}
struct Sink {
    unsigned availableForWrite(){return tud_cdc_write_available();}
    size_t write(const uint8_t* p,size_t n){
        const auto sent=tud_cdc_write(p,n);
        if(sent){queued_bytes+=sent;last_tx_ms=millis();tud_cdc_write_flush();}
        return sent;
    }
};
static void clear(){
    if(hash_left){mbedtls_sha256_free(&digest);hash_left=0;}
    wire.reset();armed=false;greeting=0;left=0;photo_frame=false;
    if(source||sourceLease)closeSource();
    response="";
}
static void drain(){
    for(unsigned n=0;n<2048 && Serial.available()>0;++n)Serial.read();
}
static void stop(){
    handoff.begin(board::Diagnostics.connection_epoch(),tud_cdc_connected());
    const auto prior=progress();
    if(prior.active||connected)board::usb_link_note_abort("pc_mode_exit",prior);
    discard_tx=true;
    clear();revoke_delete();drain();free(chunk);chunk=nullptr;
    connected=false;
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
    }else if(adc&&p.source==PowerSource::Usb&&p.battery_voltage_valid&&p.battery_percent_valid){
        response+=",\"bat_node_mv\":";response+=String(p.bat_mv);
        response+=",\"node_percent\":";response+=String(p.battery_percent);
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
    sdboard::Lease readLease;
    const bool cardReady=sd_ok&&readLease.acquire(sdboard::service,sdboard::Scene::Pc);
    response="{\"version\":1,\"mode\":\"usb\",\"can_set_clock\":false,\"folder\":false,\"sd\":";
    response+=cardReady?"true":"false";
    if(!skip&&!legacy_host)append_health();
    BusLock lock;
    StorageInfo space=cardReady?card.space():StorageInfo{};
    response+=",\"clock_valid\":false";
    response+=",\"revision\":";response+=String(revision());
    response+=",\"recipes\":";response+=recipes::json();
    response+=",\"settings\":";response+=settings_json(legacy_host);
    response+=",\"free\":";
    char amount[32];snprintf(amount,sizeof amount,"%llu",(unsigned long long)space.free_bytes);
    response+=space.state==StorageState::Ready?amount:"null";
    response+=",\"photos\":[";
    unsigned count=0,seen=0;
    bool more=false;
    if(cardReady){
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
            if(count++)response+=',';
            response+="{\"name\":\"";response+=entry.fname;
            response+="\",\"size\":";response+=String((unsigned long)entry.fsize);
            // Product no longer exposes shooting dates; keep the wire field
            // nullable without opening an obsolete sidecar for each JPEG.
            response+=",\"date\":null";
            if(!legacy_host&&gallery_sensor_raw(*ref))response+=",\"sensor_raw\":true";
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
    if(!sd_ok||!sourceLease.acquire(sdboard::service,sdboard::Scene::Pc)){fail("missing");return;}
    size_t bytes=0;
    {
        BusLock lock;
        if(sourceLease.live())source=card.open(String("/DCIM/100MYLO/")+item->valuestring);
        if(source&&!source.isDirectory())bytes=source.size();
    }
    if(!bytes||bytes>16777216){closeSource();fail("missing");return;}
    // Pass one hashes from the read-only, exclusively owned card. Pass two
    // streams frames. No allocation proportional to the size of a photograph.
    mbedtls_sha256_init(&digest);
    if(mbedtls_sha256_starts_ret(&digest,0)!=0){
        mbedtls_sha256_free(&digest);closeSource();fail("io");return;
    }
    hash_started=millis();hash_left=bytes;photo_size=hash_left;photo_bytes=0;photo_frame=false;
    response="{\"version\":1,\"name\":\"";response+=item->valuestring;
    response+="\",\"size\":";response+=String((unsigned long)hash_left);
    response+=",\"sha256\":\"";
    message="Проверяем файл";
}
// One SD read per loop, so touch, power and cancellation keep running.
static void hash_tick(){
    const auto part=std::min(hash_left,block_size);
    bool ok=false;
    size_t bytes=0;
    uint8_t sha[32]{};
    {
        BusLock lock;
        ok=sourceLease.live()&&millis()-hash_started<30000 && source.read(chunk,part)==part &&
            mbedtls_sha256_update_ret(&digest,chunk,part)==0;
        if(ok && (hash_left-=part))return;
        ok=ok&&mbedtls_sha256_finish_ret(&digest,sha)==0&&source.seek(0);
        if(ok)bytes=source.size();
    }
    mbedtls_sha256_free(&digest);hash_left=0;
    if(!ok){closeSource();fail("io");message="Ошибка чтения";return;}
    left=bytes;message="Передаём фото";
    for(auto b:sha){char hex[3];snprintf(hex,sizeof hex,"%02x",unsigned(b));response+=hex;}
    response+="\"}";
}
static void dispatch(){
    const auto* text=wire.request();
    if(wire.request_size()>Wire::max_request){
        // Extended frames never enter generic JSON/diagnostic parsing. The
        // typed dispatcher admits only fast PUT chunk on same CDC boundary.
        const bool authorized=!legacy_host&&transfer_mode==Transfer::Pc&&connected&&tud_cdc_connected()&&
            board::Diagnostics.connection_epoch()==pc_epoch&&sdboard::service.dispatcher.extendedReady();
        if(!authorized){fail("invalid");revoke_delete();return;}
        response=sdboard::service.dispatcher.cdc(uint64_t(pc_epoch)+1,{text,wire.request_size()}).c_str();return;
    }
    if(!recipes::bounded(text,wire.request_size())){fail("invalid");return;}
    cJSON* root=cJSON_ParseWithOpts(text,nullptr,true);
    const auto* op=cJSON_GetObjectItemCaseSensitive(root,"op");
    if(!cJSON_IsString(op))fail("invalid");
    else if(!strcmp(op->valuestring,"state"))list(root);
    else if(!strcmp(op->valuestring,"photo"))photo(root);
    else if(mylo::delete_usb::handles(op->valuestring)){
        const bool authorized=!legacy_host&&transfer_mode==Transfer::Pc&&connected&&
            tud_cdc_connected()&&board::Diagnostics.connection_epoch()==pc_epoch;
        response=sdboard::service.dispatcher.cdc(authorized?uint64_t(pc_epoch)+1:0,{text,wire.request_size()}).c_str();
    }
    else if(!strcmp(op->valuestring,"clock")){
        fail("clock_unavailable");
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
        else if(!backend.save_settings(value))fail("io");
        else {
            ++web_revision;
            response="{\"version\":1,\"settings\":";response+=settings_json(legacy_host);
            response+=",\"revision\":";response+=String(revision());response+='}';
        }
    }else fail("invalid");
    cJSON_Delete(root);
}
static bool tick(bool link,const char* blocked_reason){
    if(link)discard_pending();
    if(transfer_mode!=Transfer::Pc){
        HandoffIo io;
        return handoff.tick(link,io);
    }
    const auto observed_epoch=board::Diagnostics.connection_epoch();
    if(observed_epoch!=pc_epoch){
        const auto prior=progress();
        if(prior.active||connected)board::usb_link_note_abort("pc_link_epoch",prior);
        pc_epoch=observed_epoch;
        discard_tx=true;
        if(link)discard_pending();
        legacy_host=false;clear();revoke_delete();connected=false;
        epoch_drain_pending=true;
        message="ПК отключён.\nОткройте MYLO снова.";
    }
    // Discard bytes queued before the new boundary. If producers refilled
    // the RX queue during the bounded drain, wait for an empty observation
    // on a later tick. No old request, hash, or photo frame may resume.
    if(epoch_drain_pending){
        drain();
        if(Serial.available()<=0)epoch_drain_pending=false;
        return true;
    }
    if(!link||blocked_reason||!tud_cdc_connected()){
        if(connected){
            board::usb_link_note_abort(blocked_reason?blocked_reason:(!link?"link_gate":"cdc_line_lost"),progress());
            discard_tx=true;
            if(link)discard_pending();
            legacy_host=false;clear();connected=false;message="ПК отключён.\nОткройте MYLO снова.";
        }
        if(source||sourceLease)clear();
        revoke_delete();drain();return true;
    }
    connected=true;
    sdboard::service.dispatcher.select(sdboard::Surface::Cdc,uint64_t(pc_epoch)+1);
    sdboard::service.dispatcher.poll();
    const auto now=millis();
    const auto before_expire=progress();
    if(wire.expire(now)||((armed||greeting)&&now-last_io>6000)){
        board::usb_link_note_abort("pc_deadline",before_expire);
        discard_tx=true;discard_pending();
        clear();revoke_delete();message="Нет ответа ПК.\nПовторите запрос.";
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
        if(source||sourceLease){closeSource();message="ПК подключён";}
        for(unsigned i=0;i<256&&Serial.available()>0;++i){
            int c=Serial.read();if(c<0)break;
            last_io=now;
            if(!wire.receiving()&&(c=='Y'||c=='Z')){
                // A line-state transition can be missed between loop ticks.
                // A new challenge is an explicit session boundary: discard
                // bytes left by the completed exchange before emitting READY.
                discard_tx=true;
                discard_pending();
                if(c=='Y')revoke_delete();
                clear();queued_bytes=photo_bytes=photo_size=last_tx_ms=0;legacy_host=c=='Y';greeting=1;message="ПК подключён";break;
            }
            const auto before_errors=wire.errors();
            const bool ready=armed&&wire.feed(uint8_t(c),now,!legacy_host&&sdboard::service.dispatcher.extendedReady());
            if(wire.errors()!=before_errors)revoke_delete();
            if(ready){
                armed=false;dispatch();
                if(!hash_left&&!wire.send(wire.sequence(),response.c_str(),response.length(),millis()))clear();
                break;
            }
        }
    }
    if(!wire.busy()&&left){
        const auto part=std::min(left,block_size);
        bool ok;
        {BusLock lock;ok=sourceLease.live()&&source.read(chunk,part)==part;}
        if(!ok||!wire.send(wire.sequence(),chunk,part,millis())){
            board::usb_link_note_abort("photo_read_or_send",progress());
            clear();message="Ошибка передачи";return true;
        }
        left-=part;photo_frame=true;
    }
    // Retry scheduling already queued bytes even when no further write fits.
    // A flush attempt is not evidence of progress and never extends a deadline.
    tud_cdc_write_flush();
    // Let the other core drain short FIFO bursts. Bound both the service
    // interval and the time spent waiting for any sign of host progress.
    const auto start=micros();
    auto progress=start;
    while(wire.busy()&&micros()-start<2000){
        const auto body_before=wire.payload_accepted();
        const auto accepted=wire.pump(sink,millis(),1024);
        if(photo_frame)photo_bytes+=wire.payload_accepted()-body_before;
        if(accepted)progress=micros();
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
    pc::revoke_delete();
    if(!sdboard::service.enter(sdboard::Scene::Pc,true)){free(pc::chunk);pc::chunk=nullptr;message="SD занята";return false;}
    pc::clear();pc::pc_epoch=board::Diagnostics.connection_epoch();pc::epoch_drain_pending=false;
    pc::drain();pc::handoff.reset();pc::discard_tx=true;
    pc::queued_bytes=pc::photo_bytes=pc::photo_size=pc::last_tx_ms=0;
    transfer_mode=Transfer::Pc;transfer_power_work=true;work.retain();
    message="ПК по USB\nОткройте MYLO\nна компьютере.";
    return true;
}
