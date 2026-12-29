#include "mylo/settings.hpp"
#include <sstream>
#include <map>
#include <cctype>
namespace mylo {
namespace {
bool valid_wifi_password(const std::string& value) {
    if(value.size()!=12)return false;
    for(unsigned char c:value)if(!std::isalnum(c))return false;
    return true;
}
}
Settings normalize_settings(Settings value) {
    // Retain version-1 field compatibility; date stamps are retired.
    value.date_stamp=false;
    const int id=int(value.filter);
    if(id<0||id>9||(id>=6&&!recipe_bank().slots[id-6].name[0]))value.filter=FilterId::Clean;
    if (value.brightness < 10 || value.brightness > 100) value.brightness = 80;
    if (value.volume > 100) value.volume = 50;
    if (value.shutter_sound > 7) value.shutter_sound = 0;
    if (value.charge_sound > 7) value.charge_sound = 2;
    if (value.shakal > 3) value.shakal = 0;
    if(!value.wifi_password.empty()&&!valid_wifi_password(value.wifi_password))value.wifi_password.clear();
    return value;
}
std::string encode_settings(const Settings& input) {
    const auto s = normalize_settings(input);
    std::ostringstream out;
    out << "MYLO_SETTINGS 1\nfilter=" << static_cast<int>(s.filter) << "\nbrightness=" << int(s.brightness)
        << "\nvolume=" << int(s.volume) << "\nmuted=" << s.muted << "\ndate_stamp=" << s.date_stamp << "\nshakal=" << int(s.shakal)
        << "\nwifi_password=" << s.wifi_password << "\nwifi_join_qr_pending=" << s.wifi_join_qr_pending
        << "\nshutter_sound=" << int(s.shutter_sound) << "\ncharge_sound=" << int(s.charge_sound) << '\n';
    return out.str();
}
Settings decode_settings(const std::string& encoded) {
    Settings result;
    if (encoded.size() > 4096) return result;
    std::istringstream input(encoded);
    std::string line;
    if (!std::getline(input, line) || line != "MYLO_SETTINGS 1") return result;
    std::map<std::string, int> values;
    std::string wifi_password;
    bool wifi_password_seen=false;
    while (std::getline(input, line)) {
        const auto split = line.find('=');
        if (split == std::string::npos) continue;
        const auto key = line.substr(0, split), token = line.substr(split + 1);
        if(key=="wifi_password"){
            if(wifi_password_seen)return Settings{};
            wifi_password_seen=true;
            wifi_password=token;
            continue;
        }
        try {
            std::size_t count = 0;
            const auto number = std::stoi(token, &count);
            if (count != token.size() || token.empty()) continue;
            if (values.count(key)) return Settings{}; // ambiguous duplicate document
            values.emplace(key, number);
        } catch (...) { continue; }
    }
    auto get = [&](const char* key, int fallback, int low, int high) {
        auto found = values.find(key);
        return found != values.end() && found->second >= low && found->second <= high ? found->second : fallback;
    };
    result.filter = static_cast<FilterId>(get("filter", 0, 0, 9));
    result.brightness = static_cast<std::uint8_t>(get("brightness", 80, 10, 100));
    result.volume = static_cast<std::uint8_t>(get("volume", 50, 0, 100));
    result.shutter_sound = static_cast<std::uint8_t>(get("shutter_sound", 0, 0, 7));
    result.charge_sound = static_cast<std::uint8_t>(get("charge_sound", 2, 0, 7));
    result.muted = get("muted", 0, 0, 1) != 0;
    result.date_stamp = get("date_stamp", 0, 0, 1) != 0;
    result.shakal = static_cast<std::uint8_t>(get("shakal", 0, 0, 3));
    result.wifi_password=wifi_password;
    result.wifi_join_qr_pending=get("wifi_join_qr_pending",0,0,1)!=0;
    return normalize_settings(result);
}
}
