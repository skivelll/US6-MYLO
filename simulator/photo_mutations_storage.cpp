#include "photo_mutations_storage.hpp"
#include "../src/album_files.hpp"
#include <chrono>
#include <windows.h>
#include <bcrypt.h>
#include <fstream>
#include <random>
#include <mutex>
#include <thread>
#include <cctype>
#include <cstring>
#include <limits>
#include <set>
#include <vector>

namespace mylo::mutations::host {
namespace {
using fs::path;
constexpr size_t kBuffer=4096;
struct Arbiter { std::mutex mutex; std::map<std::string,FileStorage*> owners; };
Arbiter& arbiter(){static Arbiter a;return a;}

struct JsonValue {
    enum Kind { Null, Bool, Number, String, Object, Array } kind=Null;
    bool boolean=false; long long number=0; std::string string;
    std::map<std::string,JsonValue> object; std::vector<JsonValue> array;
};
struct JsonParser {
    const std::string& text; size_t pos=0; std::set<std::string> keys;
    explicit JsonParser(const std::string& value):text(value){}
    void ws(){while(pos<text.size()&&std::isspace(static_cast<unsigned char>(text[pos])))++pos;}
    bool literal(const char* value){size_t n=std::strlen(value);if(text.compare(pos,n,value)!=0)return false;pos+=n;return true;}
    bool stringValue(std::string& out){
        if(pos>=text.size()||text[pos++]!='"')return false;out.clear();
        while(pos<text.size()){unsigned char c=static_cast<unsigned char>(text[pos++]);if(c=='"')return true;if(c=='\\'){
            if(pos>=text.size())return false;char e=text[pos++];if(e!='"'&&e!='\\'&&e!='/'&&e!='b'&&e!='f'&&e!='n'&&e!='r'&&e!='t')return false;out+=e;
        }else{if(c<0x20)return false;out+=char(c);}}
        return false;
    }
    bool value(JsonValue& out){
        ws();if(pos>=text.size())return false;
        if(text[pos]=='{')return objectValue(out);if(text[pos]=='[')return arrayValue(out);
        if(text[pos]=='"'){out.kind=JsonValue::String;return stringValue(out.string);}
        if(text[pos]=='t'){if(!literal("true"))return false;out.kind=JsonValue::Bool;out.boolean=true;return true;}
        if(text[pos]=='f'){if(!literal("false"))return false;out.kind=JsonValue::Bool;out.boolean=false;return true;}
        if(text[pos]=='n'){if(!literal("null"))return false;out.kind=JsonValue::Null;return true;}
        bool negative=false;if(text[pos]=='-'){negative=true;++pos;}if(pos>=text.size()||!std::isdigit(static_cast<unsigned char>(text[pos])))return false;
        long long n=0;while(pos<text.size()&&std::isdigit(static_cast<unsigned char>(text[pos]))){int d=text[pos++]-'0';if(n>(std::numeric_limits<long long>::max()-d)/10)return false;n=n*10+d;}
        if(pos<text.size()&&(text[pos]=='.'||text[pos]=='e'||text[pos]=='E'))return false;
        out.kind=JsonValue::Number;out.number=negative?-n:n;return true;
    }
    bool objectValue(JsonValue& out){
        if(text[pos++]!='{')return false;out.kind=JsonValue::Object;ws();if(pos<text.size()&&text[pos]=='}'){++pos;return true;}
        while(pos<text.size()){
            std::string key;ws();if(!stringValue(key)||!keys.insert(key).second)return false;ws();if(pos>=text.size()||text[pos++]!=':')return false;JsonValue v;if(!value(v))return false;out.object.emplace(std::move(key),std::move(v));ws();if(pos>=text.size())return false;if(text[pos]=='}'){++pos;return true;}if(text[pos++]!=',')return false;
        }return false;
    }
    bool arrayValue(JsonValue& out){
        if(text[pos++]!='[')return false;out.kind=JsonValue::Array;ws();if(pos<text.size()&&text[pos]==']'){++pos;return true;}
        while(pos<text.size()){JsonValue v;if(!value(v))return false;out.array.push_back(std::move(v));ws();if(pos>=text.size())return false;if(text[pos]==']'){++pos;return true;}if(text[pos++]!=',')return false;}
        return false;
    }
    bool parse(JsonValue& out){if(!value(out))return false;ws();return pos==text.size();}
};
const JsonValue* field(const JsonValue& object,const char* name){auto it=object.object.find(name);return it==object.object.end()?nullptr:&it->second;}
bool integer(const JsonValue* value,long long min,long long max){return value&&value->kind==JsonValue::Number&&value->number>=min&&value->number<=max;}
bool hexValue(const JsonValue* value,size_t size){return value&&value->kind==JsonValue::String&&revision::valid_hex(value->string,size);}
bool validRecipeValue(const JsonValue& value){
    if(value.kind!=JsonValue::Object)return false;static const std::set<std::string> required{"bands","filter","turns","shakal","stamp"};
    if(value.object.size()<required.size())return false;for(const auto& key:required)if(!value.object.count(key))return false;
    const auto* bands=field(value,"bands");const auto* filter=field(value,"filter");const auto* turns=field(value,"turns");const auto* shakal=field(value,"shakal");const auto* stamp=field(value,"stamp");
    if(!bands||bands->kind!=JsonValue::Bool||!integer(filter,0,9)||!integer(turns,0,3)||!shakal||shakal->kind!=JsonValue::Bool||!integer(stamp,0,99999999))return false;
    const bool custom=filter->number>=6;if(custom!=(value.object.count("base")!=0||value.object.count("p")!=0))return false;
    if(custom){const auto* base=field(value,"base");const auto* p=field(value,"p");if(!integer(base,0,255)||!p||p->kind!=JsonValue::Array||p->array.size()!=4)return false;for(const auto& item:p->array)if(!integer(&item,-255,255))return false;}
    for(const auto& item:value.object)if(required.count(item.first)==0&&item.first!="base"&&item.first!="p")return false;return true;
}
bool validMetadata(const std::string& text,const std::string& source,unsigned number,const Fact& original,const Fact& edit){
    JsonValue root;JsonParser parser(text);if(!parser.parse(root)||root.kind!=JsonValue::Object||root.object.size()!=6)return false;
    static const std::set<std::string> keys{"version","source_id","number","original_sha256","edit_sha256","recipe"};for(const auto& item:root.object)if(!keys.count(item.first))return false;
    const auto* version=field(root,"version");const auto* sourceValue=field(root,"source_id");const auto* numberValue=field(root,"number");const auto* originalValue=field(root,"original_sha256");const auto* editValue=field(root,"edit_sha256");const auto* recipe=field(root,"recipe");
    if(!integer(version,1,1)||!hexValue(sourceValue,32)||sourceValue->string!=source||!integer(numberValue,1,999999)||unsigned(numberValue->number)!=number||!hexValue(originalValue,64)||originalValue->string!=original.sha||!hexValue(editValue,64)||editValue->string!=edit.sha)return false;
    return recipe->kind==JsonValue::Null||(recipe->kind==JsonValue::Object&&validRecipeValue(*recipe));
}
std::string sha256File(const fs::path& p,uint64_t& size,size_t& maxBuffer){
    BCRYPT_ALG_HANDLE alg=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;DWORD objectSize=0,received=0;
    if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return {};
    if(BCryptGetProperty(alg,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&objectSize),sizeof objectSize,&received,0)<0){BCryptCloseAlgorithmProvider(alg,0);return {};}
    std::vector<UCHAR> object(objectSize);if(BCryptCreateHash(alg,&hash,object.data(),objectSize,nullptr,0,0)<0){BCryptCloseAlgorithmProvider(alg,0);return {};}
    std::ifstream in(p,std::ios::binary);if(!in){BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(alg,0);return {};}
    std::array<UCHAR,kBuffer> buf{};size=0;
    while(in){in.read(reinterpret_cast<char*>(buf.data()),buf.size());auto n=in.gcount();if(n>0){size+=uint64_t(n);maxBuffer=std::max(maxBuffer,size_t(n));if(BCryptHashData(hash,buf.data(),ULONG(n),0)<0){BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(alg,0);return {};}}}
    if(!in.eof()){BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(alg,0);return {};}
    std::array<UCHAR,32> digest{};bool ok=BCryptFinishHash(hash,digest.data(),ULONG(digest.size()),0)>=0;
    BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(alg,0);return ok?revision::hex(digest.data(),digest.size()):std::string{};
}
std::string randomHex(size_t n){
    std::random_device rd; std::string out; out.reserve(n);
    constexpr char h[]="0123456789abcdef";
    for(size_t i=0;i<n;++i)out+=h[rd()&15];
    return out;
}
bool writeBytes(const path& p,const std::string& data){
    std::ofstream out(p,std::ios::binary|std::ios::trunc);
    if(!out)return false;out.write(data.data(),std::streamsize(data.size()));out.flush();
    return bool(out);
}
std::string readBytes(const path& p,size_t limit=1024*1024){
    std::error_code ec; auto st=fs::symlink_status(p,ec);if(ec||!fs::is_regular_file(st))return {};
    const auto size=fs::file_size(p,ec);if(ec||size>limit)return {};
    std::string data(size_t(size),0);std::ifstream in(p,std::ios::binary);
    return in.read(data.data(),std::streamsize(data.size()))?data:std::string{};
}
}

