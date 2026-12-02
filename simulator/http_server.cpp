#include "http_server.hpp"
#include "mylo/gallery.hpp"
#include "mylo/transfer.hpp"
#ifdef _WIN32
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <map>
#include <random>
#include <sstream>
#include <thread>

namespace mylo {
namespace {
#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket invalid_socket = INVALID_SOCKET;
void close_socket(Socket socket) { closesocket(socket); }
#else
using Socket = int;
constexpr Socket invalid_socket = -1;
void close_socket(Socket socket) { close(socket); }
#endif
bool send_bytes(Socket socket, const char* bytes, std::size_t size,const std::atomic<bool>* running=nullptr) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    while (size) {
        if((running && !*running)||std::chrono::steady_clock::now()>=deadline) return false;
        const auto length = static_cast<int>(std::min(size, std::size_t{8192}));
#ifdef MSG_NOSIGNAL
        const int sent = static_cast<int>(send(socket, bytes, length, MSG_NOSIGNAL));
#else
        const int sent = static_cast<int>(send(socket, bytes, length, 0));
#endif
        if (sent <= 0) return false;
        bytes += sent; size -= static_cast<unsigned>(sent);
    }
    return true;
}
void response(Socket socket, int status, const std::string& body, const char* type="text/plain; charset=utf-8",const std::atomic<bool>* running=nullptr) {
    const auto header = "HTTP/1.1 " + std::to_string(status) + " Response\r\nConnection: close\r\n"
        "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nContent-Type: " + type +
        "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n";
    if (send_bytes(socket, header.data(), header.size(),running)) send_bytes(socket, body.data(), body.size(),running);
}
bool parse_query(const std::string& query, std::map<std::string,std::string>& result) {
    std::size_t start=0;
    while (start < query.size()) {
        const auto end=query.find('&',start); const auto pair=query.substr(start,end-start);
        const auto equal=pair.find('=');
        if(equal==std::string::npos || equal==0 || !result.emplace(pair.substr(0,equal),pair.substr(equal+1)).second)
            return false;
        if(end==std::string::npos) break;
        start=end+1;
    }
    return result.size()<=3;
}
}
struct HostGalleryServer::Impl {
    std::atomic<Socket> listener{invalid_socket};
    std::atomic<bool> running{false};
    std::thread worker;
    std::filesystem::path root;
    std::string token;
    unsigned port=0;
    void reply(Socket client,int code,const std::string& body,const char* type="text/plain; charset=utf-8") {
        response(client,code,body,type,&running);
    }
#ifdef _WIN32
    bool winsock=false;
    Impl() { WSADATA data{}; winsock=WSAStartup(MAKEWORD(2,2),&data)==0; }
    ~Impl() { if(winsock) WSACleanup(); }
#endif
    void serve(Socket client) {
#ifdef _WIN32
        DWORD timeout=1000;
        setsockopt(client,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<const char*>(&timeout),sizeof(timeout));
        setsockopt(client,SOL_SOCKET,SO_SNDTIMEO,reinterpret_cast<const char*>(&timeout),sizeof(timeout));
#else
        timeval timeout{1,0};
        setsockopt(client,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
        setsockopt(client,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout));
#ifdef SO_NOSIGPIPE
        int no_sigpipe=1; setsockopt(client,SOL_SOCKET,SO_NOSIGPIPE,&no_sigpipe,sizeof(no_sigpipe));
#endif
#endif
        std::string request; char chunk[1024];
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
        while(running && std::chrono::steady_clock::now()<deadline &&
              request.find("\r\n\r\n")==std::string::npos && request.size()<4096) {
            const int got=static_cast<int>(recv(client,chunk,sizeof(chunk),0));
            if(got<=0) return;
            request.append(chunk,static_cast<unsigned>(got));
        }
        if(!running) return;
        if(request.size()>4096 || request.find("\r\n\r\n")==std::string::npos) { reply(client,400,"Bad request"); return; }
        std::istringstream first(request.substr(0,request.find("\r\n")));
        std::string method,target,protocol; first>>method>>target>>protocol;
        if(method!="GET") { reply(client,405,"Read-only gallery"); return; }
        if(target.size()>512 || protocol!="HTTP/1.1") { reply(client,400,"Bad request"); return; }
        const auto question=target.find('?'); const auto route=target.substr(0,question);
        std::map<std::string,std::string> query;
        if(question==std::string::npos || !parse_query(target.substr(question+1),query) || query["token"]!=token) {
            reply(client,401,"Open the link shown by MYLO simulator"); return;
        }
        if(route=="/download") {
            const auto name=query["name"];
            if(!parse_photo_filename(name)) { reply(client,400,"Invalid photo name"); return; }
            const auto path=root/"DCIM/100MYLO"/name; std::error_code ec;
            if(std::filesystem::is_symlink(path,ec) || ec || !std::filesystem::is_regular_file(path,ec) || ec) {
                reply(client,404,"Photo not found"); return;
            }
            std::ifstream file(path,std::ios::binary|std::ios::ate);
            const auto size=file.tellg();
            if(!file || size<0) { reply(client,404,"Photo not found"); return; }
            file.seekg(0);
            const std::string header="HTTP/1.1 200 OK\r\nConnection: close\r\nCache-Control: no-store\r\n"
                "Content-Type: image/jpeg\r\nX-Content-Type-Options: nosniff\r\nContent-Disposition: inline; filename=\""+
                name+"\"\r\nContent-Length: "+std::to_string(static_cast<long long>(size))+"\r\n\r\n";
            if(!send_bytes(client,header.data(),header.size(),&running)) return;
            char buffer[8192];
            while(running && file) {
                file.read(buffer,sizeof(buffer));
                if(file.gcount() && !send_bytes(client,buffer,static_cast<std::size_t>(file.gcount()),&running)) break;
            }
            return;
        }
        if(route!="/") { reply(client,404,"Not found"); return; }
        unsigned before=1000000;
        if(query.count("before")) {
            const auto value=query["before"];
            if(value.empty() || value.size()>7 || value.find_first_not_of("0123456789")!=std::string::npos) {
                reply(client,400,"Invalid page"); return;
            }
            before=static_cast<unsigned>(std::stoul(value));
            if(before>1000000) { reply(client,400,"Invalid page"); return; }
        }
        const auto page=Gallery(root).page(before,6,[this]{return !running;});
        if(!running) return;
        if(page.error!=GalleryError::None) { reply(client,503,"Photo storage unavailable"); return; }
        std::ostringstream html;
        html<<"<!doctype html><html lang=ru><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
            "<title>US6:MYLO — фотографии</title><style>body{font:18px system-ui;margin:24px;max-width:850px}"
            "img{max-width:100%;max-height:320px;display:block}article{margin:28px 0}a{display:inline-block;padding:8px 0}</style>"
            "<h1>US6:MYLO</h1><p>Фотографии симулятора · доступ только для чтения</p>";
        for(const auto& photo:page.photos) {
            const auto name=photo_filename({photo.number,0});
            const auto link="/download?token="+token+"&amp;name="+name;
            html<<"<article><img loading=lazy src='"<<link<<"' alt='"<<name<<"'><a download='"<<name<<"' href='"<<link<<"'>Скачать "<<name<<"</a></article>";
            // Derived names are discovered by canonical numeric allowlist, not arbitrary paths.
            std::error_code ec;
            for(std::filesystem::directory_iterator it(root/"DCIM/100MYLO",ec),end;running&&!ec&&it!=end;it.increment(ec)) {
                const auto edit=it->path().filename().string(); const auto parsed=parse_photo_filename(edit);
                if(parsed && parsed->number==photo.number && parsed->edit)
                    html<<"<a download='"<<edit<<"' href='/download?token="<<token<<"&amp;name="<<edit<<"'>Копия "<<edit<<"</a><br>";
            }
        }
        if(!running) return;
        if(page.photos.empty()) html<<"<p>Снимков пока нет.</p>";
        else html<<"<a href='/?token="<<token<<"&amp;before="<<page.next_before<<"'>Раньше</a>";
        html<<"</html>"; reply(client,200,html.str(),"text/html; charset=utf-8");
    }
};
HostGalleryServer::HostGalleryServer():impl_(new Impl) {}
HostGalleryServer::~HostGalleryServer() { stop(); }
bool HostGalleryServer::start(const std::filesystem::path& root) {
    if(impl_->running) return false;
#ifdef _WIN32
    if(!impl_->winsock) return false;
#endif
    const Socket listener=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    if(listener==invalid_socket) return false;
    sockaddr_in address{}; address.sin_family=AF_INET; address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    address.sin_port=0;
    if(bind(listener,reinterpret_cast<sockaddr*>(&address),sizeof(address)) || listen(listener,4)) { close_socket(listener); return false; }
#ifdef _WIN32
    int length=sizeof(address);
#else
    socklen_t length=sizeof(address);
#endif
    if(getsockname(listener,reinterpret_cast<sockaddr*>(&address),&length)) {close_socket(listener);return false;}
    std::ostringstream token; std::random_device random;
    for(int i=0;i<4;++i) token<<std::hex<<std::setw(8)<<std::setfill('0')<<random();
    impl_->root=root; impl_->token=token.str(); impl_->port=ntohs(address.sin_port);
    impl_->listener=listener; impl_->running=true;
    impl_->worker=std::thread([this,listener] {
        while(impl_->running) {
            const auto client=accept(listener,nullptr,nullptr);
            if(client==invalid_socket) break;
            try { impl_->serve(client); } catch(...) { response(client,500,"Gallery error"); }
            close_socket(client);
        }
    });
    return true;
}
void HostGalleryServer::stop() {
    impl_->running=false;
    const auto listener=impl_->listener.exchange(invalid_socket);
    if(listener!=invalid_socket) { shutdown(listener,2); close_socket(listener); }
    if(impl_->worker.joinable()) impl_->worker.join();
}
std::string HostGalleryServer::url() const {
    return impl_->running ? "http://127.0.0.1:"+std::to_string(impl_->port)+"/?token="+impl_->token : "";
}
}
