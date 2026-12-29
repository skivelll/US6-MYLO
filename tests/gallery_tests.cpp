#include "mylo/gallery.hpp"
#include "mylo/gallery_index.hpp"
#include "mylo/photo_store.hpp"
#include "test.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
using namespace mylo;
namespace fs=std::filesystem;
struct Directory {
    fs::path root=fs::temp_directory_path()/("mylo-gallery-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Directory(){fs::create_directory(root);} ~Directory(){std::error_code ec;fs::remove_all(root,ec);}
};
std::vector<std::uint8_t> read_file(const fs::path& path){std::ifstream f(path,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
std::vector<std::uint8_t> fixture(){return encode_jpeg(Image{80,60,std::vector<std::uint16_t>(4800,0xf800)}).bytes;}
int main(){
    if(const char* source=std::getenv("MYLO_TEST_ALBUM")){
        test("real_album_read_only_roundtrip",[&]{
            unsigned count=0,corrected=0;
            for(auto& entry:fs::directory_iterator(source)){
                const auto name=entry.path().filename().string();
                if(name.size()!=15||name.substr(0,5)!="MYLO_"||name.substr(11)!=".JPG")continue;
                Directory scratch;auto raw=read_file(entry.path());
                auto original=PhotoStore(scratch.root).save_original(raw);CHECK(original);
                Gallery gallery(scratch.root);
                Effects a,b;a.filter=FilterId::Mono;b.filter=FilterId::Summer2007;
                b.shakal=Shakal::Strong;b.date_stamp=true;b.date=CivilDate{2026,12,14};
                auto direct=gallery.save_derivative(1,b,1);CHECK(direct);
                auto expected=read_file(direct.path);
                CHECK(gallery.save_derivative(1,a,3));CHECK(gallery.save_derivative(1,b,1));
                CHECK(expected==read_file(direct.path));CHECK(raw==read_file(original.path));
                auto preview=gallery.preview(1,b,640,1),exported=decode_jpeg(expected);
                CHECK(preview&&exported&&preview.image.pixels==exported.image.pixels);
                auto record=read_file(original.path.parent_path()/"MYLO_000001.M02");
                if(std::string(record.begin(),record.end()).find(R"("bands":true)")!=std::string::npos)++corrected;
                ++count;
            }
            CHECK(count>0);std::cout<<"tested "<<count<<", bands "<<corrected<<"\n";
        });
    }
    test("revision_original_to_B_equals_A_to_B",[]{
        Directory d;auto raw=fixture();
        auto first=PhotoStore(d.root).save_original(raw);CHECK(first);
        Gallery gallery(d.root);Effects a,b;
        a.filter=FilterId::Mono;b.shakal=Shakal::Light;
        b.date_stamp=true;b.date=CivilDate{2025,12,31};
        auto expected=process_jpeg(raw,b,640,1);CHECK(expected);
        CHECK(gallery.save_derivative(1,a,3));auto out=gallery.save_derivative(1,b,1);
        CHECK(out);CHECK(read_file(out.path)==expected.bytes);CHECK(read_file(first.path)==raw);
        auto upright=decode_jpeg(expected.bytes);CHECK(upright&&upright.image.width==60&&upright.image.height==80);
    });
    test("revision_exif_all_eight_normalized_once",[]{
        Image sample{80,60,std::vector<uint16_t>(4800)};
        for(int i=0;i<4800;++i)sample.pixels[i]=uint16_t(i*71);
        auto raw=encode_jpeg(sample,90,true).bytes;
        auto ref=decode_jpeg(raw);CHECK(ref);
        auto it=std::search(raw.begin(),raw.end(),std::begin(upright_exif),std::end(upright_exif));
        CHECK(it!=raw.end());
        for(int tag=1;tag<=8;++tag){
            it[28]=uint8_t(tag);
            auto image=decode_jpeg(raw);CHECK(image);CHECK(image.image.width==(tag>4?60:80));
            constexpr int corners[]={0,0,79,4799,4720,0,4720,4799,79};
            CHECK(image.image.pixels[0]==ref.image.pixels[corners[tag]]);
            auto out=process_jpeg(raw,Effects{});CHECK(out);
            CHECK(std::search(out.bytes.begin(),out.bytes.end(),std::begin(upright_exif),std::end(upright_exif))!=out.bytes.end());
            CHECK(decode_jpeg(out.bytes).image.width==image.image.width);
        }
    });
    test("gallery_index_bounds_rebuild_and_sparse_pages",[]{
        GalleryIndex index;index.begin();
        for(auto id:{0,1,31,32,4095,999999,1000000})index.mark(id);
        std::vector<unsigned> page;auto collect=[&](unsigned id){page.push_back(id);};
        index.page(1000000,3,collect);CHECK(page.empty());index.finish();
        index.page(1000000,3,collect);CHECK(page==std::vector<unsigned>({999999,4095,32}));
        page.clear();index.page(32,6,collect);CHECK(page==std::vector<unsigned>({31,1}));
        index.mark(999999,false);page.clear();index.page(1000000,1,collect);CHECK(page[0]==4095);
        index.begin();index.finish();page.clear();index.page(1000000,6,collect);CHECK(page.empty());
    });
    test("rotated_copy_keeps_pixels_and_source",[]{
        Directory d;const auto jpeg=fixture();auto original=PhotoStore(d.root).save_original(jpeg);
        CHECK(original);Gallery gallery(d.root);
        for(unsigned turns=0;turns<5;++turns){
            auto saved=gallery.save_derivative(1,Effects{},turns);CHECK(saved);
            auto preview=gallery.preview(1,Effects{},240,turns);CHECK(preview);
            auto decoded=decode_jpeg(read_file(saved.path));CHECK(decoded);
            CHECK(decoded.image.width==(turns%2?60:80));CHECK(decoded.image.height==(turns%2?80:60));
            CHECK(decoded.image.width==preview.image.width);CHECK(decoded.image.height==preview.image.height);
            CHECK(read_file(original.path)==jpeg);
        }
        const Image input{3,2,{1,2,3,4,5,6}};
        CHECK(rotate_quarters(input,1).image.pixels==std::vector<std::uint16_t>({4,1,5,2,6,3}));
        CHECK(rotate_quarters(input,2).image.pixels==std::vector<std::uint16_t>({6,5,4,3,2,1}));
        CHECK(rotate_quarters(input,3).image.pixels==std::vector<std::uint16_t>({3,6,2,5,1,4}));
        CHECK(rotate_quarters(input,4).image.pixels==input.pixels);
    });
    test("gallery_cursor_paging_skips_corrupt_and_foreign",[]{Directory d;PhotoStore store(d.root);auto jpeg=fixture();
        for(int i=0;i<5;++i)CHECK(store.save_original(jpeg));
        const auto dir=d.root/"DCIM/100MYLO";std::ofstream(dir/"MYLO_999999.JPG")<<"bad";std::ofstream(dir/"foreign.txt")<<"keep";
        Gallery gallery(d.root);auto first=gallery.page(1000000,2);CHECK(first.error==GalleryError::None);CHECK(first.photos.size()==2);
        CHECK(first.photos[0].number==5);CHECK(first.photos[1].number==4);CHECK(first.next_before==4);
        auto second=gallery.page(first.next_before,2);CHECK(second.photos[0].number==3);CHECK(second.photos[1].number==2);
        CHECK(gallery.page(1,2).photos.empty());CHECK(gallery.page(1000000,0).photos.empty());
        CHECK(gallery.thumbnail(5,20).image.width==20);CHECK(!gallery.thumbnail(999999));});
    test("derivative_preserves_original_and_reserves_existing_case_names",[]{Directory d;const auto jpeg=fixture();
        auto original=PhotoStore(d.root).save_original(jpeg);CHECK(original);Gallery gallery(d.root);
        Effects effects;effects.filter=FilterId::Mono;auto first=gallery.save_derivative(1,effects);CHECK(first);
        CHECK(first.path.filename()=="MYLO_000001_EDIT_0001.JPG");CHECK(decode_jpeg(read_file(first.path)));
        std::ofstream(first.path.parent_path()/"mylo_000001_edit_0002.jpg")<<"legacy";
        CHECK(gallery.save_derivative(1,effects).error==GalleryError::Conflict);
        auto legacy=first.path.parent_path()/"mylo_000001_edit_0002.jpg";
        CHECK(fs::file_size(legacy)==6);
        fs::rename(legacy,d.root/"owner-archive.jpg");
        auto second=gallery.save_derivative(1,effects);CHECK(second);CHECK(second.path.filename()=="MYLO_000001_EDIT_0001.JPG");
        CHECK(read_file(original.path)==jpeg);CHECK(gallery.page().photos.size()==1);
        CHECK(fs::exists(second.path));
        const auto third=gallery.save_derivative(1,Effects{});CHECK(third);CHECK(read_file(original.path)==jpeg);
        unsigned edits=0;for(const auto& entry:fs::directory_iterator(first.path.parent_path()))if(entry.path().filename().string().find("MYLO_000001_EDIT_")==0&&entry.path().extension()==".JPG")++edits;
         CHECK(edits==1);});
    test("historical_edits_remain_without_active_selection",[]{Directory d;const auto jpeg=fixture();
        auto original=PhotoStore(d.root).save_original(jpeg);CHECK(original);
        const auto dir=original.path.parent_path();
        std::ofstream(dir/"MYLO_000001_EDIT_0002.JPG",std::ios::binary)<<"legacy-2";
        std::ofstream(dir/"MYLO_000001_EDIT_0003.JPG",std::ios::binary)<<"legacy-3";
        Gallery gallery(d.root);
        CHECK(!gallery.has_edit(1));
        CHECK(gallery.save_derivative(1,Effects{}).error==GalleryError::Conflict);
        CHECK(fs::exists(dir/"MYLO_000001_EDIT_0002.JPG"));
        CHECK(fs::exists(dir/"MYLO_000001_EDIT_0003.JPG"));
        CHECK(read_file(original.path)==jpeg);});
    test("deletion_requires_confirmation_and_keeps_other_ids_foreign_and_temporary",[]{Directory d;PhotoStore store(d.root);const auto jpeg=fixture();
        auto first=store.save_original(jpeg);auto second=store.save_original(jpeg);CHECK(first);CHECK(second);Gallery gallery(d.root);
        auto edited=gallery.save_derivative(1,Effects{});CHECK(edited);const auto dir=first.path.parent_path();
        std::ofstream(dir/"MYLO_000001_EDIT_0002.JPG.tmp")<<"partial";std::ofstream(dir/"foreign.txt")<<"keep";
        CHECK(gallery.erase(1,false)==GalleryError::ConfirmationRequired);CHECK(fs::exists(first.path));
        CHECK(gallery.erase(1,true)==GalleryError::None);CHECK(!fs::exists(first.path));CHECK(!fs::exists(edited.path));
        CHECK(read_file(second.path)==jpeg);CHECK(fs::exists(dir/"foreign.txt"));CHECK(fs::exists(dir/"MYLO_000001_EDIT_0002.JPG.tmp"));
        CHECK(gallery.erase(1,true)==GalleryError::NotFound);});
    test("missing_store_and_invalid_ids_are_reported",[]{Directory d;Gallery missing(d.root/"missing");
        CHECK(missing.page().error==GalleryError::Unavailable);CHECK(!missing.save_derivative(1,Effects{}));
        CHECK(!Gallery(d.root).preview(0,Effects{}));CHECK(Gallery(d.root).erase(1000000,true)==GalleryError::NotFound);});
    test("gallery_scan_cancellation_discards_partial_page",[]{Directory d;PhotoStore store(d.root);auto jpeg=fixture();
        for(int i=0;i<30;++i)CHECK(store.save_original(jpeg));
        unsigned checks=0;auto page=Gallery(d.root).page(1000000,3,[&]{return ++checks>=12;});
        CHECK(page.error==GalleryError::Cancelled);CHECK(page.photos.empty());CHECK(page.next_before==0);CHECK(checks==12);
        checks=0;page=Gallery(d.root).page(1000000,3,[&]{++checks;return true;});
        CHECK(page.error==GalleryError::Cancelled);CHECK(checks==1);
    });
    test("large_ascending_catalogue_refills_beyond_corrupt_latest_batch",[]{Directory d;PhotoStore store(d.root);auto jpeg=fixture();
        for(int i=0;i<140;++i)CHECK(store.save_original(jpeg));
        const auto dir=d.root/"DCIM/100MYLO";
        for(int id=76;id<=140;++id){char filename[32]{};std::snprintf(filename,sizeof(filename),"MYLO_%06d.JPG",id);
            std::ofstream(dir/filename,std::ios::binary|std::ios::trunc)<<"corrupt";}
        const auto first=Gallery(d.root).page(1000000,3);CHECK(first.error==GalleryError::None);CHECK(first.photos.size()==3);
        CHECK(first.photos[0].number==75);CHECK(first.photos[1].number==74);CHECK(first.photos[2].number==73);CHECK(first.next_before==73);
        const auto next=Gallery(d.root).page(first.next_before,3);CHECK(next.photos[0].number==72);CHECK(next.photos[2].number==70);
    });
}