CardHandle::CardHandle(fs::path card,fs::path device,std::string physical,std::string source,
                       std::string mount,std::array<uint8_t,32> secret)
    :card_(std::move(card)),device_(std::move(device)),physical_(std::move(physical)),
     source_(std::move(source)),mount_(std::move(mount)),secret_(secret){}

void CardHandle::seed(const fs::path& relative,const std::string& bytes) const{
    if(relative.is_absolute()||(relative.has_parent_path()&&relative.parent_path()!=fs::path("DCIM/100MYLO")))throw std::invalid_argument("card seed path");
    auto p=card_/relative;fs::create_directories(p.parent_path());
    if(!writeBytes(p,bytes))throw std::runtime_error("seed failed");
}
void CardHandle::seedDevice(const fs::path& relative,const std::string& bytes) const{
    if(relative.is_absolute()||(relative.has_parent_path()&&relative.parent_path()!=fs::path("proof")))throw std::invalid_argument("device seed path");
    auto p=device_/relative;fs::create_directories(p.parent_path());if(!writeBytes(p,bytes))throw std::runtime_error("device seed failed");
}

fs::path Sandbox::makeRoot(){
    auto p=fs::temp_directory_path()/("mylo-m024-adapter-"+randomHex(20));fs::create_directories(p);return p;
}
Sandbox::Sandbox():root_(makeRoot()){
    for(auto& b:secret_)b=uint8_t(std::random_device{}());
}
Sandbox::~Sandbox(){std::error_code ec;fs::remove_all(root_,ec);}
CardHandle Sandbox::createCard(const std::string& physical,const std::string& source,
                              const std::string& mount,const std::string& secretHex){
    fs::path card=root_/randomHex(8),device=root_/"device";fs::create_directories(card/"DCIM/100MYLO");fs::create_directories(device);
    std::array<uint8_t,32> secret{};if(secretHex.size()!=64||secretHex.find_first_not_of("0123456789abcdef")!=std::string::npos)throw std::invalid_argument("bad fixture secret");
    for(size_t i=0;i<secret.size();++i)secret[i]=uint8_t(std::stoi(secretHex.substr(i*2,2),nullptr,16));
    return CardHandle(card,device,physical,source,mount,secret);
}
CardHandle Sandbox::clone(const CardHandle& source,const std::string& physical,
                          const std::string& newSource,const std::string& newMount){
    auto card=root_/randomHex(8);
    fs::copy(source.card_,card,fs::copy_options::recursive);
    return CardHandle(card,source.device_,physical,newSource,newMount,source.secret_);
}
CardHandle Sandbox::remount(const CardHandle& source,const std::string& newMount){
    auto& a=arbiter();
    std::lock_guard<std::mutex> guard(a.mutex);
    if(!*source.current_ || a.owners.count(source.card_.string()) ||
       !valid_hex(newMount,32) || newMount==source.mount_)
        throw std::logic_error("busy or stale mount");
    CardHandle next(source.card_,source.device_,source.physical_,source.source_,newMount,source.secret_);
    *source.current_=false;
    return next;
}
CardHandle Sandbox::reopen(const CardHandle& source){return source;}

