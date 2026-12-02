#include "mylo/settings.hpp"
#include "test.hpp"
using namespace mylo;
int main() {
    test("settings_roundtrip_all_fields", [] {
        Settings s; s.filter=FilterId::PinkNoise; s.brightness=42; s.volume=0; s.muted=true; s.date_stamp=true; s.shakal=3;
        auto loaded=decode_settings(encode_settings(s));
        CHECK(loaded.filter==s.filter); CHECK(loaded.brightness==42); CHECK(loaded.volume==0);
        CHECK(loaded.muted); CHECK(loaded.date_stamp); CHECK(loaded.shakal==3);
    });
    test("bad_fields_recover_independently_without_integer_wrap", [] {
        auto s=decode_settings("MYLO_SETTINGS 1\nfilter=5\nbrightness=999\nvolume=-1\nshakal=256\nmuted=2\ndate_stamp=1\n");
        CHECK(s.filter==FilterId::Mono); CHECK(s.brightness==80); CHECK(s.volume==50); CHECK(s.shakal==0); CHECK(!s.muted); CHECK(s.date_stamp);
    });
    test("unsupported_or_ambiguous_documents_use_defaults", [] {
        CHECK(decode_settings("MYLO_SETTINGS 2\nfilter=5\n").filter==FilterId::Clean);
        CHECK(decode_settings("MYLO_SETTINGS 1\nfilter=4\nfilter=5\n").filter==FilterId::Clean);
        CHECK(decode_settings(std::string(5000,'x')).brightness==80);
        CHECK(decode_settings("garbage").volume==50);
        CHECK(decode_settings("MYLO_SETTINGS 1\nbrightness=20oops\nvolume=999999999999999999\n").brightness==80);
    });
}
