#include "test.hpp"
#include "../src/album_files.hpp"
#include "mylo/capture_write.hpp"
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace mylo;
using std::string;
using Tree=std::map<string,string>;

enum class Shape { Plain, Dated, Edited };
enum class Variant { BeforeThrow, BeforeFalse, AfterThrow, AfterFalse,
    PartialWrite, CorruptWrite, LostAck, StaleRead, HashMismatch, ShortRead,
    RenameNoOp, DeleteNoOp, Timeout, ReadError, WriteError, PowerLoss };
enum class Control { None, WrongTarget, Unreachable, Repeated, Disabled };

static const char* shape_name(Shape s){
    static const char* n[]={"plain_begin_finish","dated_begin_stamp_finish","edited_begin_stamp_copy_finish"};
    return n[unsigned(s)];
}
static const char* variant_name(Variant v){
    static const char* n[]={"before_throw","before_false","after_throw","after_false",
        "partial_write","corrupt_write","lost_ack","stale_read","hash_mismatch","short_read",
        "rename_noop","delete_noop","timeout","read_error","write_error","power_loss"};
    return n[unsigned(v)];
}
static const string album=string(revision::directory),base=album+"MYLO_000031";
static const string original=base+".JPG",pending=original+".TMP",marker=base+".CAP";
static const string date=original+".date",date_tmp=date+".TMP";
static const string edit=base+"_EDIT_0001.JPG",meta=base+".M02";
static const string history2=base+"_EDIT_0002.JPG",history3=base+"_EDIT_0003.JPG";
static const string protected_original=album+"MYLO_000030.JPG";
static const string raw("\xff\xd8" "R\xff\xd9",5),copy("\xff\xd8" "E\xff\xd9",5);
static const string stamp="2026-12-22";

struct EventSpec { string id,op,path,moment; };
struct Event { string instance,id,op,path,moment; };
struct Fault { string action,observation; };

static const EventSpec points[]={
    {"E01_MARKER_PUT","put",marker,"before"},
    {"E02_MARKER_READ","text",marker,"read"},
    {"E03_PENDING_PUT","put",pending,"before"},
    {"E04_PENDING_HASH","hash",pending,"read"},
    {"E05_DATE_STAGE_PUT","put",date_tmp,"before"},
    {"E06_EDIT_META_PUBLICATION","move",meta+".TMP->"+meta,"before"},
    {"E07_MARKER_REMOVE","drop",marker,"before"},
    {"E08_FINAL_RENAME","move",pending+"->"+original,"before"}
};

static const char* point_shape_sequence(Shape s){
    switch(s){
    case Shape::Plain:return "begin: E01,E02,E03,E04; finish: E04,E07,E08";
    case Shape::Dated:return "begin: E01,E02,E03,E04; stamp: E04,E05; finish: E04,E07,E08";
    case Shape::Edited:return "begin: E01,E02,E03,E04; stamp: E04,E05; copy: E04, EDIT-TMP put/hash/move, M02-TMP put/hash/move; finish: E04,E07,E08";
    }
    return "";
}

static bool reachable(Shape s,unsigned p){
    if(p==4)return s!=Shape::Plain;
    if(p==5)return s==Shape::Edited;
    return p<4||p==6||p==7;
}

