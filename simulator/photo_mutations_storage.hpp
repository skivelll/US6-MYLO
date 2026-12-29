#pragma once

#include "mylo/photo_mutations.hpp"
#include <array>
#include <filesystem>
#include <string>
#include <map>
#include <memory>
#include <chrono>

namespace mylo::mutations::host {
namespace fs=std::filesystem;

struct Faults {
    unsigned failAppendCall=0, failSlotCall=0, failMoveCall=0, failFlushCall=0;
    unsigned failSlotPublishCall=0,failSlotReadbackCall=0,failSlotFlushCall=0,failStatReadCall=0;
    unsigned appendCalls=0, slotCalls=0, moveCalls=0, flushCalls=0,slotPublishCalls=0,slotReadbackCalls=0,slotFlushCalls=0,statReadCalls=0;
    unsigned failBindingCall=0,bindingCalls=0,failJournalAfterBindingCall=0,journalAfterBindingCalls=0;
    bool failSlotRead=false, failStatRead=false, msc=false, reader=false, reentry=false;
    std::chrono::milliseconds artificialDelay{0};
    size_t maxBuffer=0, maxValidationBuffer=0;
};

class CardHandle {
    friend class Sandbox;
    friend class FileStorage;
    std::shared_ptr<bool> current_=std::make_shared<bool>(true);
    fs::path card_, device_;
    std::string physical_, source_, mount_;
    std::array<uint8_t,32> secret_{};
    CardHandle(fs::path card,fs::path device,std::string physical,
               std::string source,std::string mount,std::array<uint8_t,32> secret);
public:
    CardHandle()=delete;
    std::string physicalIdentity() const{return physical_;}
    void seed(const fs::path& relative,const std::string& bytes) const;
    void seedDevice(const fs::path& relative,const std::string& bytes) const;
    fs::path testPath() const{return card_;}
    fs::path devicePath() const{return device_;}
};

class Sandbox {
    fs::path root_;
    std::array<uint8_t,32> secret_{};
    static fs::path makeRoot();
public:
    Sandbox();
    ~Sandbox();
    Sandbox(const Sandbox&)=delete;
    Sandbox& operator=(const Sandbox&)=delete;
    CardHandle createCard(const std::string& physical,const std::string& source,
                          const std::string& mount,const std::string& secretHex);
    CardHandle clone(const CardHandle&,const std::string& targetPhysical,
                     const std::string& targetSource,const std::string& targetMount);
    CardHandle remount(const CardHandle&,const std::string& newMount);
    CardHandle reopen(const CardHandle&);
};

class FileStorage {
    const CardHandle card_;
    Faults faults_;
    bool locked_=false;
    bool revoked_=false;
    unsigned selectedNumber_=0;
    std::string operation_;
    std::string boundSource_,boundMount_,boundOperation_;
    bool permit(unsigned& call,unsigned failAt);
    fs::path rolePath(int role) const;
    std::string roleName(int role) const;
    bool safe(const fs::path&,bool allowMissing=true) const;
    bool fileHash(const fs::path&,Fact&);
    bool readBinding();
    bool persistBinding(const detail::Record&);
    bool persistOperationBinding();
    bool durableWrite(const fs::path&,const std::string&);
    bool activeAccess() const;
    bool hasCaseCollision(unsigned) const;
public:
    explicit FileStorage(const CardHandle&);
    std::string source,mount;
    uint64_t epoch=0,now=0;
    Faults& faults(){return faults_;}
    bool lock();
    void unlock();
    bool sameMedium(const std::string&,const std::string&,const std::string&,const std::string&);
    std::string randomId();
    std::string hash(const std::string&) const;
    bool select(unsigned,const std::string&);
    bool clean() const;
    bool consistent() const;
    bool room(uint64_t) const;
    bool readSlot(unsigned,std::string&);
    bool writeSlot(unsigned,const std::string&);
    bool stat(int,Fact&);
    std::string name(int) const;
    bool move(int,int);
    bool drop(int);
    bool append(int,size_t,const std::string&);
    bool equal(int,size_t,const std::string&) const;
    bool jpeg(int) const;
    bool recipe(const std::string&) const;
};
}
