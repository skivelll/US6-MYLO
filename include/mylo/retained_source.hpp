#pragma once
namespace mylo {
// A retained storage lease owns the descriptor but not the nonrecursive SPI
// mutex. Close/discard the File under that mutex, then release the lease only
// after unlocking: an ordinary driver release may acquire the same bus.
template<class BusLock,class Source,class Lease,class Revoke>
void closeRetainedSource(Source& source,Lease& lease,Revoke revoke){
    if(source){
        BusLock lock;
        if(lease.live())source.close();
        else{
            revoke(); // stale VFS destructor may close; lower driver retired first.
            source=Source{};
        }
    }
    lease.reset();
}
}
