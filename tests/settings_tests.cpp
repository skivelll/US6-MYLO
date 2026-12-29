#include "mylo/settings.hpp"
#include "test.hpp"
using namespace mylo;
int main() {
    test("independent_sound_settings", [] {
        Settings s; s.shutter_sound=7; s.charge_sound=4;
        auto loaded=decode_settings(encode_settings(s));
        CHECK(loaded.shutter_sound==7); CHECK(loaded.charge_sound==4);
        auto legacy=decode_settings("MYLO_SETTINGS 1\nvolume=42\n");
        CHECK(legacy.shutter_sound==0); CHECK(legacy.charge_sound==2);
        auto invalid=decode_settings("MYLO_SETTINGS 1\nshutter_sound=256\ncharge_sound=-1\n");
        CHECK(invalid.shutter_sound==0); CHECK(invalid.charge_sound==2);
    });
    test("settings_roundtrip_active_fields_and_legacy_date_false", [] {
        Settings s; s.filter=FilterId::PinkNoise; s.brightness=42; s.volume=0; s.muted=true; s.date_stamp=true; s.shakal=3; s.wifi_password="ABC234XYZ789"; s.wifi_join_qr_pending=true;
        auto loaded=decode_settings(encode_settings(s));
        CHECK(loaded.filter==s.filter); CHECK(loaded.brightness==42); CHECK(loaded.volume==0);
        CHECK(loaded.muted); CHECK(!loaded.date_stamp); CHECK(!normalize_settings(s).date_stamp); CHECK(encode_settings(s).find("date_stamp=0")!=std::string::npos); CHECK(loaded.shakal==3);
        CHECK(loaded.wifi_password==s.wifi_password);
        CHECK(loaded.wifi_join_qr_pending);
    });
    test("bad_fields_recover_independently_without_integer_wrap", [] {
        auto s=decode_settings("MYLO_SETTINGS 1\nfilter=5\nbrightness=999\nvolume=-1\nshakal=256\nmuted=2\ndate_stamp=1\n");
        CHECK(s.filter==FilterId::Mono); CHECK(s.brightness==80); CHECK(s.volume==50); CHECK(s.shakal==0); CHECK(!s.muted); CHECK(!s.date_stamp);
    });
    test("unsupported_or_ambiguous_documents_use_defaults", [] {
        CHECK(decode_settings("MYLO_SETTINGS 2\nfilter=5\n").filter==FilterId::Clean);
        CHECK(decode_settings("MYLO_SETTINGS 1\nfilter=4\nfilter=5\n").filter==FilterId::Clean);
        CHECK(decode_settings(std::string(5000,'x')).brightness==80);
        CHECK(decode_settings("garbage").volume==50);
        CHECK(decode_settings("MYLO_SETTINGS 1\nbrightness=20oops\nvolume=999999999999999999\n").brightness==80);
    });
    test("legacy_settings_remain_valid_and_invalid_wifi_password_is_discarded", [] {
        auto legacy=decode_settings("MYLO_SETTINGS 1\nfilter=5\nbrightness=42\n");
        CHECK(legacy.filter==FilterId::Mono); CHECK(legacy.brightness==42); CHECK(legacy.wifi_password.empty());
        CHECK(decode_settings("MYLO_SETTINGS 1\nwifi_password=bad\n").wifi_password.empty());
    });
    test("wifi_join_qr_marker_defaults_false_and_recovers_independently", [] {
        auto legacy=decode_settings("MYLO_SETTINGS 1\nwifi_password=ABC234XYZ789\nbrightness=42\n");
        CHECK(legacy.wifi_password=="ABC234XYZ789"); CHECK(legacy.brightness==42); CHECK(!legacy.wifi_join_qr_pending);
        auto invalid=decode_settings("MYLO_SETTINGS 1\nwifi_password=ABC234XYZ789\nwifi_join_qr_pending=2\nbrightness=43\n");
        CHECK(!invalid.wifi_join_qr_pending); CHECK(invalid.brightness==43); CHECK(invalid.wifi_password=="ABC234XYZ789");
    });
}