// Only variants with a distinct, observable action at this API seam are counted.
static bool supports(unsigned p,Variant v){
    const bool write=p==0||p==2||p==4;
    const bool read=p==1||p==3;
    const bool move=p==5||p==7;
    const bool drop=p==6;
    switch(v){
    case Variant::BeforeThrow: case Variant::BeforeFalse: return write||move||drop;
    case Variant::AfterThrow: case Variant::AfterFalse: case Variant::LostAck: case Variant::PowerLoss: return write||move||drop;
    case Variant::PartialWrite: case Variant::CorruptWrite: return write;
    case Variant::StaleRead: case Variant::ShortRead: case Variant::ReadError: return read;
    case Variant::HashMismatch: return p==3;
    case Variant::RenameNoOp:return p==5;
    case Variant::DeleteNoOp:return drop;
    case Variant::Timeout: case Variant::WriteError:return write;
    }
    return false;
}
static string selected_moment(unsigned p,Variant v){
    if(p==1||p==3)return "read";
    if(v==Variant::StaleRead||v==Variant::HashMismatch||v==Variant::ShortRead||v==Variant::ReadError)return "read";
    if(v==Variant::BeforeThrow||v==Variant::BeforeFalse||v==Variant::Timeout||v==Variant::WriteError||v==Variant::RenameNoOp||v==Variant::DeleteNoOp)return "before";
    return "after";
}
static Fault fault_semantics(unsigned p,Variant v){
    if(v==Variant::BeforeThrow)return {"throw before mutation","target role absent/unchanged"};
    if(v==Variant::BeforeFalse)return {"return false before mutation","target role absent/unchanged"};
    if(v==Variant::AfterThrow)return {"mutate completely then throw","target mutation present, caller sees exception"};
    if(v==Variant::AfterFalse)return {"mutate completely then return false","target mutation present, caller sees false"};
    if(v==Variant::LostAck)return {"mutate completely then throw AckLost","mutation present, acknowledgement ambiguous"};
    if(v==Variant::PowerLoss)return {"complete targeted operation, commit durable snapshot, then throw Cut","restart reads committed snapshot; in-operation cuts are not modeled"};
    if(v==Variant::PartialWrite)return {"write first half only","target file contains exact partial prefix"};
    if(v==Variant::CorruptWrite)return {"write full value plus 0x21","target file SHA differs from intended SHA"};
    if(v==Variant::StaleRead)return {"return stale literal without reading target","observed value is stale literal"};
    if(v==Variant::HashMismatch)return {"return 64 zero hex digits","observed digest differs from stored bytes"};
    if(v==Variant::ShortRead)return {"return empty value","observed length is short"};
    if(v==Variant::ReadError)return {"throw ReadFault","read API does not return a value"};
    if(v==Variant::RenameNoOp)return {"return true without moving source","source remains; destination absent"};
    if(v==Variant::DeleteNoOp)return {"return true without deleting marker","marker remains"};
    if(v==Variant::Timeout)return {"throw TimeoutFault before write","target role absent; timeout distinguished"};
    if(v==Variant::WriteError)return {"throw WriteFault before write","target role absent; write error distinguished"};
    (void)p;return {"unsupported",""};
}

