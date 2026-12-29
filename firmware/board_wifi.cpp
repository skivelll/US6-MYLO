#include "board_diagnostics.h"
#include "board_wifi.h"
#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <cstdint>
#include <cstring>

namespace mylo::board {
namespace {
bool scanning=false;
std::uint32_t scan_started=0;
constexpr std::uint32_t scan_timeout_ms=8000;
constexpr int scan_log_limit=32;

void print_ssid(const String& ssid) {
    Diagnostics.print('"');
    for(unsigned i=0;i<ssid.length();++i){
        const auto byte=static_cast<unsigned char>(ssid[i]);
        if(byte=='"' || byte=='\\'){Diagnostics.print('\\');Diagnostics.print(static_cast<char>(byte));}
        else if(byte<32 || byte==127)Diagnostics.printf("\\x%02x",byte);
        else Diagnostics.print(static_cast<char>(byte));
    }
    Diagnostics.print('"');
}
void finish_scan() {
    WiFi.scanDelete();
    scanning=false;
    if(!WiFi.mode(WIFI_OFF))Diagnostics.println("WIFI_SCAN cleanup_failed mode_off");
}
void print_scan_results(int count) {
    const int shown=count<scan_log_limit?count:scan_log_limit;
    Diagnostics.printf("WIFI_SCAN complete total=%d shown=%d elapsed_ms=%lu\n",count,shown,
                  static_cast<unsigned long>(millis()-scan_started));
    for(int i=0;i<shown;++i){
        Diagnostics.printf("WIFI_SCAN network=%d channel=%ld rssi_dbm=%ld auth=%d ssid=",i,
                      static_cast<long>(WiFi.channel(i)),static_cast<long>(WiFi.RSSI(i)),
                      static_cast<int>(WiFi.encryptionType(i)));
        print_ssid(WiFi.SSID(i));
        Diagnostics.println();
    }
}
} // namespace

bool wifi_scan_active(){return scanning;}

bool wifi_begin_scan() {
    if(scanning || WiFi.getMode()!=WIFI_OFF){
        Diagnostics.println("WIFI_SCAN rejected radio_busy; stop AP before scan");return false;
    }
    WiFi.persistent(false);
    WiFi.setAutoReconnect(false);
    if(!WiFi.mode(WIFI_STA)){
        Diagnostics.println("WIFI_SCAN start_failed sta_mode");
        WiFi.mode(WIFI_OFF);return false;
    }
    // Scan never calls WiFi.begin() or esp_wifi_connect(). WIFI_STA_START alone
    // does not associate in Arduino ESP32 2.0.14; auto-reconnect is disabled above.
    scan_started=millis();
    const int result=WiFi.scanNetworks(true,true,false,120);
    if(result==WIFI_SCAN_FAILED){
        Diagnostics.println("WIFI_SCAN start_failed scanNetworks");finish_scan();return false;
    }
    scanning=true;
    Diagnostics.printf("WIFI_SCAN start async=1 association=0 timeout_ms=%lu\n",
                  static_cast<unsigned long>(scan_timeout_ms));
    return true;
}

void wifi_scan_tick() {
    if(!scanning)return;
    const int result=WiFi.scanComplete();
    if(result>=0){print_scan_results(result);finish_scan();}
    else if(result==WIFI_SCAN_FAILED || std::uint32_t(millis()-scan_started)>=scan_timeout_ms){
        Diagnostics.printf("WIFI_SCAN failed status=%d elapsed_ms=%lu\n",result,
                      static_cast<unsigned long>(millis()-scan_started));
        esp_wifi_scan_stop();finish_scan();
    }
}

bool wifi_start_access_point(const char* password) {
    if(scanning || WiFi.getMode()!=WIFI_OFF){
        Diagnostics.println("WIFI_AP rejected radio_busy");return false;
    }
    if(!password || std::strlen(password)<8 || std::strlen(password)>63){
        Diagnostics.println("WIFI_AP rejected invalid_password_length");return false;
    }
    WiFi.persistent(false);
    WiFi.setAutoReconnect(false);
    if(!WiFi.mode(WIFI_AP)){
        Diagnostics.println("WIFI_AP start_failed ap_mode");WiFi.mode(WIFI_OFF);return false;
    }
    if(!WiFi.softAP("US6-MYLO",password,1,0,4)){
        Diagnostics.println("WIFI_AP start_failed softAP");
        WiFi.softAPdisconnect(true);WiFi.mode(WIFI_OFF);return false;
    }
    Diagnostics.println("WIFI_AP started ssid=US6-MYLO protected=1 channel=1");
    wifi_log_status();return true;
}

void wifi_stop_access_point() {
    if(scanning){esp_wifi_scan_stop();finish_scan();}
    // Turn the radio off directly. Arduino 2.0.14 softAPdisconnect(true) compares
    // enableAP(false)'s bool result with ESP_OK and can report failure on success.
    if(!WiFi.mode(WIFI_OFF))Diagnostics.println("WIFI_AP stop_failed mode_off");
    else Diagnostics.println("WIFI_AP stopped radio_off=1");
}

void wifi_log_status() {
    const auto mode=WiFi.getMode();
    Diagnostics.printf("WIFI_STATUS mode=%d scanning=%d\n",static_cast<int>(mode),scanning);
    if(!(mode & WIFI_AP))return;
    const auto ip=WiFi.softAPIP().toString();
    const auto mac=WiFi.softAPmacAddress();
    Diagnostics.printf("WIFI_AP ip=%s mac=%s stations=%u\n",ip.c_str(),mac.c_str(),
                  WiFi.softAPgetStationNum());
    wifi_sta_list_t list{};
    const auto status=esp_wifi_ap_get_sta_list(&list);
    if(status!=ESP_OK){Diagnostics.printf("WIFI_AP station_list_error=%d\n",static_cast<int>(status));return;}
    for(int i=0;i<list.num && i<ESP_WIFI_MAX_CONN_NUM;++i){
        const auto& station=list.sta[i];
        Diagnostics.printf("WIFI_AP station=%d mac=%02X:%02X:%02X:%02X:%02X:%02X rssi_dbm=%d\n",i,
            station.mac[0],station.mac[1],station.mac[2],station.mac[3],station.mac[4],station.mac[5],
            static_cast<int>(station.rssi));
    }
}
} // namespace mylo::board
