#include "mylo/photo_store.hpp"
#include "album_files.hpp"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <queue>
#include <sstream>

namespace mylo {
namespace fs = std::filesystem;
namespace {
std::uint32_t number(std::string name, bool temporary, bool fold_case = false) {
    if (fold_case) for (auto& ch : name) if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    if (name.size() != (temporary ? 19u : 15u) || name.compare(0, 5, "MYLO_") != 0 ||
        name.substr(11) != (temporary ? (fold_case ? ".JPG.TMP" : ".JPG.tmp") : ".JPG")) return 0;
    std::uint32_t value = 0;
    for (std::size_t i = 5; i < 11; ++i) {
        if (name[i] < '0' || name[i] > '9') return 0;
        value = value * 10 + static_cast<unsigned>(name[i] - '0');
    }
    return value;
}
std::string filename(std::uint32_t value) {
    std::ostringstream name;
    name << "MYLO_" << std::setw(6) << std::setfill('0') << value << ".JPG";
    return name.str();
}
bool framed_jpeg(const fs::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file || file.tellg() < 4) return false;
    unsigned char ends[4]{};
    file.seekg(0); file.read(reinterpret_cast<char*>(ends), 2);
    file.seekg(-2, std::ios::end); file.read(reinterpret_cast<char*>(ends + 2), 2);
    return file && ends[0] == 0xff && ends[1] == 0xd8 && ends[2] == 0xff && ends[3] == 0xd9;
}
}

SaveResult PhotoStore::save_original(const std::vector<std::uint8_t>& jpeg) {
    if (jpeg.size() < 4 || jpeg[0] != 0xff || jpeg[1] != 0xd8 ||
        jpeg[jpeg.size() - 2] != 0xff || jpeg.back() != 0xd9)
        return {StoreError::InvalidJpeg, {}};
    std::error_code ec;
    if (!fs::is_directory(root_, ec) || ec) return {StoreError::Unavailable, {}};
    const auto directory = root_ / "DCIM/100MYLO";
    fs::create_directories(directory, ec);
    if (ec) return {StoreError::Unavailable, {}};
    std::uint32_t highest = 0;
    fs::directory_iterator entries(directory, ec), end;
    if (ec) return {StoreError::Unavailable, {}};
    for (; entries != end; entries.increment(ec)) {
        if (ec) return {StoreError::Unavailable, {}};
        const auto name = entries->path().filename().string();
        highest = std::max({highest, number(name, false, true), number(name, true, true)});
    }
    if (ec) return {StoreError::Unavailable, {}};
    if (highest >= 999999) return {StoreError::Exhausted, {}};
    const auto destination = directory / filename(highest + 1);
    auto temporary = destination; temporary += ".tmp";
    if (fs::exists(destination, ec) || ec || fs::exists(temporary, ec) || ec)
        return {StoreError::WriteFailed, {}};
    std::ofstream output(temporary, std::ios::binary);
    if (!output) return {StoreError::WriteFailed, {}};
    output.write(reinterpret_cast<const char*>(jpeg.data()), static_cast<std::streamsize>(jpeg.size()));
    output.flush();
    output.close();
    bool verified=false;
    try {
        revision::AlbumFiles files{root_};
        verified=files.hash(std::string(revision::directory)+temporary.filename().string())==
                 files.digest(jpeg.data(),jpeg.size());
        // A read-only identity must not prevent capture of the original.
        revision::Transaction<revision::AlbumFiles>(files,highest+1).source();
    } catch(const fs::filesystem_error&) { /* report the write failure below */ }
    if (!output || !verified || fs::exists(destination, ec) || ec) {
        fs::remove(temporary, ec);
        return {StoreError::WriteFailed, {}};
    }
    fs::rename(temporary, destination, ec);
    if (ec) {
        fs::remove(temporary, ec);
        return {StoreError::WriteFailed, {}};
    }
    return {StoreError::None, destination};
}

std::vector<Photo> PhotoStore::list(std::size_t offset, std::size_t limit) const {
    if (!limit || offset >= 999999) return {};
    const auto keep = offset + std::min(limit, std::size_t{999999} - offset);
    // Host-only adapter: retain numbers for this page window, not file contents/paths.
    std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, std::greater<std::uint32_t>> ids;
    std::error_code ec;
    const auto directory = root_ / "DCIM/100MYLO";
    fs::directory_iterator entries(directory, ec), end;
    if (ec) return {};
    for (; entries != end; entries.increment(ec)) {
        if (ec) return {};
        auto id = number(entries->path().filename().string(), false);
        if (!id || !entries->is_regular_file(ec) || ec || !framed_jpeg(entries->path())) continue;
        ids.push(id);
        if (ids.size() > keep) ids.pop();
    }
    if (ec || ids.size() <= offset) return {};
    std::vector<std::uint32_t> ordered;
    while (!ids.empty()) { ordered.push_back(ids.top()); ids.pop(); }
    std::reverse(ordered.begin(), ordered.end());
    std::vector<Photo> photos;
    for (std::size_t i = offset; i < ordered.size(); ++i)
        photos.push_back({ordered[i], directory / filename(ordered[i])});
    return photos;
}
}