struct Cut{}; struct ReadFault{}; struct FsFault{}; struct AckLost{}; struct TimeoutFault{}; struct WriteFault{};
struct Disk {
    Tree files{{"other","keep"},{history2,string(32,'2')},{history3,string(32,'3')},
        {protected_original,string(32,'O')},{revision::identity,string(32,'a')}};
    Tree durable=files;
    EventSpec target{"","","",""}; Variant variant=Variant::BeforeFalse;
    bool fault=false;
    bool enabled=true,hit=false,duplicate=false,target_seen=false; unsigned hits=0,match_events=0,serial=0;
    bool observed=false; string observed_value="";
    Fault action{"none","none"}; string target_instance="none";
    std::vector<Event> events;
    bool fired(const EventSpec& e){
        const bool match=e.id==target.id&&e.op==target.op&&e.path==target.path&&e.moment==target.moment;
        const bool injected=event(e);
        if(match&&injected){
            if(variant==Variant::BeforeThrow)throw FsFault{};
            if(variant==Variant::PowerLoss)throw Cut{};
            if(variant==Variant::BeforeFalse||variant==Variant::Timeout||variant==Variant::WriteError)return true;
            if(variant==Variant::AfterThrow)throw FsFault{};
            if(variant==Variant::AfterFalse)return true;
            if(variant==Variant::LostAck)throw AckLost{};
        }
        return false;
    }
    Disk()=default;
    explicit Disk(const Tree& snapshot):files(snapshot),durable(snapshot),enabled(false){}
    void durable_commit(){durable=files;}
    bool event(const EventSpec& e){
        const string instance=e.id+"#"+std::to_string(++serial);
        events.push_back({instance,e.id,e.op,e.path,e.moment});
        if(e.id!=target.id||e.op!=target.op||e.path!=target.path||e.moment!=target.moment)return false;
        if(target_seen){++match_events;throw FsFault{};}
        target_seen=true;
        ++match_events;target_instance=instance;
        if(match_events>1)throw FsFault{};
        if(!enabled)return false;
        fault=true;
        ++hits;hit=true;action=fault_semantics(unsigned(std::distance(std::begin(points),std::find_if(std::begin(points),std::end(points),[&](const EventSpec& x){return x.id==e.id;}))),variant);
        return true;
    }
    bool has(const string& p){return files.count(p)!=0;}
    string text(const string& p){
        if(p==marker&&target.id=="E02_MARKER_READ"&&event({"E02_MARKER_READ","text",marker,"read"})){
            switch(variant){case Variant::StaleRead:observed=true;observed_value="value:stale";return "stale";case Variant::ShortRead:observed=true;observed_value="value:";return {};case Variant::ReadError:observed=true;observed_value="ReadFault";throw ReadFault{};default:break;}
        }
        const string result=has(p)?files.at(p):string{};
        if(p==marker&&target.id=="E02_MARKER_READ"){observed=true;observed_value="value:"+result;}
        return result;
    }
    string digest(const uint8_t* b,size_t n){return revision::digest_bytes(b,n);}
    string hash(const string& p){
        if(p==pending&&target.id=="E04_PENDING_HASH"&&event({"E04_PENDING_HASH","hash",pending,"read"})){
            if(variant==Variant::HashMismatch){const string result(64,'0');observed=true;observed_value="digest:"+result;return result;}
            if(variant==Variant::StaleRead){const string x="stale",result=digest(reinterpret_cast<const uint8_t*>(x.data()),x.size());observed=true;observed_value="digest:"+result;return result;}
            if(variant==Variant::ShortRead){const string result=digest(reinterpret_cast<const uint8_t*>(""),0);observed=true;observed_value="digest:"+result;return result;}
            if(variant==Variant::ReadError){observed=true;observed_value="ReadFault";throw ReadFault{};}
        }
        const string x=has(p)?files.at(p):string{},result=digest(reinterpret_cast<const uint8_t*>(x.data()),x.size());
        if(p==pending&&target.id=="E04_PENDING_HASH"){observed=true;observed_value="digest:"+result;}
        return result;
    }
    string key(){return string(32,'b');}
    bool listed(unsigned,bool expected,bool staged=false){return has(marker)==expected&&has(pending)==staged;}
    bool conflict(unsigned){return false;}
    bool put(const string& p,const uint8_t* b,size_t n){
        if(has(p))return false;
        string id=p==marker?"E01_MARKER_PUT":p==pending?"E03_PENDING_PUT":p==date_tmp?"E05_DATE_STAGE_PUT":"OTHER_PUT";
        EventSpec e{id,"put",p,"before"};
        const bool targeted=id==target.id;
        if(targeted&&target.moment=="before"&&enabled){
            const bool injected=event(e);
            if(duplicate&&injected)event(e);
            if(injected){
                if(variant==Variant::BeforeThrow)throw FsFault{};
                if(variant==Variant::PowerLoss)throw Cut{};
                if(variant==Variant::BeforeFalse)return false;
                if(variant==Variant::Timeout)throw TimeoutFault{};
                if(variant==Variant::WriteError)throw WriteFault{};
            }
        }
        string value(reinterpret_cast<const char*>(b),n);
        if(targeted&&enabled){
            if(variant==Variant::PartialWrite)value=value.substr(0,value.size()/2);
            if(variant==Variant::CorruptWrite)value+='!';
        }
         files[p]=value;
        if(targeted&&target.moment=="after"&&enabled){
            EventSpec after=e;after.moment="after";const bool injected=event(after);
            if(duplicate&&injected)event(after);
            if(injected&&variant==Variant::AfterThrow)throw FsFault{};
             if(injected&&variant==Variant::PowerLoss){durable_commit();throw Cut{};}
            if(injected&&variant==Variant::AfterFalse)return false;
            if(injected&&variant==Variant::LostAck)throw AckLost{};
        }
         durable_commit();
         return true;
    }
    bool move(const string& a,const string& b){
        if(!has(a)||has(b))return false;
        string id=a==meta+".TMP"&&b==meta?"E06_EDIT_META_PUBLICATION":a==pending&&b==original?"E08_FINAL_RENAME":"OTHER_MOVE";
        EventSpec e{id,"move",a+"->"+b,"before"};bool targeted=id==target.id;
        const bool before=targeted&&target.moment=="before"&&enabled?event(e):false;
        if(duplicate&&before)event(e);
        if(before){
            if(variant==Variant::BeforeThrow)throw FsFault{};
            if(variant==Variant::PowerLoss)throw Cut{};
            if(variant==Variant::BeforeFalse)return false;
            if(variant==Variant::RenameNoOp)return true;
        }
        files[b]=files.at(a);files.erase(a);
         if(targeted&&target.moment=="after"&&enabled){EventSpec after=e;after.moment="after";const bool injected=event(after);if(duplicate&&injected)event(after);if(injected&&variant==Variant::AfterThrow)throw FsFault{};if(injected&&variant==Variant::PowerLoss){durable_commit();throw Cut{};}if(injected&&variant==Variant::AfterFalse)return false;if(injected&&variant==Variant::LostAck)throw AckLost{};}
         durable_commit();
         return true;
    }
    bool drop(const string& p){
        if(!has(p))return false;
        string id=p==marker?"E07_MARKER_REMOVE":"OTHER_DROP";EventSpec e{id,"drop",p,"before"};
        const bool targeted=id==target.id;const bool before=targeted&&target.moment=="before"&&enabled?event(e):false;
        if(duplicate&&before)event(e);
        if(before){if(variant==Variant::BeforeThrow)throw FsFault{};if(variant==Variant::PowerLoss)throw Cut{};if(variant==Variant::BeforeFalse)return false;if(variant==Variant::DeleteNoOp)return true;}
        files.erase(p);
         if(targeted&&target.moment=="after"&&enabled){EventSpec after=e;after.moment="after";const bool injected=event(after);if(duplicate&&injected)event(after);if(injected&&variant==Variant::AfterThrow)throw FsFault{};if(injected&&variant==Variant::PowerLoss){durable_commit();throw Cut{};}if(injected&&variant==Variant::AfterFalse)return false;if(injected&&variant==Variant::LostAck)throw AckLost{};}
         durable_commit();
         return true;
    }
};

