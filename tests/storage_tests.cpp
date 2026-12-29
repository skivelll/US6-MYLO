#include "mylo/photo_store.hpp"
#include "test.hpp"
#include <chrono>
#include <fstream>
#include <iterator>
using namespace mylo;
namespace fs = std::filesystem;

// Only marker-framed bytes; not a decodable photograph. Decoder test uses a real JPEG.
const std::vector<std::uint8_t> jpeg{0xff, 0xd8, 0x12, 0x34, 0xff, 0xd9};
struct Directory {
    fs::path root = fs::temp_directory_path() / ("mylo-test-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Directory() { fs::create_directory(root); }
    ~Directory() { std::error_code ec; fs::remove_all(root, ec); }
};
std::vector<std::uint8_t> read(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), {}};
}
int main() {
    test("restart_never_overwrites_original", [] {
        Directory d;
        auto first = PhotoStore(d.root).save_original(jpeg);
        CHECK(first); CHECK(first.path.filename() == "MYLO_000001.JPG");
        auto second = PhotoStore(d.root).save_original(jpeg);
        CHECK(second); CHECK(second.path.filename() == "MYLO_000002.JPG");
        CHECK(read(first.path) == jpeg);
        CHECK(first.path.parent_path() == d.root / "DCIM/100MYLO");
    });
    test("stale_temporary_reserves_number", [] {
        Directory d; const auto dir = d.root / "DCIM/100MYLO"; fs::create_directories(dir);
        std::ofstream(dir / "MYLO_000017.JPG.tmp") << "partial";
        auto result = PhotoStore(d.root).save_original(jpeg);
        CHECK(result); CHECK(result.path.filename() == "MYLO_000018.JPG");
        CHECK(fs::file_size(dir / "MYLO_000017.JPG.tmp") == 7);
    });
    test("exhaustion_does_not_wrap_or_overwrite", [] {
        Directory d; const auto dir = d.root / "DCIM/100MYLO"; fs::create_directories(dir);
        std::ofstream(dir / "MYLO_999999.JPG") << "keep";
        auto result = PhotoStore(d.root).save_original(jpeg);
        CHECK(result.error == StoreError::Exhausted);
        CHECK(fs::file_size(dir / "MYLO_999999.JPG") == 4);
    });
    test("unavailable_or_invalid_storage_is_reported", [] {
        Directory d;
        CHECK(PhotoStore(d.root / "missing").save_original(jpeg).error == StoreError::Unavailable);
        CHECK(!fs::exists(d.root / "missing"));
        std::ofstream(d.root / "DCIM") << "not a directory";
        CHECK(PhotoStore(d.root).save_original(jpeg).error == StoreError::Unavailable);
    });
    test("bad_jpeg_is_rejected_without_files", [] {
        Directory d;
        for (const auto& bytes : std::vector<std::vector<std::uint8_t>>{{}, {0xff}, {0xff, 0xd8, 1, 2}})
            CHECK(PhotoStore(d.root).save_original(bytes).error == StoreError::InvalidJpeg);
        CHECK(fs::is_empty(d.root));
    });
    test("gallery_pages_are_newest_first_and_ignore_foreign_or_truncated_files", [] {
        Directory d; PhotoStore store(d.root);
        for (int i = 0; i < 5; ++i) CHECK(store.save_original(jpeg));
        const auto dir = d.root / "DCIM/100MYLO";
        std::ofstream(dir / "foreign.txt") << "keep";
        std::ofstream(dir / "MYLO_999998.JPG") << "broken";
        const auto photos = store.list(1, 2);
        CHECK(photos.size() == 2);
        CHECK(photos[0].number == 4); CHECK(photos[1].number == 3);
        CHECK(store.list(99, 3).empty()); CHECK(store.list(0, 0).empty());
        CHECK(fs::exists(dir / "foreign.txt"));
        CHECK(store.save_original(jpeg).path.filename() == "MYLO_999999.JPG");
    });
    test("case_equivalent_foreign_names_reserve_slots", [] {
        Directory d; const auto dir = d.root / "DCIM/100MYLO"; fs::create_directories(dir);
        std::ofstream(dir / "mylo_000001.jpg") << "keep";
        auto result = PhotoStore(d.root).save_original(jpeg);
        CHECK(result); CHECK(result.path.filename() == "MYLO_000002.JPG");
        std::ofstream(dir / "Mylo_000003.Jpg.TmP") << "partial";
        result = PhotoStore(d.root).save_original(jpeg);
        CHECK(result); CHECK(result.path.filename() == "MYLO_000004.JPG");
        CHECK(fs::file_size(dir / "mylo_000001.jpg") == 4);
        CHECK(fs::file_size(dir / "Mylo_000003.Jpg.TmP") == 7);
    });
    test("historical_edits_do_not_advance_original_number", [] {
        Directory d; const auto dir = d.root / "DCIM/100MYLO"; fs::create_directories(dir);
        std::ofstream original(dir / "MYLO_000036.JPG", std::ios::binary);
        original.write(reinterpret_cast<const char*>(jpeg.data()), static_cast<std::streamsize>(jpeg.size()));
        std::ofstream(dir / "MYLO_000036_EDIT_0002.JPG", std::ios::binary) << "legacy";
        std::ofstream(dir / "MYLO_000036_EDIT_0003.JPG", std::ios::binary) << "legacy";
        auto result = PhotoStore(d.root).save_original(jpeg);
        CHECK(result); CHECK(result.path.filename() == "MYLO_000037.JPG");
        CHECK(fs::exists(dir / "MYLO_000036_EDIT_0002.JPG"));
        CHECK(fs::exists(dir / "MYLO_000036_EDIT_0003.JPG"));
    });
}
