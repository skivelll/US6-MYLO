#ifdef _WIN32
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include "http_server.hpp"
#include "mylo/gallery.hpp"
#include "test.hpp"
#include <atomic>
#include <chrono>
#include <fstream>
#include <iterator>
#include <thread>

using namespace mylo;
namespace fs=std::filesystem;
namespace {
#ifdef _WIN32
using Socket=SOCKET;
constexpr Socket invalid=INVALID_SOCKET;
void close_socket(Socket socket){closesocket(socket);}
#else
using Socket=int;
constexpr Socket invalid=-1;
void close_socket(Socket socket){close(socket);}
#endif
struct Directory {
    fs::path root=fs::temp_directory_path()/("mylo-http-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Directory(){fs::create_directories(root/"DCIM/100MYLO");}
    ~Directory(){std::error_code ec;fs::remove_all(root,ec);}
};
struct Address { unsigned port;std::string token; };
Address address(const HostGalleryServer& server){const auto url=server.url();CHECK(url.substr(0,17)=="http://127.0.0.1:");
    const auto slash=url.find('/',17),equal=url.find('=',slash);CHECK(slash!=std::string::npos);CHECK(equal!=std::string::npos);
    return {static_cast<unsigned>(std::stoul(url.substr(17,slash-17))),url.substr(equal+1)};}
Socket connect_to(unsigned port){auto socket=::socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);CHECK(socket!=invalid);
    sockaddr_in target{};target.sin_family=AF_INET;target.sin_addr.s_addr=htonl(INADDR_LOOPBACK);target.sin_port=htons(static_cast<unsigned short>(port));
    if(connect(socket,reinterpret_cast<sockaddr*>(&target),sizeof(target))!=0){close_socket(socket);return invalid;}
#ifdef _WIN32
    DWORD timeout=5000;setsockopt(socket,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<const char*>(&timeout),sizeof(timeout));
#else
    timeval timeout{5,0};setsockopt(socket,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
#endif
    return socket;}
struct Reply{int status;std::string header,body;};
Reply request(unsigned port,const std::string& path,const std::string& method="GET"){
    const auto socket=connect_to(port);CHECK(socket!=invalid);
    const auto bytes=method+" "+path+" HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    CHECK(send(socket,bytes.data(),static_cast<int>(bytes.size()),0)==static_cast<int>(bytes.size()));
    std::string result;char buffer[8192];int count=0;
    while((count=static_cast<int>(recv(socket,buffer,sizeof(buffer),0)))>0)result.append(buffer,count);
    close_socket(socket);CHECK(count==0);const auto end=result.find("\r\n\r\n");CHECK(end!=std::string::npos);
    return {std::stoi(result.substr(9,3)),result.substr(0,end),result.substr(end+4)};
}
void write(const fs::path& path,const std::vector<std::uint8_t>& bytes){std::ofstream file(path,std::ios::binary);file.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));}
std::string read(const fs::path& path){std::ifstream file(path,std::ios::binary);return {std::istreambuf_iterator<char>(file),{}};}
}
int main(){
    test("http_real_loopback_index_auth_and_byte_identical_downloads",[]{
        Directory d;const auto directory=d.root/"DCIM/100MYLO";
        auto jpeg=encode_jpeg(Image{80,60,std::vector<std::uint16_t>(4800,0xf800)});CHECK(jpeg);
        write(directory/"MYLO_000001.JPG",jpeg.bytes);Gallery gallery(d.root);Effects effects;effects.filter=FilterId::Mono;
        auto edited=gallery.save_derivative(1,effects);CHECK(edited);
        HostGalleryServer server;CHECK(server.start(d.root));CHECK(!server.start(d.root));const auto endpoint=address(server);
        auto index=request(endpoint.port,"/?token="+endpoint.token);CHECK(index.status==200);
        CHECK(index.body.find("MYLO_000001.JPG")!=std::string::npos);CHECK(index.body.find("MYLO_000001_EDIT_0001.JPG")!=std::string::npos);
        for(const auto& filename:{std::string("MYLO_000001.JPG"),std::string("MYLO_000001_EDIT_0001.JPG")}){
            auto reply=request(endpoint.port,"/download?token="+endpoint.token+"&name="+filename);CHECK(reply.status==200);
            CHECK(reply.body==read(directory/filename));CHECK(reply.header.find("Content-Type: image/jpeg")!=std::string::npos);
        }
        CHECK(request(endpoint.port,"/").status==401);CHECK(request(endpoint.port,"/?token=bad").status==401);
        CHECK(request(endpoint.port,"/?token="+endpoint.token+"&token="+endpoint.token).status==401);
        server.stop();CHECK(server.url().empty());
    });
    test("http_readonly_routes_reject_paths_unknown_files_and_methods",[]{
        Directory d;HostGalleryServer server;CHECK(server.start(d.root));const auto endpoint=address(server);
        for(const auto& name:{"../private.txt","%2e%2e%2fprivate.txt","MYLO_000000.JPG","MYLO_000001.JPG.tmp","MYLO_000001.JPG%00"})
            CHECK(request(endpoint.port,"/download?token="+endpoint.token+"&name="+name).status==400);
        CHECK(request(endpoint.port,"/download?token="+endpoint.token+"&name=MYLO_000001.JPG").status==404);
        CHECK(request(endpoint.port,"/missing?token="+endpoint.token).status==404);
        CHECK(request(endpoint.port,"/?token="+endpoint.token+"&before=1000001").status==400);
        for(const auto& method:{"POST","DELETE","PUT"}) CHECK(request(endpoint.port,"/?token="+endpoint.token,method).status==405);
        CHECK(fs::is_empty(d.root/"DCIM/100MYLO"));server.stop();
    });
    test("http_stop_restart_rotates_token_and_releases_listener",[]{
        Directory d;HostGalleryServer server;CHECK(server.start(d.root));const auto old=address(server);server.stop();server.stop();
        CHECK(server.url().empty());auto disconnected=connect_to(old.port);CHECK(disconnected==invalid);
        CHECK(server.start(d.root));const auto fresh=address(server);CHECK(fresh.token!=old.token);
        CHECK(request(fresh.port,"/?token="+old.token).status==401);CHECK(request(fresh.port,"/?token="+fresh.token).status==200);
    });
    test("http_stop_is_bounded_even_when_client_trickles_partial_headers",[]{
        Directory d;HostGalleryServer server;CHECK(server.start(d.root));const auto endpoint=address(server);
        const auto client=connect_to(endpoint.port);CHECK(client!=invalid);CHECK(send(client,"G",1,0)==1);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::atomic<bool> stopped{false};
        std::thread stopper([&]{server.stop();stopped=true;});
        for(int i=0;i<10 && !stopped;++i){
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
#ifdef MSG_NOSIGNAL
            if(send(client,"x",1,MSG_NOSIGNAL)<=0)break;
#else
            if(send(client,"x",1,0)<=0)break;
#endif
        }
        const bool bounded=stopped.load();close_socket(client);stopper.join();CHECK(bounded);
    });
    test("http_stop_is_bounded_during_nonreading_large_download",[]{
        Directory d;
        // This tests byte-stream cancellation, not JPEG decoding: deliberately
        // large marker-framed bytes avoid allocating a full-resolution image.
        std::vector<std::uint8_t> payload(16*1024*1024,0x44);
        payload[0]=0xff;payload[1]=0xd8;payload[payload.size()-2]=0xff;payload.back()=0xd9;
        write(d.root/"DCIM/100MYLO/MYLO_000001.JPG",payload);
        HostGalleryServer server;CHECK(server.start(d.root));const auto endpoint=address(server);
        const auto client=connect_to(endpoint.port);CHECK(client!=invalid);
        const int receive_buffer=1024;
#ifdef _WIN32
        CHECK(setsockopt(client,SOL_SOCKET,SO_RCVBUF,reinterpret_cast<const char*>(&receive_buffer),sizeof(receive_buffer))==0);
#else
        CHECK(setsockopt(client,SOL_SOCKET,SO_RCVBUF,&receive_buffer,sizeof(receive_buffer))==0);
#endif
        const auto bytes="GET /download?token="+endpoint.token+"&name=MYLO_000001.JPG HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
        CHECK(send(client,bytes.data(),static_cast<int>(bytes.size()),0)==static_cast<int>(bytes.size()));
        // Peek confirms the server entered response transmission without
        // consuming even its header. Never drain the body's receive window.
        char first=0;CHECK(recv(client,&first,1,MSG_PEEK)==1);CHECK(first=='H');
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const auto started=std::chrono::steady_clock::now();
        server.stop();
        const auto elapsed=std::chrono::steady_clock::now()-started;
        close_socket(client);
        CHECK(elapsed<std::chrono::milliseconds(1500));CHECK(server.url().empty());
        CHECK(server.start(d.root));const auto fresh=address(server);
        CHECK(request(fresh.port,"/missing?token="+fresh.token).status==404);
    });
}
