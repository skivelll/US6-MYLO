#pragma once
#include "photo_delete_http.hpp"

// One dispatcher, one Runtime, one UI/storage task. Distinct transport
// leases never enter the storage service concurrently. A physical medium
// loss discards only volatile ownership; it must not attempt FAT cleanup.
namespace mylo::delete_dispatch {
using std::string;
enum class Surface { Closed, Cdc, Http };
template<class Engine,class Signals> class Dispatcher {
    Engine& engine;
    Signals& signal;
    Surface mode=Surface::Closed;
    uint64_t boundary=0,serial=0,owner=0,last=0;
    string token,previousToken;
    bool prepared=false,fastPrepared=false,inside=false;

    using string_view=std::string_view;
    using Request=delete_http::Request;
    using Reply=delete_http::Reply;
    struct Guard{
        bool& active;
        explicit Guard(bool& v):active(v){active=true;}
        ~Guard(){active=false;}
    };
    void clearVolatile(){
        owner=0;token.clear();prepared=fastPrepared=false;last=0;
    }
    bool fault(){
        engine.detach();clearVolatile();
        mode=Surface::Closed;boundary=0;
        signal.storageUncertain();return false;
    }
    bool revoke(){
        if(owner&&engine.set_session(0)!=mutations::Code::Ok)return fault();
        clearVolatile();return true;
    }
    bool pollRuntime(){
        if(!engine.attached())return true;
        const auto rc=engine.poll();
        if(rc==mutations::Code::Expired)return revoke();
        if(rc==mutations::Code::Ok||rc==mutations::Code::Busy)return true;
        return fault();
    }
    uint64_t time()const{return signal.seconds();}
    void expire(){
        if(!owner)return;
        const auto now=time();
        if(now<last||now-last>=uint64_t(prepared?120:300)){
            if(pollRuntime())revoke();
        }
    }
    bool issue(Surface s){
        if(mode!=s||serial==UINT64_MAX)return false;
        string fresh;
        if(s==Surface::Http){
            fresh=signal.token();
            if(!delete_usb::protocol::hex(fresh,32)||fresh==previousToken)return false;
        }
        owner=++serial;token=std::move(fresh);last=time();
        if(s==Surface::Http)previousToken=token;
        return true;
    }
    string dispatch(uint64_t authenticated,string_view bytes){
        using namespace delete_usb::protocol;
        if(!authenticated||authenticated!=owner)return failure(mutations::Code::Forbidden);
        Fields fields(bytes,fastPrepared&&(mode==Surface::Cdc||mode==Surface::Http)?fastRequest:1024);
        if(!fields.parse())return failure(mutations::Code::Invalid);
        const auto op=fields.get("op");
        if(bytes.size()>1024&&op!="photo_put_chunk2")return failure(mutations::Code::Invalid);
        if(op=="photo_put_chunk2"&&!fastPrepared)return failure(mutations::Code::Forbidden);
        if((op=="photo_put_prepare"||op=="photo_put_chunk")&&mode!=Surface::Cdc)
            return failure(mutations::Code::Forbidden);
        const bool armed=engine.attached();
        auto response=engine.request(owner,bytes);
        last=time();
        if(armed&&response.find("\"code\":\"RECOVERY_REQUIRED\"")!=string::npos){
            // A real runtime may have started applying a mutation. Close the
            // runtime without cleanup, invalidate caches and deny all later FAT
            // use until the board has reconciled; do not treat as success.
            fault();
            return response;
        }
        if(prepared&&op=="photo_commit"&&response.find("\"ok\":true")!=string::npos&&
           response.find("\"state\":\"DONE\"")!=string::npos)signal.catalogueChanged();
        if(((op=="photo_prepare"&&response.find("\"state\":\"READY\"")!=string::npos)||
            ((op=="photo_put_prepare"||op=="photo_put_prepare2")&&response.find("\"state\":\"RECEIVING\"")!=string::npos))&&
           response.find("\"ok\":true")!=string::npos){prepared=true;fastPrepared=op=="photo_put_prepare2";}
        if((op=="photo_commit"||op=="photo_abort")&&
           (response.find("\"state\":\"DONE\"")!=string::npos||
            response.find("\"state\":\"ABORTED\"")!=string::npos||
            response.find("\"code\":\"EXPIRED\"")!=string::npos))prepared=fastPrepared=false;
        if((op=="photo_put_chunk"||op=="photo_put_chunk2")&&(response.find("\"code\":\"BAD_HASH\"")!=string::npos||
           response.find("\"code\":\"BAD_JPEG\"")!=string::npos||response.find("\"code\":\"BAD_RECIPE\"")!=string::npos||
           response.find("\"code\":\"IO_ERROR\"")!=string::npos||response.find("\"code\":\"EXPIRED\"")!=string::npos))prepared=fastPrepared=false;
        return response;
    }
    struct HttpEndpoint {
        Dispatcher& d;
        static constexpr bool supported=true;
        delete_http::Lease acquire(){
            // caps carries no identity. A new browser must not evict an
            // existing READY plan; after terminal/idle result it may acquire.
            if(d.mode!=Surface::Http||d.prepared)return {};
            // Entropy failure must not revoke another lease or create authority.
            const auto prior=d.owner;
            const auto oldToken=d.token;
            const auto oldLast=d.last;
            if(!d.issue(Surface::Http)){d.owner=prior;d.token=oldToken;d.last=oldLast;return {};}
            const auto fresh=d.owner;
            if(prior&&d.engine.set_session(0)!=mutations::Code::Ok){d.fault();return {};}
            return {fresh,d.token};
        }
        uint64_t identify(string_view proof){
            return d.mode==Surface::Http&&d.owner&&proof==d.token?d.owner:0;
        }
        string wire(uint64_t o,string_view bytes){
            auto r=d.dispatch(o,bytes);
            if(r.find("\"photo_mutations\":0")!=string::npos)d.revoke();
            return r;
        }
    };
public:
    Dispatcher(Engine& e,Signals& s):engine(e),signal(s){}
    Dispatcher(const Dispatcher&)=delete;
    Dispatcher& operator=(const Dispatcher&)=delete;
    // A large frame is legal only for the already prepared v2 PUT on this
    // exact CDC owner boundary. This does not grant storage authority.
    bool extendedReady()const{return signal.onWorker()&&!inside&&mode==Surface::Cdc&&owner&&fastPrepared;}
    bool select(Surface s,uint64_t epoch){
        if(!signal.onWorker()||inside||(s!=Surface::Closed&&!epoch))return false;
        if(s==mode&&epoch==boundary)return true;
        Guard g(inside);if(!revoke())return false;
        mode=s;boundary=epoch;return true;
    }
    void disconnect(Surface s){
        if(!signal.onWorker()||inside||s!=mode)return;
        Guard g(inside);revoke();mode=Surface::Closed;boundary=0;
    }
    void mediumLost(){
        if(!signal.onWorker()||inside)return;
        Guard g(inside);engine.detach();clearVolatile();mode=Surface::Closed;boundary=0;
    }
    void poll(){
        if(!signal.onWorker()||inside)return;
        Guard g(inside);expire();(void)pollRuntime();
    }
    string cdc(uint64_t epoch,string_view message){
        using namespace delete_usb::protocol;
        if(!signal.onWorker()||inside)return failure(mutations::Code::Busy);
        if(mode!=Surface::Cdc||!epoch||boundary!=epoch)return failure(mutations::Code::Forbidden);
        Guard g(inside);expire();
        if(mode!=Surface::Cdc)return failure(mutations::Code::Recovery);
        if(!owner&&!issue(Surface::Cdc))return failure(mutations::Code::Recovery);
        return dispatch(owner,message);
    }
    Reply http(const Request& req){
        if(!signal.onWorker()||inside)return delete_http::error(423,"BUSY");
        if(mode!=Surface::Http)return delete_http::error(403,"FORBIDDEN");
        Guard g(inside);expire();
        if(mode!=Surface::Http||!engine.attached()){
            delete_http::Unavailable disabled;
            return delete_http::route(disabled,req);
        }
        HttpEndpoint endpoint{*this};
        return delete_http::route(endpoint,req);
    }
};
} // namespace mylo::delete_dispatch