FileStorage::FileStorage(const CardHandle& c):card_(c),source(c.source_),mount(c.mount_){readBinding();}
bool FileStorage::permit(unsigned& call,unsigned failAt){return ++call!=failAt;}
bool FileStorage::lock(){
    auto& a=arbiter();
    std::lock_guard<std::mutex> guard(a.mutex);
    if(!*card_.current_ || mount!=card_.mount_ || source!=card_.source_ ||
       locked_ || revoked_ || faults_.msc || faults_.reader || faults_.reentry)return false;
    if(!a.owners.emplace(card_.card_.string(),this).second)return false;
    locked_=true;
    return true;
}
void FileStorage::unlock(){auto& a=arbiter();std::lock_guard<std::mutex> guard(a.mutex);auto it=a.owners.find(card_.card_.string());if(it!=a.owners.end()&&it->second==this)a.owners.erase(it);locked_=false;}
fs::path FileStorage::rolePath(int role)const{
    auto root=role>=Count?card_.card_/".MYLO"/"ops"/(operation_.empty()?"unbound":operation_):card_.card_/"DCIM/100MYLO";
    return root/roleName(role);
}
std::string FileStorage::roleName(int role)const{
    if(role>=0&&role<Count){static const char* names[]={"MYLO_000031.JPG","MYLO_000031_EDIT_0001.JPG","MYLO_000031.M02","MYLO_000031.JPG.date","MYLO_000031_EDIT_0001.JPG.date"};auto s=std::string(names[role]);auto marker=s.find("000031");if(marker!=std::string::npos)s.replace(marker,6,[&]{char b[7];std::snprintf(b,sizeof b,"%06u",selectedNumber_);return std::string(b);}());return s;}
    if(role>=backup(0)&&role<staged(0))return roleName(role-Count)+".OLD";
    if(role>=staged(0)&&role<3*Count)return roleName(role-2*Count)+".NEW";
    return {};
}
bool FileStorage::safe(const path& p,bool allowMissing)const{
    std::error_code ec;auto root=fs::weakly_canonical(card_.card_,ec);if(ec)return false;
    auto abs=fs::absolute(p,ec).lexically_normal();if(ec)return false;
    auto parent=fs::weakly_canonical(p.parent_path(),ec);if(ec)return false;
    auto expected=fs::weakly_canonical(card_.card_/"DCIM/100MYLO",ec);if(ec)return false;
    auto stagingLexical=fs::absolute(card_.card_/".MYLO"/"ops"/(operation_.empty()?"unbound":operation_),ec).lexically_normal();if(ec)return false;
    auto staging=fs::weakly_canonical(stagingLexical,ec);if(ec)return false;
    auto parentLexical=fs::absolute(p.parent_path(),ec).lexically_normal();if(ec)return false;
    auto parentStatus=fs::symlink_status(parentLexical,ec);if(ec&&ec!=std::errc::no_such_file_or_directory)return false;if(fs::is_symlink(parentStatus))return false;
    if(parent==expected){}
    else if(parent!=staging||parentLexical!=stagingLexical)return false;
    auto st=fs::symlink_status(p,ec);if(ec&&ec!=std::errc::no_such_file_or_directory)return false;if(!fs::exists(st))return allowMissing;return !ec&&fs::is_regular_file(st);
}
bool FileStorage::fileHash(const path& p,Fact& f){
    std::error_code ec;auto st=fs::symlink_status(p,ec);if(ec||!safe(p,false)||!fs::is_regular_file(st))return false;
    uint64_t size=0;auto digest=sha256File(p,size,faults_.maxBuffer);if(digest.size()!=64)return false;f={size,std::move(digest)};return true;
}
std::string FileStorage::hash(const std::string& s)const{return revision::digest_bytes(reinterpret_cast<const uint8_t*>(s.data()),s.size());}
std::string FileStorage::randomId(){return randomHex(32);}
bool FileStorage::hasCaseCollision(unsigned n)const{
    auto dir=card_.card_/"DCIM/100MYLO";std::string prefix="MYLO_";char digits[7];std::snprintf(digits,sizeof digits,"%06u",n);prefix+=digits;
    unsigned edits=0;std::error_code ec;fs::directory_iterator it(dir,ec),end;if(ec)return true;
    for(;it!=end;it.increment(ec)){if(ec)return true;auto name=it->path().filename().string();for(char& c:name)c=char(std::toupper(static_cast<unsigned char>(c)));if(name.find(prefix+"_EDIT_")==0&&name.size()>=4&&name.substr(name.size()-4)==".JPG")++edits;}
    if(ec)return true;
    if(edits>1)return true;
    std::map<std::string,std::string> names;it=fs::directory_iterator(dir,ec);if(ec)return true;
    for(;it!=end;it.increment(ec)){if(ec)return true;auto name=it->path().filename().string();std::string folded=name;for(char& c:folded)c=char(std::toupper(static_cast<unsigned char>(c)));if(folded.find(prefix)==0){auto found=names.find(folded);if(found!=names.end()&&found->second!=name)return true;names.emplace(folded,name);}}
    return false;
}
bool FileStorage::select(unsigned n,const std::string& op) try {
    if(!locked_||revoked_||n==0||n>999999||(!op.empty()&&!valid_hex(op,32))||hasCaseCollision(n))return false;
    selectedNumber_=n;operation_=op;return true;
}catch(const fs::filesystem_error&){return false;}
bool FileStorage::clean()const try {
    std::error_code ec;auto gallery=card_.card_/"DCIM/100MYLO";
    struct Slot{detail::Record record;bool present=false;};Slot slots[2];unsigned used=0;
    for(unsigned i=0;i<2;++i){
        const auto p=card_.card_/".MYLO"/("MUT2."+std::to_string(i));
        if(!fs::exists(p,ec)){if(ec)return false;continue;}
        auto bytes=readBytes(p,640);if(bytes.size()!=640)return false;
        detail::Record r;if(!r.decode(bytes)||(r.seq&1)!=i||r.source!=source)return false;
        slots[i]={r,true};++used;
    }
    auto ops=card_.card_/".MYLO"/"ops";if(!used){for(auto& e:fs::directory_iterator(gallery,ec)){auto n=e.path().filename().string();for(char& c:n)c=char(std::toupper(static_cast<unsigned char>(c)));if(n.find(".TXN")!=std::string::npos||n.find(".TMP")!=std::string::npos||n.find(".OLD")!=std::string::npos||n.find(".NEW")!=std::string::npos)return false;}if(ec)return false;if(!fs::exists(ops,ec))return !ec;for(fs::directory_iterator it(ops,ec),end;!ec&&it!=end;it.increment(ec)){if(!fs::is_empty(it->path(),ec))return false;}return !ec;}
    detail::Record latest=slots[0].present?slots[0].record:slots[1].record;if(slots[0].present&&slots[1].present){if(slots[0].record.seq+1!=slots[1].record.seq&&slots[1].record.seq+1!=slots[0].record.seq)return false;latest=slots[0].record.seq>slots[1].record.seq?slots[0].record:slots[1].record;}
    auto activePhase=latest.phase!=Phase::Idle&&latest.phase!=Phase::Done&&latest.phase!=Phase::Aborted;
    if(used==1 && latest.seq!=1)return false;
    std::set<std::string> allowed;
    static const char* suffix[]={".JPG","_EDIT_0001.JPG",".M02",".JPG.date","_EDIT_0001.JPG.date"};
    char stem[16];std::snprintf(stem,sizeof stem,"MYLO_%06u",latest.number);
    for(int role=0;role<Count;++role){
        const auto name=std::string(stem)+suffix[role];
        if(latest.action==Action::Put && (role==Edit || role==Meta || role==EditDate) &&
           latest.phase!=Phase::Committed)allowed.insert(name+".NEW");
        if((latest.phase==Phase::Applying || latest.phase==Phase::Committed) &&
           latest.before[role] && latest.before[role]!=latest.after[role])allowed.insert(name+".OLD");
    }
    for(fs::directory_iterator it(gallery,ec),end;!ec&&it!=end;it.increment(ec)){
        auto n=it->path().filename().string();
        for(char& c:n)c=char(std::toupper(static_cast<unsigned char>(c)));
        for(auto ext:{".OLD",".NEW",".TMP",".TXN"})if(n.find(ext)!=std::string::npos)return false;
    }
    if(ec)return false;
    if(!fs::exists(ops,ec))return !ec;
    if(ec||!fs::is_directory(fs::symlink_status(ops,ec))||ec)return false;
    for(fs::directory_iterator it(ops,ec),end;!ec&&it!=end;it.increment(ec)){
        if(!it->is_directory(ec)||ec||it->is_symlink(ec)||ec)return false;
        if(fs::is_empty(it->path(),ec)&&!ec)continue;
        if(ec||!activePhase||it->path().filename()!=latest.id)return false;
        for(fs::directory_iterator role(it->path(),ec),last;!ec&&role!=last;role.increment(ec)){
            if(!fs::is_regular_file(role->symlink_status(ec))||ec||
               !allowed.count(role->path().filename().string()))return false;
        }
        if(ec)return false;
    }
    return !ec;
}catch(const fs::filesystem_error&){return false;}
bool FileStorage::consistent()const{
    if(selectedNumber_==0)return false;
    Fact original,edit,meta,editDate;if(!const_cast<FileStorage*>(this)->stat(Original,original))return false;
    if(!const_cast<FileStorage*>(this)->stat(Edit,edit)||!const_cast<FileStorage*>(this)->stat(Meta,meta)||!const_cast<FileStorage*>(this)->stat(EditDate,editDate))return false;
    const bool hasEdit=bool(edit),hasMeta=bool(meta),hasEditDate=bool(editDate);
    if(!original)return false;
    if(!hasEdit&&(hasMeta||hasEditDate))return false;
    if(!hasEdit){Fact originalDate;if(!const_cast<FileStorage*>(this)->stat(OriginalDate,originalDate))return false;return true;}
    if(!hasMeta)return false;
    auto json=readBytes(rolePath(Meta),1024);if(json.empty())return false;
    return validMetadata(json,source,selectedNumber_,original,edit);
}
bool FileStorage::room(uint64_t needed)const{std::error_code ec;auto s=fs::space(card_.card_,ec);return !ec&&s.available>needed+1280;}
bool FileStorage::readSlot(unsigned i,std::string& out){
    if(!locked_||revoked_||i>1||faults_.failSlotRead)return false;
    auto p=card_.card_/".MYLO"/("MUT2."+std::to_string(i));std::error_code ec;
    if(!fs::exists(p,ec)){out.clear();return !ec;}
    out=readBytes(p,640);return out.size()==640;
}
bool FileStorage::persistBinding(const detail::Record& r){
    if(!permit(faults_.bindingCalls,faults_.failBindingCall))return false;
    auto body=std::string("DEV2")+card_.physical_+r.source+r.mount+r.id;
    auto record=body+hash(body);auto dir=card_.device_/"proof";fs::create_directories(dir);auto dst=dir/(r.id+".proof");
    if(fs::exists(dst)){auto existing=readBytes(dst,512);return existing==record;}
    if(r.phase!=Phase::Receiving && !(r.phase==Phase::Applying && r.action!=Action::Put))return false;
    auto tmp=dir/(r.id+".tmp");if(!writeBytes(tmp,record))return false;
    if(readBytes(tmp,512)!=record)return false;std::error_code ec;fs::rename(tmp,dst,ec);if(ec)return false;
    return readBytes(dst,512)==record;
}
bool FileStorage::durableWrite(const path& p,const std::string& data){
    std::ofstream out(p,std::ios::binary|std::ios::trunc);if(!out)return false;out.write(data.data(),std::streamsize(data.size()));out.flush();++faults_.flushCalls;if(faults_.flushCalls==faults_.failFlushCall)return false;out.close();return bool(out);
}
bool FileStorage::persistOperationBinding(){
    auto body=std::string("DEV2")+card_.physical_+source+mount+operation_;
    auto record=body+hash(body);auto dir=card_.device_/"proof";fs::create_directories(dir);auto tmp=dir/(operation_+".tmp"),dst=dir/(operation_+".proof");
    if(!durableWrite(tmp,record)||readBytes(tmp,512)!=record)return false;std::error_code ec;fs::rename(tmp,dst,ec);return !ec&&readBytes(dst,512)==record;
}
bool FileStorage::writeSlot(unsigned i,const std::string& data) try {
    if(!locked_||i>1||data.size()!=640||!permit(faults_.slotCalls,faults_.failSlotCall))return false;
    detail::Record r;if(!r.decode(data))return false;
    ++faults_.slotFlushCalls;if(faults_.slotFlushCalls==faults_.failSlotFlushCall)return false;
    if((r.phase==Phase::Receiving||r.phase==Phase::Applying)&&!persistBinding(r))return false;
    if(r.phase==Phase::Ready){
        auto proof=readBytes(card_.device_/"proof"/(r.id+".proof"),512);
        auto body=std::string("DEV2")+card_.physical_+r.source+r.mount+r.id;
        if(proof!=body+hash(body))return false;
    }
    if((r.phase==Phase::Receiving||r.phase==Phase::Applying)&&!permit(faults_.journalAfterBindingCalls,faults_.failJournalAfterBindingCall))return false;
    auto dir=card_.card_/".MYLO";fs::create_directories(dir);auto tmp=dir/("MUT2."+std::to_string(i)+".tmp");auto dst=dir/("MUT2."+std::to_string(i));
    if(!durableWrite(tmp,data)||readBytes(tmp,640)!=data)return false;
    if(!permit(faults_.slotReadbackCalls,faults_.failSlotReadbackCall)||readBytes(tmp,640)!=data)return false;
    if(!permit(faults_.slotPublishCalls,faults_.failSlotPublishCall))return false;
    std::error_code ec;
    if(fs::exists(dst)){
        auto old=readBytes(dst,640);detail::Record previous;
        if(old.size()!=640||!previous.decode(old)||previous.seq+2!=r.seq||previous.seq%2!=i)return false;
        if(!ReplaceFileW(dst.c_str(),tmp.c_str(),nullptr,REPLACEFILE_WRITE_THROUGH,nullptr,nullptr))return false;
        if(!permit(faults_.slotReadbackCalls,faults_.failSlotReadbackCall)||readBytes(dst,640)!=data)return false;
    }else{
        fs::rename(tmp,dst,ec);if(ec)return false;
        if(!permit(faults_.slotReadbackCalls,faults_.failSlotReadbackCall)||readBytes(dst,640)!=data)return false;
    }
    return true;
}catch(const fs::filesystem_error&){return false;}
bool FileStorage::stat(int role,Fact& f){
    if(faults_.failStatRead||!permit(faults_.statReadCalls,faults_.failStatReadCall))return false;
    auto p=rolePath(role);std::error_code ec;
    if(!fs::exists(p,ec)){f={};return !ec;}
    return fileHash(p,f);
}
std::string FileStorage::name(int role)const{return roleName(role);}
bool FileStorage::move(int from,int to){
    if(!permit(faults_.moveCalls,faults_.failMoveCall))return false;
    auto a=rolePath(from),b=rolePath(to);std::error_code ec;
    fs::create_directories(b.parent_path(),ec);
    if(ec||!safe(a,false)||fs::exists(b,ec)||ec||!safe(b))return false;
    fs::rename(a,b,ec);return !ec;
}
bool FileStorage::drop(int role){
    auto p=rolePath(role);if(!safe(p,true))return false;std::error_code ec;
    if(!fs::exists(p,ec))return !ec;
    return fs::remove(p,ec)&&!ec;
}
bool FileStorage::append(int role,size_t offset,const std::string& data){
    if(!permit(faults_.appendCalls,faults_.failAppendCall)||!activeAccess())return false;
    auto p=rolePath(role);std::error_code ec;fs::create_directories(p.parent_path(),ec);
    if(ec||!safe(p,true))return false;
    const bool present=fs::exists(p,ec);
    if(ec||(present?fs::file_size(p,ec)!=offset:offset!=0)||ec)return false;
    std::ofstream out(p,std::ios::binary|std::ios::app);if(!out)return false;
    out.write(data.data(),std::streamsize(data.size()));out.flush();out.close();
    if(!permit(faults_.flushCalls,faults_.failFlushCall)||!out)return false;
    faults_.maxBuffer=std::max(faults_.maxBuffer,data.size());
    if(faults_.artificialDelay.count())std::this_thread::sleep_for(faults_.artificialDelay);
    return true;
}
bool FileStorage::equal(int role,size_t pos,const std::string& data)const{std::ifstream in(rolePath(role),std::ios::binary);if(!in||!safe(rolePath(role),false))return false;in.seekg(std::streamoff(pos));std::string bytes(data.size(),0);return bool(in.read(bytes.data(),std::streamsize(bytes.size())))&&bytes==data;}
bool FileStorage::jpeg(int role)const{
    auto p=rolePath(role);Fact f;if(!const_cast<FileStorage*>(this)->fileHash(p,f)||f.size<16)return false;
    std::ifstream in(p,std::ios::binary);if(!in)return false;
    std::array<unsigned char,kBuffer> buffer{};auto& faults=const_cast<FileStorage*>(this)->faults_;
    uint64_t position=0;size_t buffered=0,used=0;
    auto get=[&](unsigned char& value)->bool{
        if(used==buffered){in.read(reinterpret_cast<char*>(buffer.data()),std::streamsize(buffer.size()));auto n=in.gcount();if(n<=0||in.bad())return false;buffered=size_t(n);used=0;faults.maxValidationBuffer=std::max(faults.maxValidationBuffer,buffered);}
        value=buffer[used++];++position;return true;
    };
    unsigned char soi0=0,soi1=0;if(!get(soi0)||!get(soi1)||soi0!=0xff||soi1!=0xd8)return false;
    // Sequential 8-bit frame, one scan containing all frame components.
    std::array<bool,256> components{};
    unsigned char count=0;
    unsigned restartInterval=0;
    while(position+2<f.size){
        unsigned char prefix=0,marker=0;if(!get(prefix)||prefix!=0xff)return false;
        do{if(!get(marker))return false;}while(marker==0xff);
        if(position+2>f.size)return false;
        unsigned char hi=0,lo=0;if(!get(hi)||!get(lo))return false;size_t length=(size_t(hi)<<8)|lo;
        if(length<2||uint64_t(length)>f.size-position)return false;
        if(marker==0xc0||marker==0xc1){
            unsigned char precision=0,h0=0,h1=0,w0=0,w1=0;
            if(count||length<11||!get(precision)||precision!=8||!get(h0)||!get(h1)||!get(w0)||!get(w1)||
               !(h0||h1)||!(w0||w1)||!get(count)||!count||count>4||length!=8u+3u*count)return false;
            unsigned blocks=0;
            for(unsigned i=0;i<count;++i){
                unsigned char id,sampling,table;
                if(!get(id)||components[id]||!get(sampling)||!get(table)||table>3)return false;
                const unsigned x=sampling>>4,y=sampling&15;
                if(!x||x>4||!y||y>4||(blocks+=x*y)>10)return false;
                components[id]=true;
            }
        }else if(marker==0xda){
            unsigned char scans,first,last,approx;
            unsigned declared=0;for(bool present:components)if(present)++declared;
            if(!count||declared!=count||length!=6u+2u*count||!get(scans)||scans!=count)return false;
            for(unsigned i=0;i<count;++i){
                unsigned char id,tables;
                if(!get(id)||!components[id]||!get(tables)||(tables>>4)>3||(tables&15)>3)return false;
                components[id]=false;
            }
            if(!get(first)||first||!get(last)||last!=63||!get(approx)||approx)return false;
            for(auto& seen:components)seen=false;
            bool data=false;unsigned restart=0;
            while(position<f.size){
                unsigned char b;if(!get(b))return false;
                if(b!=0xff){data=true;continue;}
                do{if(!get(b))return false;}while(b==0xff);
                if(!b){data=true;continue;}
                if(b==0xd9)return data&&position==f.size;
                if(!data||!restartInterval||b!=0xd0+restart)return false;
                restart=(restart+1)%8;data=false;
            }
            return false;
        }else if(marker==0xdd){
            if(length!=4||!get(hi)||!get(lo))return false;
            restartInterval=(unsigned(hi)<<8)|lo;
        }else{
            if(marker!=0xdb&&marker!=0xc4&&marker!=0xfe&&(marker<0xe0||marker>0xef))return false;
            unsigned char discard;for(size_t i=2;i<length;++i)if(!get(discard))return false;
        }
    }
    return false;
}
bool FileStorage::recipe(const std::string& s)const{if(s.empty()||s.size()>1024||s.find('\0')!=std::string::npos)return false;JsonValue root;JsonParser parser(s);return parser.parse(root)&&validRecipeValue(root);}
bool FileStorage::activeAccess() const{return locked_&&!revoked_;}
bool FileStorage::readBinding(){return true;}
bool FileStorage::sameMedium(const std::string& src,const std::string& previous,const std::string& current,const std::string& op){
    if(!locked_||current!=mount||src!=source)return false;
    auto s=readBytes(card_.device_/"proof"/(op+".proof"),512);if(s.size()!=4+32*4+64||s.substr(0,4)!="DEV2")return false;
    auto body=s.substr(0,s.size()-64);if(hash(body)!=s.substr(s.size()-64))return false;
    if(body!=std::string("DEV2")+card_.physical_+src+previous+op||current==previous)return false;
    return true;
}
}