using Tx=shot::CaptureWrite<Disk>;
static const uint8_t* bytes(const string& s){return reinterpret_cast<const uint8_t*>(s.data());}
struct Case { Shape shape; unsigned point; Variant variant; Control control=Control::None; };
struct Outcome { bool pass=false, reached=false; string first,restart,first_expected,crash_oracle,restart_oracle,expected_action,read_expected,read_actual; Tree before,crash,after,crash_expected,restart_expected; Disk disk; };
static bool invoke(Disk& d,Shape s){
    Tx tx(d,31);if(!tx.begin(bytes(raw),raw.size()))return false;
    if(s!=Shape::Plain&&!tx.stamp(stamp))return false;
    if(s==Shape::Edited&&!tx.copy(bytes(copy),copy.size(),"null"))return false;
    return tx.finish();
}
static string sha(const string& x){return revision::digest_bytes(bytes(x),x.size());}
static bool control_self_test(Control control,bool control_failed,bool baseline_passed){
    return control!=Control::None&&control_failed&&baseline_passed;
}
static bool power_loss_after_durable(const Case& c);
static string state(const Tree& t){string out;for(const auto& kv:t)out+=kv.first+"="+sha(kv.second)+";";return out;}
static string clean(string x){for(char& c:x)if(c=='\t'||c=='\r'||c=='\n')c=' ';return x;}
static string crash_semantics(const Case& c){
    if(c.variant==Variant::PowerLoss)return power_loss_after_durable(c)?"after_durable_operation":"unsupported_before_durable";
    return "n/a";
}
static string restart_policy(const Case& c){
    return c.variant==Variant::PowerLoss?"one_recovery_retry_from_durable_snapshot":"new_disk_from_crash_snapshot";
}
static string expect_first(const Case& c){
    switch(c.variant){
    case Variant::BeforeThrow:return "io_throw";
    case Variant::BeforeFalse:return "false";
    case Variant::AfterThrow:return "io_throw";
    case Variant::AfterFalse:return "false";
    case Variant::PartialWrite:case Variant::CorruptWrite:return "false";
    case Variant::LostAck:return "lost_ack";
    case Variant::StaleRead:case Variant::HashMismatch:case Variant::ShortRead:return "false";
    case Variant::ReadError:return "read_error";
    case Variant::RenameNoOp:case Variant::DeleteNoOp:return "false";
    case Variant::Timeout:return "timeout";
    case Variant::WriteError:return "write_error";
    case Variant::PowerLoss:return "power_loss_cut";
    }
    (void)c;return "unsupported";
}
static string expected_observation(const Case& c){
    switch(c.variant){
    case Variant::StaleRead:return c.point==3?"digest:"+sha("stale"):"value:stale";
    case Variant::ShortRead:return c.point==3?"digest:"+sha(""):"value:";
    case Variant::ReadError:return "ReadFault";
    case Variant::HashMismatch:return "digest:"+string(64,'0');
    default:return "not-a-read-fault";
    }
}
static bool protected_roles(const Tree& b,const Tree& a){
    for(const auto& p:b)if((p.first=="other"||p.first==history2||p.first==history3||p.first==protected_original||p.first==revision::identity)&&(!a.count(p.first)||a.at(p.first)!=p.second))return false;
    return true;
}
static bool role_oracle(const Case& c,const Tree& expected,const Tree& actual){
    (void)c;
    if(!protected_roles(expected,actual))return false;
    return expected==actual;
}
static bool snapshot_oracles_pass(const Case& c,const Tree& crash_expected,const Tree& crash,
                                  const Tree& restart_expected,const Tree& after){
    return role_oracle(c,crash_expected,crash)&&role_oracle(c,restart_expected,after);
}
static string cap_value(const Tree& start){return "CAP1 "+start.at(revision::identity)+" 31 "+sha(raw);}
static string meta_value(const Tree& start){
    return "{\"version\":1,\"source_id\":\""+start.at(revision::identity)+"\",\"number\":31,\"original_sha256\":\""+sha(raw)+"\",\"edit_sha256\":\""+sha(copy)+"\",\"recipe\":null}";
}
static string transformed_write(const string& value,Variant v){
    if(v==Variant::PartialWrite)return value.substr(0,value.size()/2);
    if(v==Variant::CorruptWrite)return value+"!";
    return value;
}
static bool after_mutation(Variant v){
    return v==Variant::AfterThrow||v==Variant::AfterFalse||v==Variant::LostAck||v==Variant::PowerLoss;
}
static bool power_loss_after_durable(const Case& c){
    return c.variant==Variant::PowerLoss&&selected_moment(c.point,c.variant)=="after";
}
static Tree power_loss_crash_expected(const Case& c,const Tree& start){
    // Contract: this runner injects Cut only after the named operation has
    // completed and committed its durable snapshot.  The switch is explicit
    // per event point and shape so an unsupported seam cannot inherit RAM.
    Tree expected=start;
    const string cap=cap_value(start);
    switch(c.point){
    case 0: expected[marker]=cap; break;
    case 1: expected[marker]=cap; break;
    case 2: expected[marker]=cap;expected[pending]=raw;break;
    case 3: expected[marker]=cap;expected[pending]=raw;break;
    case 4:
        expected[marker]=cap;expected[pending]=raw;
        if(c.shape==Shape::Dated||c.shape==Shape::Edited)expected[date_tmp]=stamp;
        break;
    case 5:
        expected[marker]=cap;expected[pending]=raw;expected[date]=stamp;
        expected[edit]=copy;expected[meta]=meta_value(start);
        break;
    case 6:
        expected[marker]=cap;expected[pending]=raw;
        if(c.shape==Shape::Dated||c.shape==Shape::Edited)expected[date]=stamp;
        if(c.shape==Shape::Edited){expected[edit]=copy;expected[meta]=meta_value(start);}
        expected.erase(marker);break;
    case 7:
        expected.erase(pending);
        if(c.shape==Shape::Dated||c.shape==Shape::Edited)expected[date]=stamp;
        if(c.shape==Shape::Edited){expected[edit]=copy;expected[meta]=meta_value(start);}
        expected[original]=raw;break;
    default: return {};
    }
    return expected;
}
static Tree expected_crash(const Case& c,const Tree& start){
    if(power_loss_after_durable(c))return power_loss_crash_expected(c,start);
    Tree expected=start;
    const string cap=cap_value(start);
    if(c.point==0){
        if(after_mutation(c.variant)||c.variant==Variant::PartialWrite||c.variant==Variant::CorruptWrite)
            expected[marker]=transformed_write(cap,c.variant);
        return expected;
    }
    expected[marker]=cap;
    if(c.point==1)return expected;
    if(c.point==2){
        if(after_mutation(c.variant)||c.variant==Variant::PartialWrite||c.variant==Variant::CorruptWrite)
            expected[pending]=transformed_write(raw,c.variant);
        return expected;
    }
    expected[pending]=raw;
    if(c.point==3)return expected;
    if(c.point==4){
        if(after_mutation(c.variant)||c.variant==Variant::PartialWrite||c.variant==Variant::CorruptWrite)
            expected[date_tmp]=transformed_write(stamp,c.variant);
        return expected;
    }
    if(c.shape!=Shape::Plain)expected[date]=stamp;
    if(c.shape==Shape::Edited){
        expected[edit]=copy;
        const string metadata=meta_value(start);
        if(c.point==5){
            if(after_mutation(c.variant))expected[meta]=metadata;
            else expected[meta+".TMP"]=metadata;
            return expected;
        }
        expected[meta]=metadata;
    }
    if(c.point==6){if(after_mutation(c.variant))expected.erase(marker);return expected;}
    if(c.point==7){
        expected.erase(marker);
        if(after_mutation(c.variant)){
            expected.erase(pending);expected[original]=raw;
        }
        return expected;
    }
    return expected;
}
static Tree expected_restart(const Case& c,const Tree& crash){
    if(crash.count(marker)||crash.count(original)||crash.count(date))return crash;
    Tree expected=crash;
    if(crash.count(pending)){
        if(crash.count(edit)||crash.count(meta)||crash.count(date)||crash.count(date_tmp))return crash;
        expected[marker]=cap_value(crash);return expected;
    }
    expected[original]=raw;
    if(c.shape!=Shape::Plain)expected[date]=stamp;
    if(c.shape==Shape::Edited){expected[edit]=copy;expected[meta]=meta_value(crash);}
    return expected;
}
static Tree power_loss_restart_expected(const Case& c,const Tree& crash){
    // Explicit restart contract per supported event/shape. At E07 the sole
    // retry can recreate CAP but cannot replace the already staged TMP.
    Tree expected=crash;
    switch(c.point){
    case 0: case 1: case 2: case 3: case 4: case 5: case 7:
        switch(c.shape){case Shape::Plain:case Shape::Dated:case Shape::Edited:return expected;}
        break;
    case 6:
        switch(c.shape){
        case Shape::Plain: expected[marker]=cap_value(crash);return expected;
        case Shape::Dated:case Shape::Edited:return expected;
        }
        break;
    }
    return {};
}
static Outcome run_case(const Case& c){
    Outcome o;Disk d;d.target=points[c.point];d.variant=c.variant;
    d.target.moment=selected_moment(c.point,c.variant);
    if(c.control==Control::WrongTarget){d.target.id="NOT_A_REAL_TARGET";d.target.op="not-an-operation";d.target.path="/not-a-role";}
    if(c.control==Control::Unreachable){d.target=points[4];d.target.moment="before";}
    if(c.control==Control::Disabled)d.enabled=false;
    if(c.control==Control::Repeated)d.duplicate=true;
    o.before=d.files;string first="";
    try{first=invoke(d,c.shape)?"success":"false";}catch(const Cut&){first="power_loss_cut";}catch(const ReadFault&){first="read_error";}catch(const AckLost&){first="lost_ack";}catch(const TimeoutFault&){first="timeout";}catch(const WriteFault&){first="write_error";}catch(const FsFault&){first=c.control==Control::Repeated?"repeated_event":c.variant==Variant::BeforeThrow||c.variant==Variant::AfterThrow?"io_throw":"duplicate_event";}catch(...){first="exception";}
    o.first=first;o.first_expected=expect_first(c);o.read_expected=expected_observation(c);o.read_actual=d.observed?d.observed_value:"no-observation";o.reached=d.fault;o.disk=d;
    o.crash=c.variant==Variant::PowerLoss?d.durable:d.files;
    Disk restart(o.crash);string restarted="";
    try{restarted=invoke(restart,c.shape)?"success":"false";}catch(...){restarted="exception";}
    o.restart=restarted;o.after=restart.files;o.crash_expected=expected_crash(c,o.before);o.restart_expected=power_loss_after_durable(c)?power_loss_restart_expected(c,o.crash):expected_restart(c,o.crash);
    o.crash_oracle=role_oracle(c,o.crash_expected,o.crash)?"PASS":"FAIL";
    o.restart_oracle=role_oracle(c,o.restart_expected,o.after)?"PASS":"FAIL";
    o.expected_action=fault_semantics(c.point,c.variant).action;
    const bool observations_ok=o.read_expected=="not-a-read-fault"||(o.read_expected==o.read_actual&&d.observed);
    o.pass=o.reached&&o.first==o.first_expected&&observations_ok&&o.crash_oracle=="PASS"&&o.restart_oracle=="PASS";
    if(c.control!=Control::None){
        return o;
    }
    return o;
}

