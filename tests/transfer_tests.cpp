#include "mylo/transfer.hpp"
#include "test.hpp"
#include "mylo/album_name.hpp"
using namespace mylo;
int main() {
    test("ownership_handoff_requires_all_acknowledgements", [] {
        TransferController t;
        CHECK(!t.request(TransferMode::Usb, true)); CHECK(t.camera_access());
        CHECK(t.request(TransferMode::Usb, false)); const auto id = t.operation();
        CHECK(!t.camera_access()); CHECK(!t.external_access());
        CHECK(t.commands().at(0).kind == TransferCommandKind::CloseCamera);
        t.camera_closed(id, true);
        CHECK(t.commands().at(0).kind == TransferCommandKind::OpenExternal);
        CHECK(!t.camera_access()); CHECK(!t.external_access());
        t.external_opened(id, true); CHECK(t.external_access());
        CHECK(!t.request(TransferMode::Wifi, false));
        t.stop(); CHECK(!t.external_access());
        CHECK(t.commands().at(0).kind == TransferCommandKind::CloseExternal);
        t.external_closed(id, true);
        CHECK(t.commands().at(0).kind == TransferCommandKind::OpenCamera);
        CHECK(!t.camera_access());
        t.camera_opened(id, true); CHECK(t.camera_access());
    });
    test("stop_during_prepare_waits_for_camera_close", [] {
        TransferController t; CHECK(t.request(TransferMode::Wifi, false));
        const auto id = t.operation(); t.commands(); t.stop(); t.stop();
        CHECK(t.commands().empty()); CHECK(!t.camera_access());
        t.camera_closed(id, true);
        CHECK(t.commands().at(0).kind == TransferCommandKind::CloseExternal);
        t.external_closed(id, true); t.commands(); t.camera_opened(id, true);
        CHECK(t.camera_access());
    });
    test("stop_during_open_waits_for_external_result", [] {
        TransferController t; t.request(TransferMode::Usb, false); const auto id=t.operation();
        t.commands(); t.camera_closed(id, true); t.commands(); t.stop();
        CHECK(t.commands().empty()); t.external_opened(id, true);
        CHECK(!t.external_access());
        CHECK(t.commands().at(0).kind == TransferCommandKind::CloseExternal);
    });
    test("failed_external_close_never_reopens_sd", [] {
        TransferController t; t.request(TransferMode::Usb, false); const auto id=t.operation();
        t.commands(); t.camera_closed(id,true); t.commands(); t.external_opened(id,true);
        t.stop(); t.commands(); t.external_closed(id,false);
        CHECK(t.state()==TransferState::Fault); CHECK(!t.camera_access());
        CHECK(t.commands().empty()); CHECK(!t.request(TransferMode::Wifi,false));
        t.stop(); CHECK(t.commands().at(0).kind==TransferCommandKind::CloseExternal);
    });
    test("failed_open_is_closed_before_camera_is_restored", [] {
        TransferController t; t.request(TransferMode::Wifi,false); const auto id=t.operation();
        t.commands(); t.camera_closed(id,true); t.commands(); t.external_opened(id,false);
        CHECK(t.commands().at(0).kind==TransferCommandKind::CloseExternal);
        t.external_closed(id,true); t.commands(); t.camera_opened(id,true);
        CHECK(t.camera_access());
        t.request(TransferMode::Usb,false); t.commands();
        t.camera_closed(id,true); t.external_opened(id,true); t.camera_opened(id,true);
        CHECK(t.state()==TransferState::Preparing); CHECK(t.commands().empty());
    });
    test("photo_request_is_a_bare_allowlisted_name", [] {
        auto original=parse_photo_filename("MYLO_000001.JPG");
        CHECK(original); CHECK(original->number==1); CHECK(original->edit==0);
        auto copy=parse_photo_filename("MYLO_999999_EDIT_9999.JPG");
        CHECK(copy); CHECK(copy->number==999999); CHECK(copy->edit==9999);
        CHECK(photo_filename(*copy)=="MYLO_999999_EDIT_9999.JPG");
        for(const char* name:{"../MYLO_000001.JPG", "MYLO_000000.JPG", "MYLO_000001.JPG.tmp",
             "MYLO_000001_EDIT_0000.JPG", "MYLO_000001.jpg", "%2e%2e", "/MYLO_000001.JPG",
             "MYLO_000001.JPG/../", "MYLO_00000x.JPG", "MYLO_000001_EDIT_0x01.JPG"})
            CHECK(!parse_photo_filename(name));
        CHECK(photo_filename({1000000,0}).empty()); CHECK(photo_filename({0,0}).empty());
    });
    test("album_names_accept_legacy_edits_but_reject_residue", [] {
        for(const auto index:{1,2,3,7,9999}){
            char name[40];std::snprintf(name,sizeof(name),"MYLO_000036_EDIT_%04d.JPG",index);
            auto parsed=parse_album_name(name);
            CHECK(parsed);CHECK(parsed->photo.number==36);CHECK(parsed->photo.edit==index);
            CHECK(!parsed->original);CHECK(parsed->edit_jpeg);
        }
        CHECK(parse_album_name("MYLO_000036_EDIT_0002.JPG.date"));
        CHECK(parse_album_name("MYLO_000037.JPG.date"));
        CHECK(parse_album_name("MYLO_000037.M02"));
        for(const char* name:{"MYLO_000036_EDIT_0000.JPG","MYLO_000036.TXT",
            "MYLO_000036.JPG.TMP","MYLO_000036_EDIT_0002.JPG.NEW",
            "MYLO_000036_EDIT_0002.M02"})CHECK(!parse_album_name(name));
    });
}