static void append_tsv_row(std::ofstream& out,unsigned id,const Case& c,const Outcome& o){
    out<<id<<'\t'<<shape_name(c.shape)<<'\t'<<clean(point_shape_sequence(c.shape))<<'\t'<<points[c.point].id<<'\t'<<points[c.point].op<<'\t'<<clean(points[c.point].path)<<'\t'<<selected_moment(c.point,c.variant)<<'\t'<<variant_name(c.variant)<<'\t'<<clean(o.expected_action)<<'\t'<<(o.reached?"yes":"no")<<'\t'<<o.first_expected<<'\t'<<o.first<<'\t'<<o.read_expected<<'\t'<<o.read_actual<<'\t'<<crash_semantics(c)<<'\t'<<restart_policy(c)<<'\t'<<clean(state(o.disk.durable))<<'\t'<<clean(state(o.crash_expected))<<'\t'<<clean(state(o.crash))<<'\t'<<o.crash_oracle<<'\t'<<clean(state(o.restart_expected))<<'\t'<<o.restart<<'\t'<<o.restart_oracle<<'\t'<<clean(state(o.after))<<'\t'<<(o.pass?"PASS":"FAIL")<<'\n';
}

int main(int argc,char** argv){
    const string path=argc>1?argv[1]:"capture_failure_matrix.tsv";
    std::ofstream out(path,std::ios::trunc),controls(path+".controls.log",std::ios::trunc),summary(path+".summary",std::ios::trunc);
    CHECK(out.good()&&controls.good()&&summary.good());
    out<<"case_id\tshape\tapi_sequence\tevent_id\toperation\tpath\tevent_moment\tvariant\tinjector_action\tfault_reached\tfirst_expected\tfirst_actual\tread_expected\tread_actual\tcrash_semantics\trestart_policy\tdurable_snapshot_roles_and_sha256\tcrash_expected_roles_and_sha256\tcrash_actual_roles_and_sha256\tcrash_oracle\trestart_expected_roles_and_sha256\trestart_actual\trestart_oracle\trestart_actual_roles_and_sha256\tcase_result\n";
    controls<<"control\tentry_point\tresult\tfault_reached\tfirst_result\tcrash_oracle\trestart_oracle\n";
    unsigned attempted=0,executed=0,passed=0,controls_pass=0,unreachable=0;std::set<string> unique;
    for(unsigned p=0;p<8;++p)for(unsigned v=0;v<16;++v)for(unsigned s=0;s<3;++s){
        const Shape shape=Shape(s);const Variant variant=Variant(v);
        if(!reachable(shape,p)||!supports(p,variant)){++unreachable;continue;}
        ++attempted;Case c{shape,p,variant};
        const string key=string(points[p].id)+"|"+variant_name(variant)+"|"+shape_name(shape);CHECK(unique.insert(key).second);
        Outcome o=run_case(c);++executed;if(o.pass)++passed;append_tsv_row(out,executed,c,o);
    }
    const struct {Control control;const char* name;Shape shape;unsigned point;Variant variant;} checks[]={
        {Control::WrongTarget,"wrong_target",Shape::Dated,0,Variant::BeforeFalse},
        {Control::Unreachable,"unreachable_event",Shape::Plain,0,Variant::BeforeFalse},
        {Control::Repeated,"repeated_event",Shape::Dated,0,Variant::BeforeFalse},
        {Control::Disabled,"disabled_injector",Shape::Dated,0,Variant::BeforeFalse}
    };
    for(const auto& check:checks){Case c{check.shape,check.point,check.variant,check.control};Outcome o=run_case(c);Case baseline_case{check.shape,check.point,check.variant};Outcome baseline=run_case(baseline_case);const bool expected_event_error=check.control==Control::Repeated?o.first=="repeated_event":!o.reached;const bool natural_fail=!o.pass&&expected_event_error;const bool self_test=control_self_test(check.control,natural_fail,baseline.pass);if(natural_fail&&self_test)++controls_pass;controls<<check.name<<"\trun_case\t"<<(natural_fail&&self_test?"FAIL_EXPECTED":"UNEXPECTED_PASS")<<'\t'<<(o.reached?"yes":"no")<<'\t'<<o.first<<'\t'<<o.crash_oracle<<'\t'<<o.restart_oracle<<"\tbaseline="<<(baseline.pass?"PASS":"FAIL")<<"\t"<<(self_test?"natural-oracle-rejects-control":"SELF_TEST_FAIL")<<'\n';}
     unsigned power_loss_cases=0;for(unsigned p=0;p<8;++p)for(unsigned s=0;s<3;++s){Case c{Shape(s),p,Variant::PowerLoss};if(reachable(c.shape,p)&&supports(p,c.variant))++power_loss_cases;}
     summary<<"reachable_cases="<<attempted<<"\nunique_cases="<<unique.size()<<"\nexecuted_cases="<<executed<<"\npass="<<passed<<"\nfail="<<(executed-passed)<<"\nunreachable_event_shape_variant_combinations="<<unreachable<<"\npower_loss_after_durable_scenarios="<<power_loss_cases<<"\npower_loss_unsupported_or_unreachable_excluded=9\nnegative_controls_expected_fail_pass="<<controls_pass<<"\nnegative_controls=4\nnegative_oracle_self_checks=2\n";
    std::cout<<"capture_failure_matrix reachable="<<attempted<<" unique="<<unique.size()<<" executed="<<executed<<" pass="<<passed<<" fail="<<(executed-passed)<<" unreachable="<<unreachable<<'\n';
    std::cout<<"negative_fault_controls expected_fail_pass="<<controls_pass<<"/4 log="<<path<<".controls.log\n";
     const Case negative{Shape::Dated,7,Variant::PowerLoss};
     const Outcome negative_outcome=run_case(negative);
     Tree broken=negative_outcome.crash_expected;
     broken[original]="broken-oracle";
     const bool normal_oracles_pass=snapshot_oracles_pass(negative,negative_outcome.crash_expected,negative_outcome.crash,negative_outcome.restart_expected,negative_outcome.after);
     const bool broken_oracle_rejected=normal_oracles_pass&&!snapshot_oracles_pass(negative,broken,negative_outcome.crash,negative_outcome.restart_expected,negative_outcome.after);
     controls<<"broken_expected_crash\toracle_self_check\t"<<(broken_oracle_rejected?"REJECTED":"SELF_TEST_FAIL")<<"\t"<<(negative_outcome.reached?"yes":"no")<<"\t"<<negative_outcome.first<<"\t"<<negative_outcome.crash_oracle<<"\t"<<negative_outcome.restart_oracle<<"\tintentionally-corrupted-expected-state\n";
     Case disabled{Shape::Dated,7,Variant::PowerLoss,Control::Disabled};
     const Outcome disabled_outcome=run_case(disabled);
     const bool disabled_injector_rejected=!disabled_outcome.reached&&disabled_outcome.first!="power_loss_cut"&&disabled_outcome.pass==false;
      controls<<"disabled_power_loss_injector\tinjector_self_check\t"<<(disabled_injector_rejected?"REJECTED":"SELF_TEST_FAIL")<<"\t"<<(disabled_outcome.reached?"yes":"no")<<"\t"<<disabled_outcome.first<<"\t"<<disabled_outcome.crash_oracle<<"\t"<<disabled_outcome.restart_oracle<<"\tinjector-disabled-must-not-pass\n";
      std::cerr<<"self_checks broken_oracle="<<(broken_oracle_rejected?"REJECTED":"FAIL")<<" disabled_injector="<<(disabled_injector_rejected?"REJECTED":"FAIL")<<" disabled_reached="<<(disabled_outcome.reached?"yes":"no")<<" disabled_first="<<disabled_outcome.first<<" disabled_pass="<<(disabled_outcome.pass?"true":"false")<<" crash="<<negative_outcome.crash_oracle<<'\n';
      CHECK(broken_oracle_rejected&&disabled_injector_rejected);
      CHECK(executed==attempted&&unique.size()==attempted&&passed==executed&&controls_pass==4);
      out.close();controls.close();summary.close();
}
